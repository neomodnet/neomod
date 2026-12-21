// Copyright (c) 2025, WH, All rights reserved.

#include "config.h"

#ifdef MCENGINE_FEATURE_SOLOUD
#include "SoLoudSource.h"

#include "SoLoudBackend.h"

#include "Algorithms.h"
#include "ConVar.h"
#include "Engine.h"
#include "File.h"
#include "Logging.h"
#include "Sound.h"

#include "soloud.h"
#include "soloud_file.h"
#include "soloud_wav.h"
#include "soloud_wavstream.h"

#include <cmath>
#include <utility>

// streams need the voice's built-in time-stretch stage (setTempo/setPitchShift)
static_assert(SOLOUD_VERSION >= 202609, "neomod needs a neoloud with the built-in time-stretch stage");

namespace {
// the stage's priming buffer and per-seek decoding grow with the tempo, so past this the resampler carries the rest of
// the speed (and the pitch stops being compensated)
constexpr float MAX_TEMPO = 4.f;

// WavStream::mFiletype as a name, for the debug log
const char *decoderName(SoLoud::WAVSTREAM_FILETYPE filetype) {
    switch(filetype) {
        case SoLoud::WAVSTREAM_WAV:
            return "dr_wav";
        case SoLoud::WAVSTREAM_OGG:
            return "stb_vorbis";
        case SoLoud::WAVSTREAM_FLAC:
            return "dr_flac";
        case SoLoud::WAVSTREAM_MPG123:
            return "libmpg123";
        case SoLoud::WAVSTREAM_DRMP3:
            return "dr_mp3";
        case SoLoud::WAVSTREAM_FFMPEG:
            return "ffmpeg";
    }
    return "unknown";
}
}  // namespace

SoLoudSource::SoLoudSource(Sound &snd) : SoundSource(snd) {}

SoLoudSource::~SoLoudSource() {
    // stop the sound if it's playing
    if(this->handle != 0) soloud->stop(this->handle);
}

bool SoLoudSource::load() {
    const std::string &filePath = this->snd.getFilePath();

    // both source types read the whole file into memory up front (streams are decoded from there), so it doesn't have
    // to stay open, and the wide path conversion happens once in fopen_c
    SoLoud::DiskFile df(File::fopen_c(filePath, "rb"));
    if(!df.getFilePtr()) {
        debugLog("Sound Error: couldn't open file {:s}", filePath);
        return false;
    }

    // create the appropriate audio source based on streaming flag
    SoLoud::result result = SoLoud::SO_NO_ERROR;
    if(this->snd.isStream()) {
        // use WavStream for streaming audio (music, etc.), the voice's time-stretch stage handles speed/pitch changes
        auto *stream = new SoLoud::WavStream(cv::snd_soloud_prefer_ffmpeg.getInt() > 0);
        result = stream->loadFileToMem(&df);

        if(result == SoLoud::SO_NO_ERROR) {
            this->audioSource.reset(stream);
            this->fFrequency = stream->mBaseSamplerate;

            this->audioSource->setInaudibleBehavior(
                true, false);  // keep ticking the sound if it goes to 0 volume, and don't kill it

            logIfCV(debug_snd,
                    "SoLoudSource: Created WavStream for {:s} with speed={:f}, pitch={:f}, looping={:s}, decoder={:s}",
                    filePath, this->fSpeed, this->fPitch, this->snd.isLooped() ? "true" : "false",
                    decoderName(stream->mFiletype));
        } else {
            delete stream;
            debugLog("Sound Error: SoLoud::WavStream::loadFileToMem() error {} on file {:s}", result, filePath);
            return false;
        }
    } else {
        // use Wav for non-streaming audio (hit sounds, effects, etc.)
        auto *wav = new SoLoud::Wav(cv::snd_soloud_prefer_ffmpeg.getInt() > 1);
        result = wav->loadFile(&df);

        if(result == SoLoud::SO_NO_ERROR) {
            this->audioSource.reset(wav);
            this->fFrequency = wav->mBaseSamplerate;

            this->audioSource->setInaudibleBehavior(
                true, true);  // keep ticking the sound if it goes to 0 volume, but do kill it if necessary
        } else {
            delete wav;
            debugLog("Sound Error: SoLoud::Wav::loadFile() error {} on file {:s}", result, filePath);
            return false;
        }
    }

    // only play one music track at a time
    this->audioSource->setSingleInstance(this->snd.isStream() || !this->snd.isOverlayable());
    this->audioSource->setLooping(this->snd.isLooped());

    return true;
}

