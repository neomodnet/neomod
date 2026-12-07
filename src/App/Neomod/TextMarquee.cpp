// Copyright (c) 2026, kiwec, All rights reserved.
#include "TextMarquee.h"

#include "Engine.h"
#include "Graphics.h"
#include "Osu.h"
#include "Rect.h"
#include "types.h"
#include "Algorithms.h"

#include <cmath>
#include <string_view>

namespace {
constexpr f64 REST{3.};
constexpr f32 SPEED{30.f};  // per second
constexpr f32 GAP{48.f};
constexpr f32 FADE{20.f};
constexpr int FADE_STEPS{5};
}  // namespace

void TextMarquee::draw(std::string_view text, f32 textWidth, f32 x, f32 right, Mode mode, DrawText drawText) {
    const f64 now = engine->getTime();
    if(text != this->text) {
        this->text = text;
        this->startTime = now;
        this->resting = false;
    }

    if(x + textWidth <= right) {
        drawText(x, 1.f);
        return;
    }

    const f32 scale = Osu::getUIScale();
    const f32 period = textWidth + GAP * scale;
    const f64 cycle = REST + period / (SPEED * scale);
    if(mode == Mode::REST) {
        this->resting = true;
    } else if(this->resting && mode == Mode::LOOP) {
        this->resting = false;
        this->startTime = now;
    } else if(!this->resting && now - this->startTime >= cycle) {
        if(mode == Mode::LOOP)
            this->startTime += std::floor((now - this->startTime) / cycle) * cycle;
        else
            this->resting = true;
    }
    const f64 elapsed = now - this->startTime;
    const f32 offset = this->resting || elapsed < REST ? 0.f : (f32)(elapsed - REST) * SPEED * scale;

    const auto drawClipped = [&](f32 x0, f32 x1, f32 alpha) {
        x0 = std::round(x0);
        x1 = std::round(x1);
        if(x1 <= x0) return;
        g->pushClipRect(McRect(x0, 0, x1 - x0, (f32)osu->getVirtScreenHeight()));
        for(const f32 copyX : {x - offset, x - offset + period}) {
            if(copyX < x1 && copyX + textWidth > x0) drawText(copyX, alpha);
        }
        g->popClipRect();
    };

    // the left edge only fades while the text moves, and only as far as it moved.
    // this way neither copy start pops in or out of the fade.
    const f32 fadeRight = Mc::min(FADE * scale, (right - x) / 2);
    const f32 fadeLeft = Mc::min({fadeRight, offset, period - offset});
    drawClipped(x + fadeLeft, right - fadeRight, 1.f);
    for(int i = 0; i < FADE_STEPS; i++) {
        const f32 alpha = ((f32)i + 0.5f) / FADE_STEPS;
        const f32 from = (f32)i / FADE_STEPS;
        const f32 to = (f32)(i + 1) / FADE_STEPS;
        drawClipped(x + fadeLeft * from, x + fadeLeft * to, alpha);
        drawClipped(right - fadeRight * to, right - fadeRight * from, alpha);
    }
}
