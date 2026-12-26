// Copyright (c) 2026, WH, All rights reserved.
#include "MusicTrack.h"

#include "BaseEnvironment.h"
#include "DatabaseBeatmap.h"
#include "Logging.h"
#include "MakeDelegateWrapper.h"
#include "OsuConVars.h"
#include "PlaybackInterpolator.h"
#include "ResourceManager.h"
#include "Sound.h"
#include "SoundEngine.h"
#include "SongBrowser/VolNormalization.h"
#include "Timing.h"
#include "Algorithms.h"

#include <cassert>
#include <cmath>
#include <utility>

namespace {
// the default offset of the music compared to object positions
// (median of a large sample of existing osu!stable beatmaps, half are within 5ms of this)
constexpr f64 MAP_TIMING_LEAD_MS{23.0};

// the fixed offsets that lazer uses for BASS, which it only has on windows (FramedBeatmapClock.updatePlatformOffset())
f64 get_lazer_bass_offset_ms() {
    if constexpr(!Env::cfg(OS::WINDOWS)) return 0.0;

    // BASS_FX reports positions slightly behind the actual audio, depending on the time-stretch settings.
    // with our settings, they're 6 ms further behind than in lazer
    constexpr f64 behindLazerMS{6.0};
    switch(soundEngine->getOutputDriverType()) {
        case SoundEngine::OutputDriver::BASS:
            return 15.0 + behindLazerMS;
        case SoundEngine::OutputDriver::BASS_WASAPI:
            // lazer always uses event callbacks, and doesn't subtract any latency from the position.
            // we subtract the buffer size, so add it back for event callbacks, which don't use that buffer
            return -10.0 + behindLazerMS +
                   (cv::win_snd_wasapi_event_callbacks.getBool() ? cv::win_snd_wasapi_buffer_size.getDouble() * 1000.0
                                                                 : 0.0);
        case SoundEngine::OutputDriver::BASS_ASIO:
            // lazer doesn't support ASIO, but WASAPI should be close enough since we subtract the latency for both
            return -10.0 + behindLazerMS;
        default:
            return 0.0;
    }
}
}  // namespace

MusicTrack::MusicTrack() {
    this->deviceChangeListener =
        soundEngine->addDeviceChangeListener(SA::MakeDelegate<&MusicTrack::onDeviceChangeBefore>(this),
                                             SA::MakeDelegate<&MusicTrack::onDeviceChangeAfter>(this));
}

MusicTrack::~MusicTrack() {
    assert(this->holds == 0 && "a hold outlived the music track");
    if(this->stream) resourceManager->destroyResource(this->stream, ResourceDestroyFlags::RDF_FORCE_BLOCKING);
}

bool MusicTrack::update() {
    const bool finished = this->finishLoad();
    // (volume_music, the loudness normalization and its target, or the map's loudness changed)
    if(this->loadFinished && this->stream) {
        if(const f32 volume = this->getVolume(); volume != this->stream->getBaseVolume()) {
            this->stream->setBaseVolume(volume);
        }
    }

    const f64 now = Timing::getTimeReal<f64>();
    const f64 elapsed = now - std::exchange(this->lastUpdate, now);
    // (a stream that's still loading isn't where the time is yet: a seek waits for the load)
    if(!this->isReady() || this->isLoading()) return finished;

    // virtual time: before the song and past its end the time runs by itself while the track plays, until it comes into
    // the song
    if(this->virtualTime && !this->outsideSong && this->stream->isFinished()) {
        this->outsideSong = true;
        this->virtualMS = this->time;
    }
    if(this->outsideSong) {
        const f64 before = this->virtualMS;
        if(this->playing) this->virtualMS += elapsed * 1000.0 * this->speed * this->slowdown;
        this->time = this->virtualMS;
        logIf(cv::debug_snd.getInt() > 1, "music clock: real time {:.6f} position {:.3f} time {:.3f} (virtual)", now,
              this->virtualMS, this->time);
        // only the lead-in runs into the song. a song that ended stays ended, even if it ended before getLengthMS()
        if(before < 0.0 && this->virtualMS >= 0.0 && this->virtualMS < this->getLengthMS()) {
            this->enterSong((i32)std::round(this->time));
        }
        return finished;
    }

    // the clock: the stream's position once a frame, smoothed (interpolate_music_pos: lazer's unless McOsu's or none),
    // which every reader gets. a stream without a voice (before its first one, after its end) has no position to read,
    // so the time stays
    if(this->stream->isFinished()) return finished;

    const f64 position = (f64)this->stream->getPositionUS() / 1000.0;
    // the smoothing starts over after a seek and wherever the position went back (a loop, a new voice), it never
    // runs from its old time into the new one
    const bool wentBack = position < std::exchange(this->lastPosition, position);
    bool restart = std::exchange(this->seeked, false) || wentBack;

    const i32 interpolation = cv::interpolate_music_pos.getInt();
    if(interpolation == 2 && (!this->smoothing || this->smoothing->getType() != 2)) {
        this->smoothing = Mc::make_unique<McOsuInterpolator>();
        restart = true;
    } else if(interpolation != 0 && interpolation != 2 && (!this->smoothing || this->smoothing->getType() != 3)) {
        this->smoothing = Mc::make_unique<TachyonInterpolator>();
        restart = true;
    }

    if(interpolation == 0) {
        this->time = position;
    } else {
        if(restart) this->smoothing->reset(position, now);
        this->time = this->smoothing->update(position, now, this->speed, this->stream->isPlaying());
    }

    logIf(cv::debug_snd.getInt() > 1, "music clock: real time {:.6f} position {:.3f} time {:.3f}", now, position,
          this->time);
    return finished;
}