bool SoLoudSource::play(f32 pan, f32 pitch, f32 playVolume, bool startPaused) {
    const f32 rate = Mc::clamp<f32>(std::exp2(pitch), 0.01f, 2.0f);

    // check if we have a non-stale voice handle for the most recently played instance
    if(this->handle != 0 && !soloud->isValidVoiceHandle(this->handle)) {
        this->handle = 0;
    }

    if(this->handle != 0 && !this->snd.isOverlayable()) {
        // if we do and it's not overlayable, update this last instance
        return this->updateExistingVoice(pan, rate, playVolume, startPaused);
    } else {
        // otherwise try playing a new instance
        return this->playNewVoice(pan, rate, playVolume, startPaused);
    }
}

bool SoLoudSource::updateExistingVoice(f32 pan, f32 rate, f32 playVolume, bool startPaused) {
    if(!this->snd.isStream() && this->fPan != pan) this->setPan(pan);

    this->setHandleVolume(this->handle, this->snd.getBaseVolume() * playVolume);

    // update existing handle in cache with new params
    PlaybackParams newParams{.pan = pan, .pitch = rate, .volume = playVolume};
    this->activeHandleCache[this->handle] = newParams;

    // make sure it's not paused
    if(!startPaused) {
        soloud->setPause(this->handle, false);

        // invalidate caches
        this->soloud_paused_handle_cache_time = 0.;
        this->cached_pause_state = false;
    }

    logIfCV(debug_snd, "handle was already valid, for non-overlayable sound {}", this->snd.getName());
    return true;
}

bool SoLoudSource::playNewVoice(f32 pan, f32 rate, f32 playVolume, bool startPaused) {
    const bool stream = this->snd.isStream();
    const f32 volume = this->snd.getBaseVolume() * playVolume;

    logIfCV(debug_snd,
            "SoLoudSource: Attempting to play {:s} (stream={:d}) with speed={:f}, rate={:f}, playVolume={:f} "
            "(effective volume={:f})",
            this->snd.getFilePath(), stream ? 1 : 0, this->fSpeed, rate, playVolume, volume);

    // play the sound with appropriate method
    SOUNDHANDLE newHandle = 0;

    if(stream) {
        // streaming audio (music) - start it at 0 volume and fade it in when we play it (to avoid clicks/pops)
        newHandle = soloud->play(*this->audioSource, 0, pan, true /* paused */);
        if(newHandle)
            // protect the music channel (don't let it get interrupted when many sounds play back at once)
            // NOTE: this doesn't seem to work 100% properly, not sure why... need to setMaxActiveVoiceCount
            // higher than the default 16 as a workaround, otherwise rapidly overlapping samples like from
            // buzzsliders can cause glitches in music playback
            soloud->setProtectVoice(newHandle, true);
    } else {
        // samples start at their final volume
        newHandle = soloud->play(*this->audioSource, volume, pan, true /* paused */);
    }

    // finalize playback
    if(newHandle == 0) {
        logIfCV(debug_snd, "SoLoudSource: Failed to play sound {:s}", this->snd.getFilePath());
        return false;
    }

    // store the handle and mark playback time
    this->handle = newHandle;
    this->fPan = pan;

    // invalidate caches (they still describe the previous voice, also when this one starts paused)
    this->soloud_paused_handle_cache_time = 0.;
    this->cached_pause_state = startPaused;

    PlaybackParams newInstance{.pan = pan, .pitch = rate, .volume = playVolume};
    this->addActiveInstance(newHandle, newInstance);

    const bool debug = cv::debug_snd.getBool();

    if(!stream) {
        // calculate final pitch by combining all pitch modifiers
        const f32 playbackPitch = rate * this->fPitch * this->fSpeed;

        // set relative play speed (affects both pitch and speed)
        soloud->setRelativePlaySpeed(newHandle, playbackPitch);

        logIf(debug,
              "SoLoudSource: {} non-streaming audio with playbackPitch={:f} (rate={:f} * "
              "soundPitch={:f}, soundSpeed={:f})",
              startPaused ? "enqueuing" : "playing", playbackPitch, rate, this->fPitch, this->fSpeed);
    } else {
        // FIXME: sanity reset for streams
        this->fPitch = rate;
        // the new voice starts at the engine defaults (file rate, speed 1)
        this->applyVoiceRate();

        logIf(debug, "SoLoudSource: {} streaming audio with speed={:f}, pitch={:f}",
              startPaused ? "enqueuing" : "playing", this->fSpeed, this->fPitch);
    }

    // exit early if we don't want to play yet
    if(startPaused) return true;

    // fade it in if it's a stream (since we started it paused with 0 volume)
    if(stream) {
        logIfCV(debug_snd, "fading in to {:.2f}", volume);

        // (hardcoded 10ms since it's annoying to adjust fadein on BASS, and there are too many backend-specific convars already)
        soloud->fadeVolume(newHandle, volume, 10.f / 1000.f);
    }

    // now unpause it
    soloud->setPause(newHandle, false);

    return true;
}

