// Copyright (c) 2014, PG, All rights reserved.
#include "BassSource.h"

#ifdef MCENGINE_FEATURE_BASS

#include <atomic>
#include <cmath>

#include "Algorithms.h"
#include "BassBackend.h"
#include "BassManager.h"
#include "ConVar.h"
#include "Engine.h"
#include "Logging.h"
#include "Sound.h"
#include "SString.h"
#include "Timing.h"
#include "UniString.h"

namespace {  // static
// snd_rate_transpose_algorithm, for the loader threads that streams get created on (see updateTransposerAlgorithm())
std::atomic<int> currentTransposerAlgorithm{BASS_FX_TEMPO_ALGO_CUBIC};

int getTransposerValForString(std::string str) {
    int ret = currentTransposerAlgorithm;

    if(!str.empty()) {
        SString::lower_inplace(str);

        if(str.contains("linear"))
            ret = BASS_FX_TEMPO_ALGO_LINEAR;
        else if(str.contains("cubic"))
            ret = BASS_FX_TEMPO_ALGO_CUBIC;  // default
        else if(str.contains("shannon"))
            ret = BASS_FX_TEMPO_ALGO_SHANNON;
    }

    return ret;
}
}  // namespace

void BassSource::updateTransposerAlgorithm() {
    currentTransposerAlgorithm = getTransposerValForString(cv::snd_rate_transpose_algorithm.getString());
}

bool BassSource::load() {
    // it's back :)
    struct UString {
        UString(std::string_view path) : narrow(path) {
            if constexpr(Env::cfg(OS::WINDOWS)) {
                wide = UniString::to_wide(narrow);
            }
        }
        [[nodiscard]] auto plat_str() const {
            if constexpr(Env::cfg(OS::WINDOWS)) {
                return wide.c_str();
            } else {
                return narrow.c_str();
            }
        }
        std::string narrow;
        std::wstring wide;
    };

    const std::string &filePath = this->snd.getFilePath();
    UString file_path{filePath};

    if(this->snd.isStream()) {
        u32 flags = BASS_STREAM_DECODE | BASS_SAMPLE_FLOAT | BASS_STREAM_PRESCAN;
        if(cv::snd_async_buffer.getInt() > 0) flags |= BASS_ASYNCFILE;
        if constexpr(Env::cfg(OS::WINDOWS)) flags |= BASS_UNICODE;

        if(this->snd.isInterrupted()) return false;
        this->srchandle = BASS_StreamCreateFile(BASS_FILE_NAME, file_path.plat_str(), 0, 0, flags);
        if(!this->srchandle) {
            debugLog("BASS_StreamCreateFile() error on file {}: {}", filePath, BassManager::getErrorString());
            return false;
        }

        if(this->snd.isInterrupted()) return false;
        const SOUNDHANDLE decoder = this->srchandle;
        this->srchandle =
            BASS_FX_TempoCreate(this->srchandle, currentTransposerAlgorithm | BASS_FX_FREESOURCE | BASS_STREAM_DECODE);
        if(!this->srchandle) {
            debugLog("BASS_FX_TempoCreate() error on file {}: {}", filePath, BassManager::getErrorString());
            BASS_StreamFree(decoder);
            return false;
        }

        // SoundTouch (BASS_FX tempo) settings
        BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO_OPTION_USE_AA_FILTER, 1.f);
        BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO_OPTION_AA_FILTER_LENGTH, 64.f);
        BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO_OPTION_USE_QUICKALGO, 0.f);
        BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO_OPTION_SEQUENCE_MS, 15.f);
        BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO_OPTION_SEEKWINDOW_MS, 30.f);
        BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO_OPTION_OVERLAP_MS, 6.f);

        BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO_OPTION_OLDPOS, 1);  // use old position calculation

        if(this->snd.isInterrupted()) return false;
    } else {
        u32 flags = BASS_SAMPLE_FLOAT;
        if constexpr(Env::cfg(OS::WINDOWS)) flags |= BASS_UNICODE;

        if(this->snd.isInterrupted()) return false;
        this->srchandle = BASS_SampleLoad(false, file_path.plat_str(), 0, 0, 1, flags);
        if(!this->srchandle) {
            auto code = BASS_ErrorGetCode();
            if(code == BASS_ERROR_EMPTY) {
                debugLog("BassSource: Ignoring empty file {}", filePath);
            } else {
                debugLog("BASS_SampleLoad() error on file {}: {}", filePath, BassManager::getErrorString(code));
            }
            return false;
        }

        if(this->snd.isInterrupted()) return false;
    }

    // Only compute the length once
    i64 length = BASS_ChannelGetLength(this->srchandle, BASS_POS_BYTE);
    f64 lengthInSeconds = BASS_ChannelBytes2Seconds(this->srchandle, length);
    logIfCV(debug_snd, "got length bytes: {} seconds: {}", length, lengthInSeconds);
    this->lengthUS = static_cast<u64>(std::round(lengthInSeconds * 1000. * 1000.));

    return true;
}