MusicTrack::Loaded MusicTrack::load(DatabaseBeatmap *map, bool async, bool reload) {
    std::string path = map->getFullSoundFilePath();
    if(path.empty()) {
        debugLog("no music file for {}!", map->getFilePath());
        return Loaded::NO_AUDIO;
    }
    this->map = map;

    // (a load in flight only shows its path in getFilePath() once it's done)
    const bool loaded = this->stream && this->stream->isReady();
    const bool skip = !reload && loaded && path == this->stream->getFilePath();

    logIf(cv::debug_osu.getBool() || cv::debug_snd.getBool(),
          "reload: {} async: {} existing music: {} existing music loaded successfully: {} skipping: {}", reload, async,
          !!this->stream, loaded, skip);

    // finished by finishLoad() even if the file doesn't need loading: the map can still be missing its loudness (e.g.
    // the db's copy of a preloaded main menu map)
    this->loadFinished = false;
    this->playOnLoad = false;

    // if normalization is enabled and we don't yet have loudness for this map, kick off a priority calc in parallel
    // with the audio decode, finishLoad() holds the music back until it lands (avoiding an audible volume snap)
    if(cv::normalize_loudness.getBool() && map->loudness.load(std::memory_order_acquire) == 0.f) {
        VolNormalization::request_priority(map);
    }

    if(!skip) {
        if(this->stream) {
            this->stream->rebuild(path, async);
        } else {
            if(async) resourceManager->requestNextLoadAsync();
            this->stream = resourceManager->loadSoundAbs(path, "", true /* stream */, false, false);
        }
        this->time = 0;
        this->seeked = true;
        this->outsideSong = false;
        this->seekOnLoad = false;
        this->restartOnLoad = false;
    }
    this->path = std::move(path);

    // a sync load (or none) is done now, an async one is finished by update()
    if(!async || skip) this->finishLoad();
    return skip ? Loaded::SAME_FILE : Loaded::NEW_FILE;
}

Mc::Registration MusicTrack::hold() {
    this->holds++;
    // (a hold has nothing to finish, so detaching one ends it too)
    return {[](void *track, u64 /*id*/, Mc::Registration::End /*how*/) { static_cast<MusicTrack *>(track)->holds--; },
            this, 0};
}

void MusicTrack::releaseMap() {
    this->map = nullptr;
    // (without the map there is no loudness to wait for)
    this->playOnLoad = false;
}

void MusicTrack::unload() {
    if(this->stream) {
        resourceManager->destroyResource(this->stream);
        this->stream = nullptr;
    }
    this->path.clear();
    this->loadFinished = true;
    this->time = 0;
    this->outsideSong = false;
    this->seekOnLoad = false;
    this->restartOnLoad = false;
    this->playOnLoad = false;
}

