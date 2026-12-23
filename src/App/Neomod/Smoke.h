// Copyright (c) 2026, WH, All rights reserved.
#pragma once

#include "RingBuffer.h"
#include "types.h"
#include "Vectors.h"

#include <optional>

class Image;

// cursor smoke: puffs laid along the cursor while the smoke key is held, which fade out over a few seconds. a stroke
// ends when the key is released or when it closes a loop; its puffs then light up one after another and fade slowly.
// positions are in osu!pixels, and time only passes as update() gives it, so the smoke holds still while it gets none
class Smoke final {
   public:
    // advances the smoke by elapsedMS and follows the cursor while held.
    // puffWidth and screenPixel are in osu!pixels: how wide a puff is, and how big a pixel on the screen is
    void update(f64 elapsedMS, bool held, vec2 cursor, f32 puffWidth, f32 screenPixel);

    // draws the puffs with image, an osu!pixel p going to origin + axisX * p.x + axisY * p.y on the screen
    void draw(const Image *image, vec2 origin, vec2 axisX, vec2 axisY) const;

    void clear() { *this = Smoke{}; }

   private:
    struct Puff {
        vec2 pos;
        f32 angle;  // radians
        f32 spin;   // radians it turns by in its first moments
        f64 born;
        f64 strokeEnd;  // when its stroke ended
        f64 lightUp;    // when its final fade starts
    };

    [[nodiscard]] bool isFaded(const Puff &puff) const;
    // lets the puffs of the stroke light up and starts a new stroke
    void endStroke();

    // the oldest first. puffs of a new stroke can fade before the ones in front of them, and stay until those have too
    Mc::RingBuffer<Puff> puffs;
    f64 now{0.};
    f64 nextTick{0.};
    f32 puffWidth{0.f};            // the one of the last update()
    std::optional<vec2> lastPuff;  // where the stroke got to (none while the key is up)
    vec2 strokeStart{0.f};
    u32 strokeLength{0};  // the puffs laid since the stroke started, faded ones included
};