BassSource::~BassSource() {
    if(this->srchandle) {
        if(this->snd.isStream()) {
            BASS_Mixer_ChannelRemove(this->srchandle);
            BASS_ChannelStop(this->srchandle);
            BASS_StreamFree(this->srchandle);
        } else {
            BASS_SampleStop(this->srchandle);
            BASS_SampleFree(this->srchandle);
        }
    }

    for(const auto &[handle, _] : this->activeHandleCache) {
        BASS_Mixer_ChannelRemove(handle);
        BASS_ChannelStop(handle);
        BASS_ChannelFree(handle);
    }
}

bool BassSource::play(f32 pan, f32 pitch, f32 playVolume, bool startPaused) {
    if(!this->snd.isStream()) {
        // starting paused is only implemented for streams right now.
        startPaused = false;
    }

    if(!this->snd.isStream() && !this->snd.isOverlayable() && !this->getActiveHandles().empty()) {
        logIfCV(debug_snd, "Attempted to play non-overlayable {} while it's still playing!", this->snd.getName());
        return false;
    }

    auto handle = this->getNewHandle();
    if(!handle) {
        debugLog("BassSource::play() failed to get channel, errorcode {:d}", BASS_ErrorGetCode());
        return false;
    }

    // NOTE: BASS documentation says setting FREQ/PAN/VOL won't work on DECODE streams, but it works just fine...
    BASS_ChannelSetAttribute(handle, BASS_ATTRIB_VOL, this->snd.getBaseVolume() * playVolume);
    BASS_ChannelSetAttribute(handle, BASS_ATTRIB_PAN, pan);
    BASS_ChannelSetAttribute(handle, BASS_ATTRIB_NORAMP, this->snd.isStream() ? 0 : 1);
    if(pitch != 0.0f) {
        f32 freq = cv::snd_freq.getFloat();
        BASS_ChannelGetAttribute(handle, BASS_ATTRIB_FREQ, &freq);
        BASS_ChannelSetAttribute(handle, BASS_ATTRIB_FREQ, std::pow(2.0f, pitch) * freq);
    }

    BASS_ChannelFlags(handle, this->snd.isLooped() ? BASS_SAMPLE_LOOP : 0, BASS_SAMPLE_LOOP);

    if(this->bPaused) {
        assert(this->snd.isStream());

        // update handle params for existing handle
        PlaybackParams newParams{.pan = pan, .pitch = pitch, .volume = playVolume};
        this->activeHandleCache[handle] = newParams;

        bool success = true;
        if(!startPaused) {
            success = this->actuallyPlay(handle, this->paused_position_us);
        }

        return success;
    }

    if(BASS_Mixer_ChannelGetMixer(handle) != 0) {
        logIfCV(debug_snd, "Attempted to play {}, but channel is already playing!", this->snd.getName());
        return false;
    }

    auto flags = BASS_MIXER_DOWNMIX;
    if(startPaused) flags |= BASS_MIXER_CHAN_PAUSE;
    if(!this->snd.isStream()) flags |= BASS_STREAM_AUTOFREE | BASS_MIXER_NORAMPIN;

    if(!BASS_Mixer_StreamAddChannel(this->backend.getMixer(), handle, flags)) {
        debugLog("BASS_Mixer_StreamAddChannel() failed ({:d})!", BASS_ErrorGetCode());

        // We called getNewHandle(), and it created a new channel. But since it wasn't
        // added to any mixer, it will never get AUTOFREEd - so we need to free it here.
        if(!this->snd.isStream()) {
            BASS_ChannelFree(handle);
        }

        return false;
    }

    bool succeeded = true;
    if(!startPaused) {
        succeeded = this->actuallyPlay(handle, 0);
    } else {
        this->bPaused = true;
    }

    if(succeeded) {
        PlaybackParams newParams{.pan = pan, .pitch = pitch, .volume = playVolume};
        this->addActiveInstance(handle, newParams);
    }

    return succeeded;
}

