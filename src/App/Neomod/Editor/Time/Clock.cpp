// Copyright (c) 2026, WH, All rights reserved.
#include "Clock.h"
#include "Algorithms.h"

#include <cassert>
#include <cmath>
#include <utility>

void Clock::attach(DatabaseBeatmap &map, i32 version, i32 timeMS) {
    assert(!this->track && "a map shown twice");
    this->track.emplace();
    this->map = &map;
    this->track->load(&map, true);
    this->version = version;
    this->setRate(1.f);
    this->seek(timeMS);
}

void Clock::detach() {
    this->track.reset();
    this->map = nullptr;
}

void Clock::reselect(DatabaseBeatmap &map) {
    if(!this->track) return;
    this->map = &map;
    // the same audio file goes on where it is; one loaded anew, e.g. after it didn't load before, starts at the time
    if(this->track->load(&map, true) == MusicTrack::Loaded::NEW_FILE) this->seek(this->time);
}

void Clock::update() {
    this->previousSoundTime = this->soundTime;
    if(this->track) {
        this->track->update();
        // if the offset changes while paused (new output device or playback rate), seek the music to stay at the same time
        const i32 offset = this->getOffset();
        if(std::exchange(this->offset, offset) != offset && !this->track->isPlaying()) {
            this->track->setPosition(this->time - offset);
        }
        this->time = (i32)std::round(this->track->getTime() + offset);
        this->soundTime = this->time + (i32)std::round(this->track->getLatency());
    }
    this->seekFrame = std::exchange(this->seeked, false);
}

void Clock::play() {
    if(this->track) this->track->play();
}

void Clock::pause() {
    if(this->track) this->track->pause();
}

void Clock::togglePause() {
    if(this->track) this->track->togglePause();
}

void Clock::seek(i32 timeMS) {
    // the length is 0 while the music still loads
    const u32 length = this->getLength();
    this->time = length > 0 ? Mc::clamp(timeMS, 0, (i32)length) : Mc::max(timeMS, 0);
    this->seeked = true;
    if(this->track) {
        this->offset = this->getOffset();
        this->track->setPosition(this->time - this->offset);
    }
}

void Clock::setRate(f32 rate) {
    this->rate = Mc::clamp(rate, 0.25f, 1.5f);
    if(this->track) this->track->setRate(this->rate, true);
}

i32 Clock::getOffset() const {
    // the offset settings of the player shouldn't affect how the map is timed
    return this->track->getMappingOffset(this->version);
}