void SoLoudSource::pause() {
    if(this->handle == 0) return;

    soloud->setPause(this->handle, true);

    // invalidate caches
    this->soloud_paused_handle_cache_time = 0.;
    this->cached_pause_state = true;
}

void SoLoudSource::stop() {
    if(this->handle == 0) return;

    this->setPositionUS(0);
    this->setFrequency(0.0f);
    soloud->stop(this->handle);
    this->handle = 0;
}

// a voice plays its source through the resampler (relative play speed: speed and pitch together) and, once engaged,
// through the time-stretch stage (tempo with the pitch kept, plus an independent pitch shift). with pitch compensation
// the stage carries the speed and the pitch and the resampler only applies the frequency override, without it the
// resampler carries everything. the engine's position accounting covers both, so getStreamPosition() is exact at any
// speed, there is no latency to model and nothing to re-seek when the speed changes
void SoLoudSource::applyVoiceRate() {
    if(!this->snd.isStream() || !this->handle) return;

    const float tempo = this->bPreservePitch ? Mc::min(this->fSpeed, MAX_TEMPO) : 1.f;
    // Sound's pitch is on BASS_FX's scale (1.0 = unchanged, 1/60 per semitone), the stage takes a frequency factor
    const float pitchShift = this->bPreservePitch ? std::exp2((this->fPitch - 1.f) * 60.f / 12.f) : 1.f;

    soloud->setTempo(this->handle, tempo);
    soloud->setPitchShift(this->handle, pitchShift);
    soloud->setRelativePlaySpeed(this->handle,
                                 (this->fSpeed / tempo) * this->fFrequency / this->audioSource->mBaseSamplerate);
}

void SoLoudSource::setPositionUS(u64 us) {
    if(!this->handle) return;

    const auto lengthUS = this->getLengthUS();
    if(us > lengthUS) return;

    const f64 positionInSeconds = static_cast<f64>(us) / (1000. * 1000.);

    logIfCV(debug_snd, "seeking to {:.4f}s (length: {:.4f}s)", positionInSeconds,
            static_cast<f64>(lengthUS) / (1000. * 1000.));

    // seek
    soloud->seek(this->handle, positionInSeconds);
}

void SoLoudSource::setSpeed(float speed, bool preservePitch) {
    if(!this->handle) return;

    // sample speed could be supported, but there is nothing using it right now so i will only bother when the time
    // comes
    if(!this->snd.isStream()) {
        debugLog("Programmer Error: tried to setSpeed on a sample!");
        return;
    }

    const float previousSpeed = std::exchange(this->fSpeed, speed);
    this->bPreservePitch = preservePitch;

    // always pushed, since the speed can stay the same while the pitch preservation changed (unchanged values are free
    // to re-apply, only toggling the preservation costs a seek to drop/re-engage the stage). the voice's position stays
    // continuous through a tempo change, so nothing else needs resetting
    this->applyVoiceRate();

    logIfCV(debug_snd, "SoLoudSource: Speed change ({:s}compensated pitch) {:s}: {:f}->{:f}",
            preservePitch ? "" : "un-", this->snd.getFilePath(), previousSpeed, speed);
}