bool BassSource::actuallyPlay(SOUNDHANDLE playHandle, u64 positionUS) {
    // Make sure the mixer is playing! Duh.
    if(this->bPaused && this->backend.getCurrentDevice().driver == SoundEngine::OutputDriver::BASS) {
        if(BASS_ChannelIsActive(this->backend.getMixer()) != BASS_ACTIVE_PLAYING) {
            if(!BASS_ChannelPlay(this->backend.getMixer(), true)) {
                debugLog("BassSource::play() couldn't BASS_ChannelPlay(), errorcode {:d}", BASS_ErrorGetCode());
                return false;
            }
        }
    }

    if(this->snd.isStream()) {
        // set position, and unpause the channel if paused
        this->setPositionUS(positionUS);
        if(this->bPaused) {
            BASS_Mixer_ChannelFlags(playHandle, 0, BASS_MIXER_CHAN_PAUSE);
        }
    }

    this->bPaused = false;
    this->bStarted = true;

    logIfCV(debug_snd, "Playing {:s}", this->snd.getFilePath());

    return true;
}

void BassSource::pause() {
    assert(this->snd.isStream());  // can't call pause() on a sample
    if(!this->isPlaying()) return;

    const u64 posUS = this->getPositionUS();
    BASS_Mixer_ChannelFlags(this->srchandle, BASS_MIXER_CHAN_PAUSE, BASS_MIXER_CHAN_PAUSE);
    this->bPaused = true;
    this->paused_position_us = posUS;
}

void BassSource::stop() {
    if(!this->isPlaying()) return;

    if(this->snd.isStream()) {
        BASS_Mixer_ChannelFlags(this->srchandle, BASS_MIXER_CHAN_PAUSE, BASS_MIXER_CHAN_PAUSE);
        this->bPaused = true;
        this->setPositionUS(0);
    } else {
        for(auto &[handle, _] : this->getActiveHandles()) {
            BASS_Mixer_ChannelRemove(handle);
            // sample channels get AUTOFREEd
        }
    }
}

void BassSource::setPositionUS(u64 us) {
    if(us > this->getLengthUS()) {
        logIfCV(debug_snd, "can't set position to {}us: {} > {}", us, us, this->getLengthUS());
        return;
    }
    assert(this->snd.isStream());  // can't call setPositionUS() on a sample

    const f64 tgtSecs = static_cast<f64>(us) / (1000. * 1000.);
    const i64 tgtByte = BASS_ChannelSeconds2Bytes(this->srchandle, tgtSecs);
    if(tgtByte < 0) {
        debugLog("BASS_ChannelSeconds2Bytes( stream , {} ) error on file {}: {}", tgtSecs, this->snd.getFilePath(),
                 BassManager::getErrorString());
        return;
    }

    if(!BASS_Mixer_ChannelSetPosition(this->srchandle, tgtByte, BASS_POS_BYTE | BASS_POS_MIXER_RESET)) {
        logIfCV(debug_snd, "BASS_Mixer_ChannelSetPosition( stream , {} ) error on file {}: {}", us,
                this->snd.getFilePath(), BassManager::getErrorString());
        return;
    }

    // when paused, position change is immediate
    if(this->bPaused) {
        this->paused_position_us = us;
        logIfCV(debug_snd, "set paused position to {}us", us);
        return;
    }

    // when playing, poll until position updates (with timeout)
    // this is necessary because BASS_Mixer_ChannelGetPosition takes time to reflect the change
    const u64 start = Timing::getTicksMS();
    constexpr u64 timeoutMS = 100;
    constexpr i64 fwdTolUS = 50 * 1000LL;

    f64 actualSecs = 0.;
    i64 actualUS = 0;
    while(true) {
        i64 posBytes = BASS_Mixer_ChannelGetPosition(this->srchandle, BASS_POS_BYTE);
        if(posBytes >= 0) {
            actualSecs = BASS_ChannelBytes2Seconds(this->srchandle, posBytes);
            actualUS = (i64)(actualSecs * 1000. * 1000.);

            // check if we're within tolerance of target
            if(actualUS >= ((i64)us - 1) && actualUS <= ((i64)us + fwdTolUS)) {
                break;
            }
        }

        // check timeout
        if(Timing::getTicksMS() - start > timeoutMS) {
            debugLog("timeout waiting for position update on {} (wanted {:.4f}s, got {:.4f}s)", this->snd.getFilePath(),
                     tgtSecs, actualSecs);
            break;
        }

        Timing::sleepNS(100ULL * 1000);
    }

    logIfCV(debug_snd, "set position to actual: {:.4f}s desired: {:.4f}s", actualSecs, tgtSecs);
}