bool MusicTrack::finishLoad() {
    if(this->loadFinished || !this->stream) return false;
    if(resourceManager->isLoadingResource(this->stream)) return false;

    // hold off until loudness has landed if normalization is currently enabled, so the song doesn't briefly play at
    // unnormalized volume. fallback_loudness is non-zero, so this never hangs: the priority worker always writes a
    // non-zero value (real or fallback). re-checked each frame: toggling normalization off while waiting lets playback
    // proceed
    if(this->map && cv::normalize_loudness.getBool() && this->map->loudness.load(std::memory_order_acquire) == 0.f) {
        return false;
    }
    // (after a device change BASS takes streams only from the next frame on, or later with snd_ready_delay)
    if(!soundEngine->isReady()) return false;

    this->loadFinished = true;

    // (a file that didn't need loading can still be playing, and BASS refuses to enqueue a playing stream)
    if(!this->stream->isReady() || (!this->stream->isPlaying() && !soundEngine->enqueue(this->stream))) {
        logIf(cv::debug_osu.getBool() || cv::debug_snd.getBool(), "failed to enqueue music at {}",
              this->stream->getFilePath());
        return true;
    }

    // ready and enqueued (or still playing)
    this->stream->setBaseVolume(this->getVolume());
    this->baseFrequency = this->stream->getFrequency();
    this->stream->setLoop(this->loop);
    this->applyRate();
    if(std::exchange(this->restartOnLoad, false)) {
        this->time = (i32)this->getRestartPoint();
        this->seekOnLoad = true;
    }
    if(std::exchange(this->seekOnLoad, false)) this->setPosition((i32)std::round(this->time));
    if(std::exchange(this->playOnLoad, false)) this->play();
    return true;
}

void MusicTrack::makeVoice() {
    if(this->stream->isFinished() && soundEngine->enqueue(this->stream)) this->applyRate();
}

void MusicTrack::enterSong(i32 ms) {
    this->outsideSong = false;
    this->time = ms;
    this->seeked = true;
    this->makeVoice();
    this->stream->setPositionMS((u32)ms);
    // (outside of virtual time a seek leaves playing to the caller)
    if(this->virtualTime && this->playing && !this->stream->isPlaying()) soundEngine->play(this->stream);
}

void MusicTrack::setVirtualTime(bool on) {
    if(std::exchange(this->virtualTime, on) == on) return;
    this->playing = this->stream && this->stream->isPlaying();
    if(!on && std::exchange(this->outsideSong, false)) {
        // the song's own time again: its start before it, its end past it
        this->time = Mc::clamp(this->time, 0.0, (f64)this->getLengthMS());
        this->seeked = true;
    }
}

void MusicTrack::applyRate() { this->stream->setSpeed(this->speed, this->preservePitch); }

bool MusicTrack::isLoading() const { return this->stream && !this->loadFinished; }

bool MusicTrack::isReady() const { return this->stream && this->stream->isReady(); }

void MusicTrack::play() {
    this->playing = true;
    // (outside the song the time runs, and the song starts when it comes in)
    if(this->outsideSong) return;
    if(!this->isReady() || this->isLoading()) {
        this->playOnLoad = true;
        return;
    }

    // (a new voice starts with the file's rate)
    const bool newVoice = this->stream->isFinished();
    if(soundEngine->play(this->stream) && newVoice) this->applyRate();
}

void MusicTrack::pause() {
    this->playing = false;
    this->playOnLoad = false;
    if(this->stream) soundEngine->pause(this->stream);
}

void MusicTrack::togglePause() {
    if(this->isPlaying() || this->playOnLoad) {
        this->pause();
    } else {
        this->play();
    }
}

void MusicTrack::restart() {
    if(this->isReady()) {
        this->setPosition((i32)this->getRestartPoint());
    } else {
        // (the restart point can need the song's length)
        this->restartOnLoad = true;
        this->seekOnLoad = false;
    }
    this->play();
}

u32 MusicTrack::getRestartPoint() const {
    const i32 preview = this->map ? this->map->getPreviewTime() : -1;
    return preview >= 0 ? (u32)preview : (u32)(this->getLengthMS() * 0.4f);
}

