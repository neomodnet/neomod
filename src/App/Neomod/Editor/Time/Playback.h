#pragma once
// Copyright (c) 2026, WH, All rights reserved.
#include "HitObjects.h"
#include "noinclude.h"
#include "types.h"
#include "Span.h"

class Clock;
class Document;
class MapObjects;
class Storyboard;

// the hitsounds a perfect play makes while the editor music plays: the cues the time passes (none for what a seek jumps
// over), and slider slides while the time is inside them
class Playback {
    NOCOPY_NOMOVE(Playback)
   public:
    Playback() = default;
    ~Playback();

    // once a frame, after the clock and storyboard updates. the hits fire triggers in the storyboard (null: none)
    void update(const Clock &clock, const MapObjects &objects, const Document &document, Storyboard *storyboard);
    // stops a slide that plays
    void stop();

    // the cues (in time order) that play when the time goes from `from` to `to`: after `from`, up to `to`
    [[nodiscard]] static Mc::span<const neomod::SoundCue> crossed(Mc::span<const neomod::SoundCue> cues, i32 from,
                                                                  i32 to);

   private:
    bool sliding{false};
};