void BassSource::setSpeed(f32 speed, bool preservePitch) {
    assert(this->snd.isStream());  // can't call setSpeed() on a sample

    float freq = cv::snd_freq.getFloat();
    BASS_ChannelGetAttribute(this->srchandle, BASS_ATTRIB_FREQ, &freq);

    BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO, 1.0f);
    BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO_FREQ, freq);

    if(preservePitch) {
        BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO, (speed - 1.0f) * 100.0f);
    } else {
        BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO_FREQ, speed * freq);
    }

    this->fSpeed = speed;
}

void BassSource::setPitch(f32 pitch) {
    assert(this->snd.isStream());  // can't call setPitch() on a sample

    BASS_ChannelSetAttribute(this->srchandle, BASS_ATTRIB_TEMPO_PITCH, (pitch - 1.0f) * 60.0f);

    this->fPitch = pitch;
}

void BassSource::setFrequency(float frequency) {
    for(const auto &[handle, _] : this->getActiveHandles()) {
        BASS_ChannelSetAttribute(handle, BASS_ATTRIB_FREQ, frequency);
    }
}

void BassSource::setPan(float pan) {
    this->fPan = pan;

    for(const auto &[handle, _] : this->getActiveHandles()) {
        BASS_ChannelSetAttribute(handle, BASS_ATTRIB_PAN, this->fPan);
    }
}

void BassSource::setLoop(bool loop) {
    assert(this->snd.isStream());  // can't call setLoop() on a sample

    BASS_ChannelFlags(this->srchandle, loop ? BASS_SAMPLE_LOOP : 0, BASS_SAMPLE_LOOP);
}

u64 BassSource::getPositionUS() const {
    assert(this->snd.isStream());  // can't call getPositionMS() on a sample

    if(this->bPaused) {
        logIf(cv::debug_snd.getInt() > 1, "paused pos {:.4f}s", (f64)this->paused_position_us / (1000. * 1000.));
        return this->paused_position_us;
    }

    if(!this->isPlaying()) {
        // We 'pause' even when stopping the sound, so it is safe to assume the sound hasn't started yet.
        return 0;
    }

    const i64 positionBytes = BASS_Mixer_ChannelGetPosition(this->srchandle, BASS_POS_BYTE);
    if(positionBytes < 0) {
        assert(false);  // invalid handle
        return 0;
    }

    const f64 positionInSeconds = BASS_ChannelBytes2Seconds(this->srchandle, positionBytes);
    const u64 ret = static_cast<u64>(std::round(positionInSeconds * 1000. * 1000.));

    logIf(cv::debug_snd.getInt() > 1, "pos {:.4f}s", (f64)ret / (1000. * 1000.));
    return ret;
}

float BassSource::getFrequency() const {
    assert(this->snd.isStream());  // can't call getFrequency() on a sample

    float frequency = cv::snd_freq.getFloat();
    BASS_ChannelGetAttribute(this->srchandle, BASS_ATTRIB_FREQ, &frequency);
    return frequency;
}

bool BassSource::isPlaying() const {
    return this->bStarted && !this->bPaused && !const_cast<BassSource *>(this)->getActiveHandles().empty();
}

bool BassSource::isFinished() const {
    return (this->getPositionUS() + 500) / 1000 >= (this->getLengthUS() + 500) / 1000;
}

bool BassSource::isHandleValid(SOUNDHANDLE queryHandle) const { return BASS_Mixer_ChannelGetMixer(queryHandle) != 0; }

void BassSource::setHandleVolume(SOUNDHANDLE handle, float volume) {
    BASS_ChannelSetAttribute(handle, BASS_ATTRIB_VOL, volume);
}

SOUNDHANDLE BassSource::getNewHandle() {
    if(this->snd.isStream()) {
        return this->srchandle;
    } else {
        auto chan = BASS_SampleGetChannel(this->srchandle, BASS_SAMCHAN_STREAM | BASS_STREAM_DECODE);
        return chan;
    }
}

#endif