void MusicTrack::setPosition(i32 ms) {
    if(!this->virtualTime) ms = Mc::max(ms, 0);
    this->time = ms;
    this->seeked = true;
    if(!this->isReady()) {
        this->seekOnLoad = true;
        this->restartOnLoad = false;
        return;
    }

    if(this->virtualTime && (ms < 0 || ms >= (i32)this->getLengthMS())) {
        this->outsideSong = true;
        this->virtualMS = ms;
        if(this->stream->isPlaying()) soundEngine->pause(this->stream);
        return;
    }
    // offsets can put the end of the map past the end of the song, and seeking there does nothing
    this->enterSong(Mc::min(ms, (i32)this->getLengthMS()));
}

void MusicTrack::setLoop(bool loop) {
    this->loop = loop;
    if(this->isReady()) this->stream->setLoop(loop);
}

void MusicTrack::setRate(f32 speed, bool preservePitch) {
    this->speed = speed;
    this->preservePitch = preservePitch;
    if(this->stream) this->applyRate();
}

void MusicTrack::setSlowdown(f32 factor) {
    this->slowdown = factor;
    if(this->stream) this->stream->setFrequency(Mc::max(this->baseFrequency * factor, 100.f));
}

void MusicTrack::endSlowdown() {
    this->slowdown = 1.f;
    // (0 is the file's own frequency)
    if(this->stream) this->stream->setFrequency(0.f);
}

f32 MusicTrack::getVolume() const {
    const f32 volume = cv::volume_music.getFloat();
    if(!cv::normalize_loudness.getBool()) return volume;
    if(this->map) this->lastLoudness = this->map->loudness.load(std::memory_order_acquire);

    return this->lastLoudness != 0.f
               ? volume * std::pow(10.f, (cv::loudness_target.getFloat() - this->lastLoudness) / 20.f)
               : volume;
}

bool MusicTrack::isPlaying() const {
    return this->virtualTime ? this->playing : this->stream && this->stream->isPlaying();
}

bool MusicTrack::isFinished() const {
    return this->virtualTime ? this->outsideSong && this->virtualMS >= 0.0 : this->stream && this->stream->isFinished();
}

i32 MusicTrack::getOffset(const DatabaseBeatmap *map, i32 version) const {
    i32 offset = (i32)(cv::universal_offset.getFloat() * this->speed) + this->getAutoOffset();

    // this is unnecessary with soloud, maybe necessary with bass
    if(soundEngine->getType() == SoundEngine::Type::BASS) {
        if(this->speed < 1.f && cv::compensate_music_speed.getBool() && this->preservePitch) {
            offset += (i32)(((1.f - this->speed) / 0.75f) * 5);  // osu (new)
        }
    }
    if(version < 5) offset -= cv::old_beatmap_offset.getInt();
    if(map) offset -= map->getLocalOffset() + map->getOnlineOffset();
    return offset;
}

i32 MusicTrack::getAutoOffset() const {
    if(!cv::universal_offset_auto.getBool()) return 0;
    return soundEngine->getType() == SoundEngine::Type::BASS ? (i32)std::round(get_lazer_bass_offset_ms() * this->speed)
                                                             : -this->getTimingLead();
}

i32 MusicTrack::getMappingOffset(i32 version) const {
    // the editor in lazer applies the offset settings of the player, so do the same for BASS
    if(soundEngine->getType() == SoundEngine::Type::BASS) return this->getOffset(nullptr, version);
    return -this->getTimingLead() - (version < 5 ? cv::old_beatmap_offset.getInt() : 0);
}

i32 MusicTrack::getTimingLead() const {
    // only the latency depends on the playback rate
    return (i32)std::round(MAP_TIMING_LEAD_MS + this->getLatency());
}

f64 MusicTrack::getLatency() const { return soundEngine->getPositionLeadMS().value_or(0.0) * this->speed; }

u32 MusicTrack::getLengthMS() const { return this->stream ? this->stream->getLengthMS() : 0; }

f64 MusicTrack::getPositionPct() const {
    const u32 length = this->getLengthMS();
    return length > 0 ? Mc::clamp((f64)this->time / length, 0.0, 1.0) : 0.0;
}

void MusicTrack::onDeviceChangeBefore() { this->resumeAfterDeviceChange = this->isPlaying(); }

void MusicTrack::onDeviceChangeAfter() {
    if(!this->stream) return;

    // the sound engine is loading the stream again, it goes on from where it was
    this->loadFinished = false;
    this->seekOnLoad = true;
    this->finishLoad();
    if(this->resumeAfterDeviceChange) this->play();
}