void SoLoudSource::setPitch(float pitch) {
    if(!this->handle) return;

    // sample pitch could be supported, but there is nothing using it right now so i will only bother when the time
    // comes
    if(!this->snd.isStream()) {
        debugLog("Programmer Error: tried to this->setPitch on a sample!");
        return;
    }

    const float previousPitch = std::exchange(this->fPitch, pitch);
    this->applyVoiceRate();

    if(previousPitch != pitch)
        logIfCV(debug_snd, "SoLoudSource: Pitch change {:s}: {:f}->{:f}", this->snd.getFilePath(), previousPitch,
                pitch);
}

void SoLoudSource::setFrequency(float frequency) {
    const float previousFreq = this->fFrequency;
    // 0 means reset to default
    this->fFrequency = frequency > 0.0f ? frequency : this->audioSource->mBaseSamplerate;

    logIfCV(debug_snd, "SoLoudSource: Freq change {:s}: {:f}->{:f} (base: {} speed: {})", this->snd.getFilePath(),
            previousFreq, this->fFrequency, this->audioSource->mBaseSamplerate, this->fSpeed);

    if(this->snd.isStream())
        this->applyVoiceRate();
    else
        soloud->setSamplerate(this->handle, this->fFrequency);
}

void SoLoudSource::setPan(float pan) {
    if(!this->handle) return;

    this->fPan = pan;

    // apply to the active voice
    soloud->setPan(this->handle, pan);
}

void SoLoudSource::setLoop(bool loop) {
    logIfCV(debug_snd, "setLoop {}", loop);

    // apply to the source
    this->audioSource->setLooping(loop);

    // apply to the active voice
    if(this->handle != 0) {
        soloud->setLooping(this->handle, loop);
    }
}

u64 SoLoudSource::getPositionUS() const {
    if(!this->handle) return 0;

    // (SoLoud reads 0 for a voice that's gone, and one that played to its end is at its end)
    const double position = soloud->getStreamPosition(this->handle);
    if(position == 0.0 && !soloud->isValidVoiceHandle(this->handle)) return this->getLengthUS();
    return static_cast<u64>(std::round(position * 1000.0 * 1000.0));
}

u64 SoLoudSource::getLengthUS() const {
    return static_cast<u64>(std::round(getSourceLengthInSeconds() * 1000.0 * 1000.0));
}

bool SoLoudSource::isPlaying() const {
    // a sound is playing if our handle is valid and the sound isn't paused
    return this->is_playing_cached();
}

bool SoLoudSource::isFinished() const {
    // a sound is finished if our handle is no longer valid
    return !this->valid_handle_cached();
}

bool SoLoudSource::isHandleValid(SOUNDHANDLE queryHandle) const {
    return queryHandle != 0 && soloud->isValidVoiceHandle(queryHandle);
}

void SoLoudSource::setHandleVolume(SOUNDHANDLE handle, f32 volume) {
    if(handle == 0) return;

    // soloud does not support amplified (>1.0f) volume
    const f32 clamped = Mc::clamp<f32>(volume, 0.f, 1.f);
    if(this->snd.isStream()) {
        // ramp in streams
        // (hardcoded 10ms since it's annoying to adjust fadein on BASS, and there are too many backend-specific convars already)
        soloud->fadeVolume(handle, clamped, 10.f / 1000.f);
    } else {
        soloud->setVolume(handle, clamped);
    }
}

// soloud-specific accessors

double SoLoudSource::getSourceLengthInSeconds() const {
    if(this->snd.isStream())
        return static_cast<SoLoud::WavStream *>(this->audioSource.get())->getLength();
    else
        return static_cast<SoLoud::Wav *>(this->audioSource.get())->getLength();
}

bool SoLoudSource::valid_handle_cached() const {
    if(this->handle == 0) return false;

    const auto now = engine->getTime();
    if(now >= this->soloud_valid_handle_cache_time + 0.01) {  // 10ms intervals should be fast enough
        this->soloud_valid_handle_cache_time = now;
        if(!soloud->isValidVoiceHandle(this->handle)) {
            const_cast<SoLoudSource *>(this)->handle = 0;
        }
    }

    return this->handle != 0;
}

bool SoLoudSource::is_playing_cached() const {
    if(!this->valid_handle_cached()) return false;

    const auto now = engine->getTime();
    if(now >= this->soloud_paused_handle_cache_time + 0.01) {
        this->soloud_paused_handle_cache_time = now;
        this->cached_pause_state = soloud->getPause(this->handle);
    }

    return this->cached_pause_state != true;
}

#endif  // MCENGINE_FEATURE_SOLOUD
