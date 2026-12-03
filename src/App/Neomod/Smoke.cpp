// Copyright (c) 2026, WH, All rights reserved.
#include "Smoke.h"

#include "Algorithms.h"
#include "Color.h"
#include "Graphics.h"
#include "Image.h"
#include "VertexArrayObject.h"
#include "crypto.h"

#include <array>
#include <cmath>
#include <limits>

namespace {
// the cursor is followed 60 times a second
constexpr f64 TICK_MS = 1000. / 60.;

// puffs fade out from STROKE_ALPHA while their stroke goes on. when it ends, the ones still visible light up fully one
// after another and fade out from there, slowly at first
constexpr f32 STROKE_ALPHA = 0.6f;
constexpr f64 STROKE_FADE_MS = 4000.;
constexpr f64 LIGHT_UP_STAGGER_MS = 2.;
constexpr f64 FINAL_FADE_MS = 8000.;

constexpr f64 SPIN_MS = 500.;
constexpr f32 MAX_SPIN = 0.25f;

// a stroke of more puffs than this ends when it gets back this near to its start (screen pixels)
constexpr u32 LOOP_PUFFS = 50;
constexpr f32 LOOP_DISTANCE = 10.f;
// fast strokes get a puff every half puff width, at least this far apart (screen pixels)
constexpr f32 MIN_SPACING = 2.f;

constexpr f64 NEVER = std::numeric_limits<f64>::max();

f32 random01() { return (f32)((f64)crypto::prng::prand() / (f64)crypto::prng::PRAND_MAX); }

// rebuilt for every draw
CONSTINIT VertexArrayObject quads{DrawPrimitive::QUADS};
}  // namespace

void Smoke::update(f64 elapsedMS, bool held, vec2 cursor, f32 puffWidth, f32 screenPixel) {
    this->now += elapsedMS;
    this->puffWidth = puffWidth;

    std::erase_if(this->puffs, [now = this->now](const Puff &puff) {
        return puff.lightUp == NEVER ? now - puff.born >= STROKE_FADE_MS : now - puff.lightUp >= FINAL_FADE_MS;
    });

    if(this->now < this->nextTick) return;
    this->nextTick = (std::floor(this->now / TICK_MS) + 1.) * TICK_MS;

    if(!held) {
        this->endStroke();
        this->lastPuff.reset();
        return;
    }

    // puffs along the way from the last one to the cursor, half a puff apart, the last one short of the cursor.
    // where the cursor moves slower than that, one at the cursor each time
    if(!this->lastPuff || *this->lastPuff != cursor) {
        const f32 spacing = Mc::max(puffWidth / 2.f, MIN_SPACING * screenPixel);
        vec2 start = cursor;
        i32 steps = 1;
        if(this->lastPuff) {
            const vec2 way = cursor - *this->lastPuff;
            const f32 distance = vec::length(way);
            if(distance > spacing) {
                start = *this->lastPuff + way * (spacing / distance);
                steps = (i32)(distance / spacing);
            }
        }

        for(i32 i = 0; i < steps; i++) {
            const vec2 pos = start + (cursor - start) * ((f32)i / (f32)steps);
            if(this->strokeLength++ == 0) this->strokeStart = pos;
            this->lastPuff = pos;
            this->puffs.push_back(Puff{.pos = pos,
                                       .angle = random01() * 10.f,
                                       .spin = (random01() * 2.f - 1.f) * MAX_SPIN,
                                       .born = this->now,
                                       .strokeEnd = NEVER,
                                       .lightUp = NEVER});
        }
    }

    if(this->strokeLength > LOOP_PUFFS &&
       vec::length(*this->lastPuff - this->strokeStart) < LOOP_DISTANCE * screenPixel) {
        this->endStroke();
    }
}

void Smoke::endStroke() {
    if(this->strokeLength == 0) return;
    this->strokeLength = 0;

    // update() lets go of faded puffs first, so the ones without a stroke end are the visible ones of this stroke
    f64 lightUp = this->now;
    for(Puff &puff : this->puffs) {
        if(puff.strokeEnd != NEVER) continue;
        puff.strokeEnd = this->now;
        puff.lightUp = lightUp;
        lightUp += LIGHT_UP_STAGGER_MS;
    }
}

void Smoke::draw(const Image *image, vec2 origin, vec2 axisX, vec2 axisY) const {
    if(this->puffs.empty()) return;

    quads.clear();
    quads.reserve(this->puffs.size() * 4);

    const f32 halfWidth = this->puffWidth / 2.f;
    for(const Puff &puff : this->puffs) {
        f32 alpha = STROKE_ALPHA * (1.f - (f32)((Mc::min(this->now, puff.strokeEnd) - puff.born) / STROKE_FADE_MS));
        if(this->now >= puff.lightUp) {
            const f32 t = (f32)((this->now - puff.lightUp) / FINAL_FADE_MS);
            alpha = 1.f - t * t;
        }

        // the spin eases out
        const f32 spun = (f32)Mc::min((this->now - puff.born) / SPIN_MS, 1.);
        const f32 angle = puff.angle + puff.spin * spun * (2.f - spun);
        const f32 cosine = std::cos(angle) * halfWidth, sine = std::sin(angle) * halfWidth;
        const vec2 right = axisX * cosine + axisY * sine;
        const vec2 down = axisY * cosine - axisX * sine;
        const vec2 center = origin + axisX * puff.pos.x + axisY * puff.pos.y;
        const auto corner = [](vec2 p) { return vec3{p.x, p.y, 0.f}; };
        quads.addVertices(std::array{corner(center - right - down), corner(center + right - down),
                                     corner(center + right + down), corner(center - right + down)});
        quads.addTexcoords(std::array{vec2{0.f, 0.f}, vec2{1.f, 0.f}, vec2{1.f, 1.f}, vec2{0.f, 1.f}});

        const Color color = argb(alpha, 255, 255, 255);
        quads.addColors(std::array{color, color, color, color});
    }

    g->setBlendMode(DrawBlendMode::ADDITIVE);
    g->setColor(Colors::WHITE);
    image->bind();
    g->drawVAO(&quads);
    image->unbind();
    g->setBlendMode(DrawBlendMode::ALPHA);
}
