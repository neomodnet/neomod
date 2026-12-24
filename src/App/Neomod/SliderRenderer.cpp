// Copyright (c) 2016, PG, All rights reserved.
#include "SliderRenderer.h"

#include "OsuConVars.h"
#include "Engine.h"
#include "GameRules.h"
#include "Image.h"
#include "RenderTarget.h"
#include "ResourceManager.h"
#include "Shader.h"
#include "Skin.h"
#include "VertexArrayObject.h"
#include "Logging.h"
#include "Graphics.h"
#include "Matrices.h"
#include "Rect.h"
#include "Algorithms.h"

#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>
#include <cassert>

namespace SliderRenderer {

namespace {  // static namespace

Shader *s_FIELD_SHADER{nullptr};      // accumulates the body's distance field into the framebuffer (MAX blend)
Shader *s_COMPOSITE_SHADER{nullptr};  // shades the accumulated field once per pixel while drawing it to screen
Shader *s_GRADIENT_SHADER{nullptr};   // the same with the skin's slidergradient.png (slider_use_gradient_image)

// compiling them can take long enough to drop frames, so the first baked mesh creates them ahead of the first draw
void load_shaders() {
    if(s_FIELD_SHADER == nullptr) s_FIELD_SHADER = resourceManager->createShaderAuto("sliderField");
    if(s_COMPOSITE_SHADER == nullptr) s_COMPOSITE_SHADER = resourceManager->createShaderAuto("sliderComposite");
    if(s_GRADIENT_SHADER == nullptr) s_GRADIENT_SHADER = resourceManager->createShaderAuto("sliderGradient");
}

// analytic SDF body: each kept curve point emits one equal-size block = a slab quad (4 verts) + a cap/join fan of
// SDF_FAN_SLICES triangles (its center, then the rim corners), drawn through SDF_BLOCK_INDICES. these must stay in
// lockstep: if VERTS_PER_SDF_BLOCK doesn't match the emitted count, drawn_blocks() snake-snapping rounds the draw range
// to the wrong boundary and clips the static end cap
constexpr i32 SDF_FAN_SLICES{4};
constexpr i32 VERTS_PER_SDF_BLOCK{4 + 1 + SDF_FAN_SLICES + 1};
static_assert(SDF_FAN_SLICES % 2 == 0, "the rim is symmetric around a corner in the middle");
constexpr auto SDF_BLOCK_INDICES = [] {
    std::array<u16, 6 + SDF_FAN_SLICES * 3> indices{0, 1, 2, 0, 2, 3};
    for(u16 k = 0; k < SDF_FAN_SLICES; ++k) {
        indices[6 + k * 3] = 4;
        indices[6 + k * 3 + 1] = 5 + k;
        indices[6 + k * 3 + 2] = 6 + k;
    }
    return indices;
}();

// blocks only cover where their feature is nearer than the curve points up to CLIP_WINDOW away along the curve
constexpr i32 CLIP_WINDOW{64};
constexpr f32 CLIP_MARGIN{1.0f};  // overlap past the clipped boundary, like seamMargin

// curve points nearer than this are the same spot, with no direction or cut between them
constexpr f32 DIR_EPS{0.01f};

// relative to the center: the center, then the rim counterclockwise
struct FanOutline {
    std::array<vec2, SDF_FAN_SLICES + 2> corners;
    uSz count;
};

// the kept points within CLIP_WINDOW along the curve, relative to the current one, with where their cut lies (keep
// dot(p, q) <= edge), padded to whole blocks of LANES with points at the center, whose cut reaches nothing.
// structure of arrays, so that the checks against all of them vectorize
struct Nearby {
    static constexpr uSz LANES{8};
    std::array<f32, 2 * (uSz)CLIP_WINDOW + LANES> x, y, edge;
    uSz count;
};

// cuts the fan down to what's no nearer to any of the others than to its center, false if nothing was cut
bool cut_fan(FanOutline &fan, const Nearby &others) {
    if(others.count == 0) return false;
    bool changed = false;
    std::array<vec2, (SDF_FAN_SLICES + 2) * 2UZ> cut{};  // each edge passes on at most two corners
    // unused corners sit at the center, which no cut reaches
    Mc::fill(fan.corners.begin() + (sSz)fan.count, fan.corners.end(), vec2{0.0f, 0.0f});
    // the ones in the block from `from` on cutting off enough corners for the two new ones to fit
    const auto cutting = [&](uSz block, uSz from) {
        std::array<u32, Nearby::LANES> past{};
        for(uSz k = 1; k < fan.corners.size(); ++k) {
            const vec2 corner = fan.corners[k];
            for(uSz t = 0; t < Nearby::LANES; ++t)
                past[t] +=
                    (u32)(corner.x * others.x[block + t] + corner.y * others.y[block + t] > others.edge[block + t]);
        }
        const auto enough = (u32)(Mc::max(fan.count + 2, fan.corners.size() + 1) - fan.corners.size());
        u32 found = 0;
        for(uSz t = 0; t < Nearby::LANES; ++t) found |= (u32)(past[t] >= enough) << t;
        return found & (~0u << from);
    };
    for(uSz block = 0; block < others.count; block += Nearby::LANES) {
        for(u32 found = cutting(block, 0); found != 0;) {
            const uSz t = (uSz)std::countr_zero(found);
            found &= found - 1;
            const vec2 q{others.x[block + t], others.y[block + t]};
            const f32 edge = others.edge[block + t];
            // the corners left plus two new ones per run of cut off corners have to fit, otherwise the cut is skipped.
            // fans wider than a half-disc can lose two runs to one cut
            uSz past = 0, firstPast = 0, lastPast = 0;
            for(uSz k = 1; k < fan.count; ++k) {
                if(!(vec::dot(fan.corners[k], q) > edge)) continue;
                if(past++ == 0) firstPast = k;
                lastPast = k;
            }
            const uSz runs = lastPast - firstPast + 1 == past ? 1 : 2;
            if(past == 0 || fan.count - past + 2 * runs > fan.corners.size()) continue;

            uSz count = 0;
            for(uSz k = 0; k < fan.count; ++k) {
                const vec2 a = fan.corners[k], b = fan.corners[k + 1 < fan.count ? k + 1 : 0];
                const f32 da = vec::dot(a, q) - edge, db = vec::dot(b, q) - edge;
                if(da <= 0.0f) cut[count++] = a;
                if((da < 0.0f && db > 0.0f) || (da > 0.0f && db < 0.0f)) cut[count++] = a + (b - a) * (da / (da - db));
            }
            if(count > fan.corners.size()) continue;
            Mc::copy_n(cut.begin(), count, fan.corners.begin());
            Mc::fill(fan.corners.begin() + (sSz)count, fan.corners.end(), vec2{0.0f, 0.0f});
            fan.count = count;
            changed = true;
            // the rest of the block, against the smaller fan
            found = cutting(block, t + 1);
        }
    }
    return changed;
}

// how far the slab of a segment from the origin along dir (s0 to s1 lengthwise) reaches to its left and right
std::array<f32, 2> band_reach(const Nearby &others, vec2 offset, vec2 dir, f32 s0, f32 s1, f32 r) {
    const vec2 left{-dir.y, dir.x};
    std::array<f32, Nearby::LANES> reachL{}, reachR{};  // per lane, so that the loop vectorizes
    reachL.fill(r);
    reachR.fill(r);
    for(uSz block = 0; block < others.count; block += Nearby::LANES) {
        for(uSz t = 0; t < Nearby::LANES; ++t) {
            const vec2 q = vec2{others.x[block + t], others.y[block + t]} + offset;
            const f32 qn = vec::dot(q, left);
            const f32 h = std::abs(qn);
            // q is nearer than the line above |q - foot|^2 / (2 h), which is convex along the band, so its ends bound it
            const f32 qt = vec::dot(q, dir);
            const f32 bound = (Mc::max((qt - s0) * (qt - s0), (qt - s1) * (qt - s1)) + h * h) / (2.0f * h);
            reachL[t] = Mc::min(reachL[t], qn > 0.0f ? bound : std::numeric_limits<f32>::infinity());
            reachR[t] = Mc::min(reachR[t], qn < 0.0f ? bound : std::numeric_limits<f32>::infinity());
        }
    }
    return {Mc::min(*Mc::min_element(reachL.begin(), reachL.end()) + CLIP_MARGIN, r),
            Mc::min(*Mc::min_element(reachR.begin(), reachR.end()) + CLIP_MARGIN, r)};
}

// what a nearby point needs to clip a block, a little looser for rounding and without divisions or roots
struct ClipTest {
    // the slab from the point back along -dir
    vec2 dir{0.0f, 0.0f};
    f32 halfLength{0.0f};
    f32 slabEnd{0.0f};     // halfLength + 1
    f32 slabReach{-1.0f};  // 2 (r - CLIP_MARGIN / 2), negative without a slab
    // the fan sector of radius R, spreading to each side of mid
    vec2 mid{0.0f, 0.0f};
    f32 alongScale{0.0f};  // 2 R cos(spread), 0 without a fan
    f32 sideScale{0.0f};   // 2 R sin(spread) - 2 CLIP_MARGIN
    f32 inSpread{2.0f};    // cos(spread) |cos(spread)|, below -1 for a sector all around
    f32 nearReach{-1.0f};  // (2 (R - CLIP_MARGIN))^2

    [[nodiscard]] bool passes(vec2 q) const {
        // in the lens beside the slab where band_reach() can reach less than r - CLIP_MARGIN / 2
        const f32 along = std::abs(vec::dot(q, this->dir) + this->halfLength) + this->slabEnd;
        const f32 side = std::abs(q.y * this->dir.x - q.x * this->dir.y);
        const bool slab = along * along + side * side < this->slabReach * side;

        // the sector reaching past the cut, |q|^2 / 2 + CLIP_MARGIN |q|, with |fanSide| <= |q| in the margin
        const f32 q2 = vec::dot(q, q);
        const f32 fanAlong = vec::dot(q, this->mid);
        const f32 fanSide = std::abs(q.y * this->mid.x - q.x * this->mid.y);
        const bool outside = q2 < fanAlong * this->alongScale + fanSide * this->sideScale;
        // strict, so that the point itself (q = 0) fails; & rather than &&, which keeps GCC from vectorizing it
        const bool inside = (q2 * this->inSpread < fanAlong * std::abs(fanAlong)) & (q2 < this->nearReach);
        return slab | outside | inside;
    }
};

static_assert(CLIP_WINDOW <= 64);

// bit d - 1: whether the point d steps from x/y toward STEP passes, for d up to count (reads LANES - 1 past it)
template <sSz STEP>
u64 mark_clippers(const ClipTest &test, const f32 *x, const f32 *y, uSz count, vec2 center) {
    u64 marks = 0;
    for(uSz d = 1; d <= count; d += Nearby::LANES) {
        u32 found = 0;
        for(uSz t = 0; t < Nearby::LANES; ++t) {
            const sSz k = STEP * (sSz)(d + t);
            found |= (u32)test.passes(vec2{x[k], y[k]} - center) << t;
        }
        marks |= (u64)found << (d - 1);
    }
    return count < 64 ? marks & ((1ULL << count) - 1) : marks;
}

// the [first, last) blocks the drawn part from/to covers, rounded inward
std::pair<i32, i32> drawn_blocks(const VertexArrayObject &vao, f32 from, f32 to, i32 blockVerts) {
    const auto numVerts = (f32)vao.getNumVertices();
    return {((i32)(numVerts * Mc::clamp(from, 0.0f, 1.0f)) + blockVerts - 1) / blockVerts,
            (i32)(numVerts * Mc::clamp(to, 0.0f, 1.0f)) / blockVerts};
}

// SDF disc (snake heads, per-point bodies): a centered 2r quad whose corner texcoords (+/-1) make length(texcoord) the
// radial distance, matching the baked body's encoding
static CONSTINIT VertexArrayObject s_DISC_QUAD_SDF{DrawPrimitive::TRIANGLES};
f32 s_DISC_QUAD_RADIUS{0.0f};

bool visible(const Body &b) {
    return cv::slider_alpha_multiplier.getFloat() > 0.0f && b.alpha > 0.0f && (b.mesh == nullptr || b.mesh->vao);
}

// debug modes draw the shape directly, without a field
bool debug_drawn(const Body &b) {
    return b.mesh ? cv::slider_debug_draw_square_vao.getBool() : cv::slider_debug_draw.getBool();
}

// [first, last) of the points the body draws
std::pair<uSz, uSz> drawn_points(const Body &b) {
    const uSz n = b.points.size();
    return {Mc::clamp<uSz>((uSz)std::round((f64)n * b.from), 0UZ, n),
            Mc::clamp<uSz>((uSz)std::round((f64)n * b.to), 0UZ, n)};
}

// fuck oob sliders
bool is_offscreen(vec2 point, f32 radius, vec2 target) {
    return point.x < -radius * 2 || point.x > target.x + radius * 2 || point.y < -radius * 2 ||
           point.y > target.y + radius * 2;
}

// what draw() composites: everything the body's field can cover, clamped to the target
McIRect composite_area(const Body &b, vec2 target) {
    vec2 lo{(std::numeric_limits<f32>::max)()}, hi{std::numeric_limits<f32>::lowest()};
    if(b.mesh && b.mesh->bounds.x <= b.mesh->bounds.z) {
        const vec4 &bounds = b.mesh->bounds;
        Matrix4 transform;
        transform.scale(b.scale);
        if(b.rotation != 0.0f) transform.rotateZ(b.rotation);
        transform.translate(b.translation.x, b.translation.y, 0.0f);
        for(const vec2 corner : std::array{vec2{bounds.x, bounds.y}, vec2{bounds.z, bounds.y}, vec2{bounds.x, bounds.w},
                                           vec2{bounds.z, bounds.w}}) {
            const vec3 p = transform * vec3{corner, 0.0f};
            lo = vec::min(lo, vec2{p.x, p.y});
            hi = vec::max(hi, vec2{p.x, p.y});
        }
    }
    const f32 radius = b.hitcircleDiameter / 2.0f;
    const auto addDisc = [&](vec2 point) {
        if(is_offscreen(point, radius, target)) return;
        lo = vec::min(lo, point - radius);
        hi = vec::max(hi, point + radius);
    };
    const auto [first, last] = drawn_points(b);
    for(uSz i = first; i < last; ++i) addDisc(b.points[i]);
    for(const vec2 point : b.alwaysPoints) addDisc(point);

    const f32 pixelFudge = 2.0f;
    const i32 minX = (i32)std::floor(Mc::clamp(lo.x - pixelFudge, 0.0f, target.x));
    const i32 minY = (i32)std::floor(Mc::clamp(lo.y - pixelFudge, 0.0f, target.y));
    const i32 maxX = (i32)std::ceil(Mc::clamp(hi.x + pixelFudge, 0.0f, target.x));
    const i32 maxY = (i32)std::ceil(Mc::clamp(hi.y + pixelFudge, 0.0f, target.y));
    return {minX, minY, maxX - minX, maxY - minY};
}

void draw_discs(Mc::span<const vec2> points, f32 radius, vec2 target) {
    if(radius != s_DISC_QUAD_RADIUS) {
        s_DISC_QUAD_RADIUS = radius;
        s_DISC_QUAD_SDF.clear();
        const std::array<vec2, 4> corners{vec2{-1, -1}, vec2{-1, 1}, vec2{1, 1}, vec2{1, -1}};
        for(i32 k : std::array<i32, 6>{0, 1, 2, 0, 2, 3}) {
            s_DISC_QUAD_SDF.addVertex(corners[k] * radius);
            s_DISC_QUAD_SDF.addTexcoord(corners[k]);
        }
    }

    g->pushTransform();
    {
        // now, translate and draw the disc for every curve point
        vec2 prev{0.0f};
        for(const vec2 point : points) {
            if(is_offscreen(point, radius, target)) continue;

            g->translate(point.x - prev.x, point.y - prev.y, 0);
            g->drawVAO(&s_DISC_QUAD_SDF);

            prev = point;
        }
    }
    g->popTransform();
}

// draws the body's geometry into its field
void draw_shape(const Body &b, vec2 target) {
    const f32 radius = b.hitcircleDiameter / 2.0f;
    if(b.mesh) {
        VertexArrayObject *vao = b.mesh->vao.get();
        const auto drawBlocks = [&](i32 from, i32 to, f32 unclipRadius) {
            if(from >= to) return;
            s_FIELD_SHADER->setUniform1f("unclipRadius", unclipRadius);
            vao->setDrawRange(from * (i32)SDF_BLOCK_INDICES.size(), to * (i32)SDF_BLOCK_INDICES.size());
            g->drawVAO(vao);
        };
        const i32 numBlocks = (i32)vao->getNumVertices() / VERTS_PER_SDF_BLOCK;
        const auto [first, last] = drawn_blocks(*vao, b.from, b.to, VERTS_PER_SDF_BLOCK);
        // blocks within CLIP_WINDOW of a cut end can be clipped by points that aren't drawn
        const i32 clippedFirst = first > 0 ? Mc::min(first + CLIP_WINDOW, last) : first;
        const i32 clippedLast = last < numBlocks ? Mc::max(last - CLIP_WINDOW, clippedFirst) : last;
        g->pushTransform();
        {
            g->scale(b.scale, b.scale);
            if(b.rotation != 0.0f) g->rotate(b.rotation);
            g->translate(b.translation.x, b.translation.y);
            /// g->scale(scaleToApplyAfterTranslationX, scaleToApplyAfterTranslationY); // aspire slider
            /// distortions

            drawBlocks(first, clippedFirst, b.mesh->radius);
            drawBlocks(clippedFirst, clippedLast, 0.0f);
            drawBlocks(clippedLast, last, b.mesh->radius);
        }
        g->popTransform();
    } else {
        const auto [first, last] = drawn_points(b);
        draw_discs(b.points.subspan(first, last - first), radius, target);
    }

    // the moving snake ends: discs with the same texcoord encoding as the rest
    if(!b.alwaysPoints.empty()) draw_discs(b.alwaysPoints, radius, target);
}

// draws a hitcircle image at every drawn point, or the mesh (of squares when baked in debug mode)
void draw_debug(const Body &b) {
    const Image *hitcircleImage = b.skinSettings.i_hitcircle;
    const Color dimmedColor = Colors::scale(b.undimmedColor, b.colorRGBMultiplier);

    g->setColor(Color(dimmedColor).setA(b.alpha * cv::slider_alpha_multiplier.getFloat()));

    if(hitcircleImage) hitcircleImage->bind();
    g->pushTransform();
    if(b.mesh) {
        const auto [first, last] = drawn_blocks(*b.mesh->vao, b.from, b.to, 6);  // HACKHACK: hardcoded magic number
        b.mesh->vao->setDrawRange(first * 6, Mc::max(first, last) * 6);

        g->scale(b.scale, b.scale);
        if(b.rotation != 0.0f) g->rotate(b.rotation);
        g->translate(b.translation.x, b.translation.y);

        g->drawVAO(b.mesh->vao.get());
    } else {
        f32 circleImageScale = b.hitcircleDiameter;
        f32 width{0.f}, height{0.f};
        if(hitcircleImage) {
            circleImageScale /= (f32)hitcircleImage->getWidth();
            width = (f32)hitcircleImage->getWidth();
            height = (f32)hitcircleImage->getHeight();
        }

        const f32 circleImageScaleInv = (1.0f / circleImageScale);

        const f32 x = (-width / 2.0f);
        const f32 y = (-height / 2.0f);
        const f32 z = -1.0f;

        g->scale(circleImageScale, circleImageScale);

        const auto [first, last] = drawn_points(b);
        for(uSz i = first; i < last; i++) {
            const vec2 point = b.points[i] * circleImageScaleInv;

            auto quad = VertexArrayObject::temp(DrawPrimitive::QUADS);
            {
                quad->addTexcoord(0, 0);
                quad->addVertex(point.x + x, point.y + y, z);

                quad->addTexcoord(0, 1);
                quad->addVertex(point.x + x, point.y + y + height, z);

                quad->addTexcoord(1, 1);
                quad->addVertex(point.x + x + width, point.y + y + height, z);

                quad->addTexcoord(1, 0);
                quad->addVertex(point.x + x + width, point.y + y, z);
            }
            g->drawVAO(quad.get());
        }
    }
    g->popTransform();
    if(hitcircleImage) hitcircleImage->unbind();
}

Color get_rainbow_color(i32 rainbowTime, f32 initOffset) {
    const f64 frequency = .3f;
    const f64 time = engine->getTime() * 20.;

    const Channel red = (Channel)(std::sin(frequency * (time * initOffset) + 0 + rainbowTime) * 127.) + 128;
    const Channel green = (Channel)(std::sin(frequency * (time * initOffset) + 2 + rainbowTime) * 127.) + 128;
    const Channel blue = (Channel)(std::sin(frequency * (time * initOffset) + 4 + rainbowTime) * 127.) + 128;

    return rgb(red, green, blue);
}

forceinline Color get_body_color(const SkinSettings &settings, bool doRainbow, i32 rainbowTime, f32 colorRGBMultiplier,
                                 Color undimmedColor) {
    if(doRainbow) {
        return get_rainbow_color(rainbowTime, 1.5f);
    } else {
        const Color undimmedBodyColor =
            settings.o_slider_track_overridden ? settings.c_slider_track_override : undimmedColor;

        return Colors::scale(undimmedBodyColor, colorRGBMultiplier);
    }
}

forceinline Color get_border_color(const SkinSettings &settings, bool doRainbow, i32 rainbowTime,
                                   f32 colorRGBMultiplier, Color undimmedColor) {
    if(doRainbow) {
        return get_rainbow_color(rainbowTime, 1.f);
    } else {
        const Color undimmedBorderColor =
            cv::slider_border_tint_combo_color.getBool() ? undimmedColor : settings.c_slider_border;

        return Colors::scale(undimmedBorderColor, colorRGBMultiplier);
    }
}

// the composite shades five regions of radial (1 at the centerline, 0 at the edge): shadow, shadow -> border transition,
// border, border -> body transition and body. a linear field leaves a big body's narrow transitions only a few of the
// target's 8-bit levels (each spanning several pixels: a staircase), so the field gives them extra levels. it stays
// linear within each region, so the composite shades the stored value directly
struct FieldEncoding {
    // the field is the sum of these clamped linear pieces of radial (from, to, rise): a base slope over the whole body
    // and the remaining levels over the transitions
    std::array<vec3, 3> pieces;
    vec4 regionEnds;  // the field where the regions end, past its range for a region that reaches the centerline
    // the shadow, shadow -> border, border -> body and body ramps' position: field * rampScale + rampBias
    vec4 rampScale;
    vec4 rampBias;
};

FieldEncoding field_encoding() {
    constexpr f32 shadowSize = 0.08f, borderSize = 0.11f, transitionSize = 0.011f;
    constexpr f32 baseSlope = 168.0f / 255.0f;  // per radial; leaves the body ~134 of the levels
    const f32 feather = cv::slider_border_feather.getFloat();
    const f32 border = Mc::max((borderSize + feather) * cv::slider_border_size_multiplier.getFloat(), 0.0f);
    const f32 transition = Mc::max(transitionSize + feather, 0.0f);

    // where each ramp runs from 0 to 1, in radial, and the region it shades
    const std::array<vec2, 4> ramps{{{0.0f, shadowSize - transition},
                                     {shadowSize - transition, shadowSize + transition},
                                     {shadowSize + border - transition, shadowSize + border + transition},
                                     {shadowSize + border + transition, 1.0f}}};
    constexpr std::array<int, 4> rampRegions{0, 1, 3, 4};

    // a thin border's transitions overlap, the border -> body one wins
    const f32 bodyTransition = ramps[2].x;
    const std::array<f32, 4> starts{Mc::min(ramps[1].x, bodyTransition), Mc::min(ramps[1].y, bodyTransition),
                                    bodyTransition, ramps[2].y};

    // the regions' bounds in radial, 0 to 1
    std::array<f32, 6> knots{};
    knots[5] = 1.0f;
    for(int i = 0; i < 4; ++i) knots[i + 1] = Mc::clamp(starts[i], knots[i], 1.0f);

    FieldEncoding enc{};
    const std::array<bool, 2> transitions{knots[2] > knots[1], knots[4] > knots[3]};
    const int numTransitions = (int)transitions[0] + (int)transitions[1];
    const f32 base = numTransitions > 0 ? baseSlope : 1.0f;
    const f32 boost = numTransitions > 0 ? (1.0f - base) / (f32)numTransitions : 0.0f;
    enc.pieces = {vec3{0.0f, 1.0f, base}, vec3{knots[1], knots[2], transitions[0] ? boost : 0.0f},
                  vec3{knots[3], knots[4], transitions[1] ? boost : 0.0f}};

    // what the field stores at the knots
    std::array<f32, 6> levels{};
    for(int i = 0; i < 6; ++i)
        for(const vec3 &piece : enc.pieces)
            levels[i] += piece.z * Mc::clamp((knots[i] - piece.x) / Mc::max(piece.y - piece.x, 1e-6f), 0.0f, 1.0f);
    for(int i = 0; i < 4; ++i) enc.regionEnds[i] = knots[i + 1] < 1.0f ? levels[i + 1] : 2.0f;

    for(int i = 0; i < 4; ++i) {
        const int r = rampRegions[i];
        // radial = knots[r] + (field - levels[r]) * slope within the region
        const f32 slope = (knots[r + 1] - knots[r]) / Mc::max(levels[r + 1] - levels[r], 1e-6f);
        const f32 length = Mc::max(ramps[i].y - ramps[i].x, 1e-6f);
        enc.rampScale[i] = slope / length;
        enc.rampBias[i] = (knots[r] - levels[r] * slope - ramps[i].x) / length;
    }
    return enc;
}

// the field shader's pieces, of the distance to the nearest curve feature (d = 1 - radial); just radial for the
// gradient image
void set_field_encoding_uniforms(Shader *shader, const FieldEncoding &enc, bool linear) {
    vec3 scale, bias, rise;
    for(int i = 0; i < 3; ++i) {
        const vec3 piece = !linear ? enc.pieces[i] : i == 0 ? vec3{0.0f, 1.0f, 1.0f} : vec3{0.0f};
        // (1 - d - from) / (to - from)
        const f32 width = Mc::max(piece.y - piece.x, 1e-6f);
        scale[i] = -1.0f / width;
        bias[i] = (1.0f - piece.x) / width;
        rise[i] = piece.z;
    }
    shader->setUniform3f("encodeScale", scale.x, scale.y, scale.z);
    shader->setUniform3f("encodeBias", bias.x, bias.y, bias.z);
    shader->setUniform3f("encodeRise", rise.x, rise.y, rise.z);
}

struct UniformCache {
    // convar-dependent settings (updated by convar callbacks)
    i32 style{-1};
    f32 bodyAlphaMultiplier{-1.0f};
    f32 bodyColorSaturation{-1.0f};
    f32 borderSizeMultiplier{-1.0f};

    // uniforms that change often (colors)
    Color lastBorderColor{};
    Color lastBodyColor{};

    bool needsConfigUpdate{true};  // for convar-based uniforms

    u32 shaderLoad{0};  // which load of the shader has them (see Shader::getLoadCount())
};

static CONSTINIT UniformCache s_uniformCache{};

// helper function to update color uniforms (after ->enable-ing the shader)
void update_shader_color_uniforms(Shader *shader, Color borderColor, Color bodyColor) {
    assert(!!shader);
    if(s_uniformCache.lastBorderColor != borderColor) {
        shader->setUniform3f("colBorder", borderColor.Rf(), borderColor.Gf(), borderColor.Bf());
        s_uniformCache.lastBorderColor = borderColor;
    }

    if(s_uniformCache.lastBodyColor != bodyColor) {
        shader->setUniform3f("colBody", bodyColor.Rf(), bodyColor.Gf(), bodyColor.Bf());
        s_uniformCache.lastBodyColor = bodyColor;
    }
}

// check if convar-dependent uniforms need to be updated (after ->enable-ing the shader)
void update_shader_config_uniforms(Shader *shader) {
    assert(!!shader);
    if(!s_uniformCache.needsConfigUpdate) return;

    const i32 newStyle = cv::slider_osu_next_style.getBool() ? 1 : 0;
    const f32 newBodyAlpha = cv::slider_body_alpha_multiplier.getFloat();
    const f32 newBodySat = cv::slider_body_color_saturation.getFloat();
    const f32 newBorderSize = cv::slider_border_size_multiplier.getFloat();

    if(s_uniformCache.style != newStyle) {
        shader->setUniform1i("style", newStyle);
        s_uniformCache.style = newStyle;
    }

    if(s_uniformCache.bodyAlphaMultiplier != newBodyAlpha) {
        shader->setUniform1f("bodyAlphaMultiplier", newBodyAlpha);
        s_uniformCache.bodyAlphaMultiplier = newBodyAlpha;
    }

    if(s_uniformCache.bodyColorSaturation != newBodySat) {
        shader->setUniform1f("bodyColorSaturation", newBodySat);
        s_uniformCache.bodyColorSaturation = newBodySat;
    }

    if(s_uniformCache.borderSizeMultiplier != newBorderSize) {
        shader->setUniform1f("borderSizeMultiplier", newBorderSize);
        s_uniformCache.borderSizeMultiplier = newBorderSize;
    }

    const FieldEncoding enc = field_encoding();
    shader->setUniform4f("regionEnds", enc.regionEnds.x, enc.regionEnds.y, enc.regionEnds.z, enc.regionEnds.w);
    shader->setUniform4f("rampScale", enc.rampScale.x, enc.rampScale.y, enc.rampScale.z, enc.rampScale.w);
    shader->setUniform4f("rampBias", enc.rampBias.x, enc.rampBias.y, enc.rampBias.z, enc.rampBias.w);

    s_uniformCache.needsConfigUpdate = false;
}

void set_shader_channel_uniform(Shader *shader, u8 channel) {
    shader->setUniform4f("channel"sv, channel == 0 ? 1.0f : 0.0f, channel == 1 ? 1.0f : 0.0f,
                         channel == 2 ? 1.0f : 0.0f, channel == 3 ? 1.0f : 0.0f);
}

// a body added to the active batch, its points copied to the batch (see body_of())
struct Entry {
    u32 id;
    u8 channel{0};  // the render target channel its field goes into
    bool debug;     // drawn without a field, so it has no area or channel
    Body body;      // without its spans
    uSz pointsAt;
    uSz numPoints;
    uSz numAlwaysPoints;
    McIRect area;           // what its composite covers
    const Image *gradient;  // the skin's slidergradient.png when it takes the place of the dynamic colors and border
};

// the active Batch, kept around for the capacity
struct BatchState {
    RenderTarget *rt{nullptr};
    std::vector<Entry> entries;  // in the order they were added
    std::vector<vec2> points;
    // entries[residentBegin, residentEnd) have their fields in rt, the ones after are pending
    uSz residentBegin{0};
    uSz residentEnd{0};
};
BatchState s_batch;

Body body_of(const Entry &entry) {
    Body b = entry.body;
    b.points = {s_batch.points.data() + entry.pointsAt, entry.numPoints};
    b.alwaysPoints = {s_batch.points.data() + entry.pointsAt + entry.numPoints, entry.numAlwaysPoints};
    return b;
}

// the index of the entry added as id in [from, to), to when there's none
uSz find_entry(u32 id, uSz from, uSz to) {
    while(from < to && s_batch.entries[from].id != id) ++from;
    return from;
}

// gives the entries from first on their channels until one doesn't fit, returns its index: overlapping fields need
// different channels
uSz assign_channels(uSz first) {
    uSz end = first;
    for(; end < s_batch.entries.size(); ++end) {
        Entry &entry = s_batch.entries[end];
        if(entry.debug) continue;

        u32 taken = 0;
        for(uSz i = first; i < end; ++i)
            if(!s_batch.entries[i].debug && s_batch.entries[i].area.intersects(entry.area))
                taken |= 1u << s_batch.entries[i].channel;

        const u32 free = ~taken & 0xfu;
        if(free == 0) break;
        entry.channel = (u8)std::countr_zero(free);
    }
    return end;
}

// renders the fields of the entries from first on, as many as fit into one pass
void render_fields(uSz first) {
    load_shaders();  // in case no mesh was baked before

    s_batch.residentBegin = first;
    s_batch.residentEnd = assign_channels(first);

    const vec2 target = s_batch.rt->getSize();
    const bool blending = g->getBlending();
    const DrawBlendMode blendMode = g->getBlendMode();
    g->pushTransform();
    {
        // the bodies' own transforms place them, wherever draw() was called from
        Matrix4 identity;
        g->setWorldMatrix(identity);

        s_batch.rt->enable(/*clear=*/false);

        // only the composite areas have to start out empty: clearing the whole target instead makes tile-based GPUs
        // clear and store every tile of it
        g->setBlending(false);
        g->setColor({});
        for(uSz i = first; i < s_batch.residentEnd; ++i) {
            if(s_batch.entries[i].debug) continue;
            const McIRect &area = s_batch.entries[i].area;
            g->fillRect(area.getX(), area.getY(), area.getWidth(), area.getHeight());
        }
        g->setBlending(true);

        // accumulate the distance fields: each primitive MAX-blends its radial gradient into its body's channel, so
        // the union needs no depth buffer at all and self-overlapping geometry (retraced/aspire curves stack
        // thousands of blocks on the same pixels) costs only trivial blended fills. the expensive gradient shading
        // runs exactly once per covered pixel in composite().
        g->setBlendMode(DrawBlendMode::MAX);
        const FieldEncoding enc = field_encoding();
        s_FIELD_SHADER->enable();
        for(uSz i = first; i < s_batch.residentEnd; ++i) {
            const Entry &entry = s_batch.entries[i];
            if(entry.debug) continue;
            set_shader_channel_uniform(s_FIELD_SHADER, entry.channel);
            // the gradient image is sampled at the field value itself
            set_field_encoding_uniforms(s_FIELD_SHADER, enc, /*linear=*/entry.gradient != nullptr);
            draw_shape(body_of(entry), target);
        }
        s_FIELD_SHADER->disable();

        s_batch.rt->disable();
    }
    g->popTransform();
    g->setBlending(blending);
    g->setBlendMode(blendMode);
}

// shades the accumulated field while compositing it: colors are only needed here, and the body's fade rides along as a
// uniform instead of the framebuffer color modulation
void composite(const Entry &entry) {
    const Body &b = entry.body;
    const McIRect &area = entry.area;
    const f32 alpha = b.alpha * cv::slider_alpha_multiplier.getFloat();

    if(const Image *gradient = entry.gradient) {
        s_GRADIENT_SHADER->enable();
        {
            s_GRADIENT_SHADER->setUniform1f("colorRGBMultiplier", b.colorRGBMultiplier);
            s_GRADIENT_SHADER->setUniform1f("alphaMultiplier", alpha);
            set_shader_channel_uniform(s_GRADIENT_SHADER, entry.channel);
            gradient->bind(1);  // tex1, drawRect() binds the field to unit 0
            s_batch.rt->drawRect(area.getX(), area.getY(), area.getWidth(), area.getHeight());
            gradient->unbind();
        }
        s_GRADIENT_SHADER->disable();
        return;
    }

    const bool doRainbow = cv::slider_rainbow.getBool();
    const Color borderColor = b.borderColor ? Colors::scale(*b.borderColor, b.colorRGBMultiplier)
                                            : get_border_color(b.skinSettings, doRainbow, b.sliderTimeForRainbow,
                                                               b.colorRGBMultiplier, b.undimmedColor);
    const Color bodyColor =
        get_body_color(b.skinSettings, doRainbow, b.sliderTimeForRainbow, b.colorRGBMultiplier, b.undimmedColor);

    s_COMPOSITE_SHADER->enable();
    {
        if(const u32 load = s_COMPOSITE_SHADER->getLoadCount(); s_uniformCache.shaderLoad != load)
            s_uniformCache = {.shaderLoad = load};
        update_shader_config_uniforms(s_COMPOSITE_SHADER);
        update_shader_color_uniforms(s_COMPOSITE_SHADER, borderColor, bodyColor);
        s_COMPOSITE_SHADER->setUniform1f("alphaMultiplier", alpha);
        set_shader_channel_uniform(s_COMPOSITE_SHADER, entry.channel);
        s_batch.rt->drawRect(area.getX(), area.getY(), area.getWidth(), area.getHeight());
    }
    s_COMPOSITE_SHADER->disable();
}

}  // namespace

SkinSettings::SkinSettings(const Skin *skin) {
    if(skin) {
        this->i_slider_gradient = skin->i_slider_gradient;
        this->i_hitcircle = skin->i_hitcircle;
        this->o_slider_track_overridden = skin->o_slider_track_overridden;
        this->c_slider_track_override = skin->c_slider_track_override;
        this->c_slider_border = skin->c_slider_border;
    }
}

// invalidate config uniforms (convar callbacks)
void onUniformConfigChanged() { s_uniformCache.needsConfigUpdate = true; }

Mesh generateMesh(vec2 screenRect, Mc::span<const vec2> points, f32 hitcircleDiameter, bool skipOOBPoints) {
    load_shaders();

    Mesh mesh{.vao{g->createVertexArrayObject(DrawPrimitive::TRIANGLES, DrawUsageType::STATIC,
                                              /*keepInSystemMemory=*/false)},
              .radius = hitcircleDiameter / 2.0f};
    VertexArrayObject *vao = mesh.vao.get();

    // every point's disc, the skipped OOB ones too: the slab of the point after one still reaches back to it
    const f32 radius = hitcircleDiameter / 2.0f;
    mesh.bounds = {(std::numeric_limits<f32>::max)(), (std::numeric_limits<f32>::max)(),
                   std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest()};
    for(const vec2 point : points) {
        mesh.bounds = {Mc::min(mesh.bounds.x, point.x - radius), Mc::min(mesh.bounds.y, point.y - radius),
                       Mc::max(mesh.bounds.z, point.x + radius), Mc::max(mesh.bounds.w, point.y + radius)};
    }

    const vec4 bounds{
        -hitcircleDiameter - GameRules::OSU_COORD_WIDTH * 2,                // x = minX
        screenRect.x + hitcircleDiameter + GameRules::OSU_COORD_WIDTH * 2,  // y = maxX
        -hitcircleDiameter - GameRules::OSU_COORD_HEIGHT * 2,               // z = minY
        screenRect.y + hitcircleDiameter + GameRules::OSU_COORD_HEIGHT * 2  // w = maxY
    };
    const auto isOOB = [bounds](vec2 point) -> bool {
        // fuck oob sliders
        return point.x < bounds.x || point.x > bounds.y || point.y < bounds.z || point.y > bounds.w;
    };

    if(cv::slider_debug_draw_square_vao.getBool()) {  // debug
        const vec3 xOffset = vec3(hitcircleDiameter, 0, 0);
        const vec3 yOffset = vec3(0, hitcircleDiameter, 0);

        for(const auto &point : points) {
            if(skipOOBPoints && isOOB(point)) continue;

            const vec3 topLeft = vec3(point.x, point.y, 0) - xOffset / 2.0f - yOffset / 2.0f;
            const vec3 topRight = topLeft + xOffset;
            const vec3 bottomLeft = topLeft + yOffset;
            const vec3 bottomRight = bottomLeft + xOffset;

            vao->addVertices(std::array<vec3, 6>{topLeft,      //
                                                 bottomLeft,   //
                                                 bottomRight,  //
                                                 topLeft,      //
                                                 bottomRight,  //
                                                 topRight});
            vao->addTexcoords(std::array<vec2, 6>{vec2{0, 0},  //
                                                  vec2{0, 1},  //
                                                  vec2{1, 1},  //
                                                  vec2{0, 0},  //
                                                  vec2{1, 1},  //
                                                  vec2{1, 0}});
        }
    } else {  // analytic distance-field body
        // render the body as an exact distance field instead of stamping a full cone disc at every curve point
        // (massive overdraw: neighboring radius-r discs sit only ~2.5 osu!px apart). each primitive's texcoord
        // carries (fragment - nearest curve feature)/r; the sliderField shader emits that feature's radial
        // gradient 1 - length(texcoord) and the MAX blend union resolves every covered pixel to the nearest
        // feature. geometry only has to COVER each feature; the rounding happens per-fragment, so
        // caps/joins/cusps are exact at any tessellation density.
        const f32 r = hitcircleDiameter / 2.0f;
        const uSz n = points.size();

        // primitives that abut without shared vertices leave 1px rasterization cracks (T-junctions), which the
        // max union shows as holes; so every slab/fan overlaps 1-2px into its neighbors. the union is
        // idempotent, so the overlap never widens the silhouette.
        const f32 seamMargin = Mc::min(2.0f / r, 0.5f);  // fan over-sweep, ~2px of rim arc in radians

        // duplicated consecutive points (bezier piece anchors) yield segments too short for a usable direction,
        // so every point takes its in/out direction from the nearest DISTINCT point instead ({0,0} if that side
        // has none). the duplicates must still emit their own equal-size blocks: one block per point keeps
        // drawn_blocks()'s percent -> block snapping in lockstep with the caller's percent -> curve-point
        // mapping (snake head position).
        std::vector<vec2> dirIn(n, vec2{0.0f, 0.0f});
        std::vector<vec2> dirOut(n, vec2{0.0f, 0.0f});
        if(n >= 2) {
            vec2 anchor = points[0];
            vec2 dir{0.0f, 0.0f};
            for(uSz i = 1; i < n; ++i) {
                const vec2 d = points[i] - anchor;
                if(const f32 l = vec::length(d); l > DIR_EPS) {
                    dir = d / l;
                    anchor = points[i];
                }
                dirIn[i] = dir;
            }
            anchor = points[n - 1];
            dir = vec2{0.0f, 0.0f};
            for(uSz i = n - 1; i-- > 0;) {
                const vec2 d = anchor - points[i];
                if(const f32 l = vec::length(d); l > DIR_EPS) {
                    dir = d / l;
                    anchor = points[i];
                }
                dirOut[i] = dir;
            }
        }

        // OOB points emit no blocks at all (see the loop below), so don't reserve for them either
        // TODO: is this double loop faster/worth it over just reserving the entire thing anyways/not reserving anything
        std::vector<u8> kept(n, 1);
        uSz keptPoints = n;
        if(skipOOBPoints) {
            for(uSz i = 0; i < n; ++i) kept[i] = !isOOB(points[i]);
            keptPoints = 0;
            for(const u8 k : kept) keptPoints += k;
        }

        // written through plain pointers, which is much faster than push_back here (even with strict aliasing)
        std::vector<vec3> meshVerts(VERTS_PER_SDF_BLOCK * keptPoints);
        std::vector<vec2> meshTCs(VERTS_PER_SDF_BLOCK * keptPoints);
        vec3 *vertsOut = meshVerts.data();
        vec2 *tcsOut = meshTCs.data();

        // the kept points in block order, which clip the blocks up to CLIP_WINDOW away (padded for reads past the ends)
        constexpr uSz CLIP_PAD = CLIP_WINDOW + Nearby::LANES;
        std::vector<f32> clipX(keptPoints + 2 * CLIP_PAD), clipY(keptPoints + 2 * CLIP_PAD);
        for(uSz i = 0, k = CLIP_PAD; i < n; ++i) {
            if(!kept[i]) continue;
            clipX[k] = points[i].x;
            clipY[k] = points[i].y;
            ++k;
        }
        Nearby others{};  // the ones that pass the current block's ClipTest

        // z: how much longer the offset gets unclipped, see the sliderField vertex shader
        const f32 invR = 1.0f / r;
        const auto emitVert = [&](vec2 feature, vec2 offset, f32 z) {
            const vec2 p = feature + offset;
            *vertsOut++ = vec3{p.x, p.y, z};
            *tcsOut++ = offset * invR;
        };

        // segment slab a->b: a rectangle across it, as wide as its line can be the nearest feature
        const auto emitSlab = [&](vec2 a, vec2 b, vec2 dir) {
            const auto [reachL, reachR] = band_reach(others, b - a, dir, -1.0f, vec::length(b - a) + 1.0f, r);
            const vec2 sideL = vec2{-dir.y, dir.x} * reachL, sideR = vec2{dir.y, -dir.x} * reachR;
            const f32 growL = r / reachL - 1.0f, growR = r / reachR - 1.0f;
            a -= dir;  // ~1px lengthwise overlap into the neighboring slabs/caps (see seamMargin); the fans
            b += dir;  // still win the max union with the exact round corner, so nothing visibly squares off
            emitVert(a, sideL, growL);
            emitVert(a, sideR, growR);
            emitVert(b, sideR, growR);
            emitVert(b, sideL, growL);
        };
        // zero-area stand-in where a point has no incoming segment, keeping every block equally sized
        const auto emitFillerSlab = [&](vec2 p) {
            for(i32 k = 0; k < 4; ++k) emitVert(p, vec2{0.0f, 0.0f}, 0.0f);
        };

        // zero-area stand-in for a fan
        const auto emitFillerFan = [&](vec2 c) {
            for(i32 k = 0; k < SDF_FAN_SLICES + 2; ++k) emitVert(c, vec2{0.0f, 0.0f}, 0.0f);
        };
        // cap/join fan at c, cut to where c is the nearest feature
        const auto emitFan = [&](vec2 c, FanOutline fan) {
            // the corners of an uncut fan reach as far as they would unclipped
            std::array<f32, SDF_FAN_SLICES + 2> grow{};
            if(cut_fan(fan, others)) {
                assert(fan.count >= 3 && "the cuts keep the center and a corner on each side of the fan");

                std::array<f32, SDF_FAN_SLICES + 2> lengths{};
                for(uSz k = 1; k < fan.count; ++k) lengths[k] = vec::length(fan.corners[k]);
                // cosine of the angle the rim edge from corner k spans
                const auto spanCos = [&](uSz k) {
                    return vec::dot(fan.corners[k], fan.corners[k + 1]) / (lengths[k] * lengths[k + 1]);
                };
                // halve the widest rim edges until every slice has its triangle
                while(fan.count < fan.corners.size()) {
                    uSz widest = 1;
                    for(uSz k = 2; k + 1 < fan.count; ++k)
                        if(spanCos(k) < spanCos(widest)) widest = k;
                    for(uSz k = fan.count; k > widest + 1; --k) {
                        fan.corners[k] = fan.corners[k - 1];
                        lengths[k] = lengths[k - 1];
                    }
                    fan.corners[widest + 1] = (fan.corners[widest] + fan.corners[widest + 2]) * 0.5f;
                    lengths[widest + 1] = vec::length(fan.corners[widest + 1]);
                    ++fan.count;
                }

                // unclipped, every triangle has to reach r across its whole span
                std::array<f32, SDF_FAN_SLICES + 2> unclipped{};
                for(uSz k = 1; k <= SDF_FAN_SLICES; ++k) {
                    const f32 length = r / std::sqrt(Mc::max((1.0f + spanCos(k)) * 0.5f, 1e-6f));
                    unclipped[k] = Mc::max(unclipped[k], length);
                    unclipped[k + 1] = Mc::max(unclipped[k + 1], length);
                }
                for(uSz k = 1; k < grow.size(); ++k)
                    grow[k] = lengths[k] > 0.0f ? unclipped[k] / lengths[k] - 1.0f : 0.0f;
            }
            emitVert(c, vec2{0.0f, 0.0f}, 0.0f);
            for(uSz k = 1; k <= SDF_FAN_SLICES + 1; ++k) emitVert(c, fan.corners[k], grow[k]);
        };

        // one block per kept input point: the slab of the segment arriving at the point + the fan rounding it
        for(uSz i = 0, block = 0; i < n; ++i) {
            // dropping a far-offscreen block desyncs the percent -> block snapping from the caller's snake
            // mapping, but only on broken/aspire maps, where baking + transforming millions of offscreen blocks
            // every frame is the greater evil (the OOB bounds are generous enough that a cut end can never reach
            // the viewport)
            if(!kept[i]) continue;

            const vec2 seg = i >= 1 ? points[i] - points[i - 1] : vec2{0.0f, 0.0f};
            const f32 segLen = vec::length(seg);
            ClipTest test{};
            if(segLen > DIR_EPS) {
                test.dir = seg / segLen;
                test.halfLength = segLen * 0.5f;
                test.slabEnd = test.halfLength + 1.0f;
                test.slabReach = 2.0f * r - CLIP_MARGIN;
            }

            // the fan sweeps halfSweep (+ seamMargin) to each side of midDir
            vec2 midDir{0.0f, 0.0f};
            f32 halfSweep = 0.0f;
            if(i == 0 || i == n - 1) {
                // cap: a half-disc facing away from the curve, or a full disc if the curve degenerates to a point
                const vec2 away = i == 0 ? -dirOut[i] : dirIn[i];
                midDir = away == vec2{0.0f, 0.0f} ? vec2{1.0f, 0.0f} : away;
                halfSweep = away == vec2{0.0f, 0.0f} ? PI_F : PI_F * 0.5f;
            } else if(dirIn[i] != vec2{0.0f, 0.0f} && dirOut[i] != vec2{0.0f, 0.0f}) {
                // join: round the outer corner (the slabs already cover the concave side), sweeping symmetrically
                // about the outer-wedge bisector dIn - dOut. unlike picking a side from the cross-product sign,
                // the bisector stays well-conditioned at reversals (retraced lines fold with cross == fp noise)
                // and only degenerates near-collinear, where either side works because the slabs overlap.
                const vec2 dIn = dirIn[i], dOut = dirOut[i];
                const f32 turn = std::acos(Mc::clamp(vec::dot(dIn, dOut), -1.0f, 1.0f));
                vec2 bisector = dIn - dOut;
                if(const f32 l = vec::length(bisector); l > 1e-3f)
                    bisector /= l;
                else
                    bisector = (dIn.x * dOut.y - dIn.y * dOut.x) > 0.0f ? vec2{dIn.y, -dIn.x} : vec2{-dIn.y, dIn.x};
                midDir = bisector;
                halfSweep = turn * 0.5f;
            }  // otherwise inside a duplicate run at the curve's start/end: the cap fan already rounds this spot
            FanOutline fan{.corners{}, .count = SDF_FAN_SLICES + 2};
            if(midDir != vec2{0.0f, 0.0f}) {
                // the rim corners a slice apart, from SDF_FAN_SLICES / 2 slices before midDir, circumscribing the arc
                const f32 slice = 2.0f * (halfSweep + seamMargin) / (f32)SDF_FAN_SLICES;
                const vec2 step{std::cos(slice), std::sin(slice)};
                const f32 radius = r / std::sqrt((1.0f + step.x) * 0.5f);
                vec2 rim = midDir;
                for(i32 k = 0; k < SDF_FAN_SLICES / 2; ++k)
                    rim = vec2{rim.x * step.x + rim.y * step.y, rim.y * step.x - rim.x * step.y};
                for(i32 k = 0; k <= SDF_FAN_SLICES; ++k) {
                    fan.corners[k + 1] = rim * radius;
                    rim = vec2{rim.x * step.x - rim.y * step.y, rim.y * step.x + rim.x * step.y};
                }
                // the sector the rim spans from its first corner, widened past the rounding of the corners
                const vec2 edge = fan.corners[1] / radius;
                const f32 cosEdge = vec::dot(edge, midDir), sinEdge = edge.x * midDir.y - edge.y * midDir.x;
                const f32 cosSpread = cosEdge * 0.9999995f - sinEdge * 0.001f;
                const f32 sinSpread = sinEdge * 0.9999995f + cosEdge * 0.001f;
                const f32 wide = radius * (1.0f + 1e-5f);
                const f32 near = 2.0f * Mc::max(wide - CLIP_MARGIN, 0.0f);
                test.mid = midDir;
                test.alongScale = 2.0f * wide * cosSpread;
                test.sideScale = 2.0f * wide * sinSpread - 2.0f * CLIP_MARGIN;
                test.inSpread = sinSpread > 0.0f ? cosSpread * std::abs(cosSpread) : -2.0f;
                test.nearReach = near * near;
            }

            // the window points that can clip the block, closest along the curve first
            const f32 *x = &clipX[CLIP_PAD + block], *y = &clipY[CLIP_PAD + block];
            const u64 behind = mark_clippers<-1>(test, x, y, Mc::min((uSz)CLIP_WINDOW, block), points[i]);
            const u64 ahead =
                mark_clippers<1>(test, x, y, Mc::min((uSz)CLIP_WINDOW, keptPoints - 1 - block), points[i]);
            others.count = 0;
            if(behind | ahead) {
                uSz count = 0;
                // the point behind first at each distance, branchless as both sides pass at random in dense spots
                const auto add = [&](sSz k, u64 marked) {
                    others.x[count] = x[k] - points[i].x;
                    others.y[count] = y[k] - points[i].y;
                    count += marked & 1u;
                };
                for(u64 left = behind | ahead; left != 0; left &= left - 1) {
                    const auto d = (u32)std::countr_zero(left);
                    add(-(sSz)d - 1, behind >> d);
                    add((sSz)d + 1, ahead >> d);
                }
                for(uSz t = 0; t < Nearby::LANES; ++t) others.x[count + t] = others.y[count + t] = 0.0f;
                for(uSz j = 0; j < count + Nearby::LANES; ++j) {
                    const f32 q2 = others.x[j] * others.x[j] + others.y[j] * others.y[j];
                    // points within DIR_EPS are the same point to the fans, so they cut nothing
                    others.edge[j] = q2 > DIR_EPS * DIR_EPS ? q2 * 0.5f + CLIP_MARGIN * std::sqrt(q2)
                                                            : std::numeric_limits<f32>::infinity();
                }
                others.count = count;
            }
            ++block;

            if(segLen > DIR_EPS)
                emitSlab(points[i - 1], points[i], seg / segLen);
            else  // first point or a duplicate
                emitFillerSlab(points[i]);
            if(midDir != vec2{0.0f, 0.0f})
                emitFan(points[i], fan);
            else
                emitFillerFan(points[i]);
        }

        assert(vertsOut == meshVerts.data() + meshVerts.size() && "every block emits VERTS_PER_SDF_BLOCK verts");
        vao->setBlockIndices(SDF_BLOCK_INDICES, (u16)VERTS_PER_SDF_BLOCK);
        vao->setVertices(std::move(meshVerts));
        vao->setTexcoords(std::move(meshTCs));
    }

    if(vao->getNumVertices() > 0) {
        vao->loadAsync();
        vao->load();
    } else {
        debugLog("ERROR: Zero triangles!");
    }

    return mesh;
}

Batch::Batch(RenderTarget *rt) {
    assert(s_batch.rt == nullptr && "nested SliderRenderer::Batch");
    s_batch.rt = rt;
}

Batch::~Batch() {
    s_batch.rt = nullptr;
    s_batch.entries.clear();
    s_batch.points.clear();
    s_batch.residentBegin = s_batch.residentEnd = 0;
}

void Batch::add(u32 id, const Body &body) {
    assert(find_entry(id, 0, s_batch.entries.size()) == s_batch.entries.size() && "id added twice");
    if(!visible(body)) return;

    const bool debug = debug_drawn(body);
    McIRect area;
    if(!debug) {
        area = composite_area(body, s_batch.rt->getSize());
        if(area.getWidth() <= 0 || area.getHeight() <= 0) return;  // entirely off-screen
    }

    const Image *gradient = body.skinSettings.i_slider_gradient;
    Entry &entry = s_batch.entries.emplace_back(Entry{
        .id = id,
        .debug = debug,
        .body = body,
        .pointsAt = s_batch.points.size(),
        .numPoints = body.points.size(),
        .numAlwaysPoints = body.alwaysPoints.size(),
        .area = area,
        .gradient = cv::slider_use_gradient_image.getBool() && gradient && gradient->isReady() ? gradient : nullptr});
    entry.body.points = {};
    entry.body.alwaysPoints = {};
    s_batch.points.insert(s_batch.points.end(), body.points.begin(), body.points.end());
    s_batch.points.insert(s_batch.points.end(), body.alwaysPoints.begin(), body.alwaysPoints.end());
}

void Batch::draw(u32 id) {
    // drawn in the order they were added, the body is resident or the first one pending
    uSz i = find_entry(id, s_batch.residentBegin, s_batch.entries.size());
    if(i == s_batch.entries.size()) {
        i = find_entry(id, 0, s_batch.residentBegin);
        if(i == s_batch.residentBegin) return;
    }

    const Entry &entry = s_batch.entries[i];
    if(entry.debug) {
        draw_debug(body_of(entry));
        return;
    }
    // its field renders now, with the ones added after it
    if(i < s_batch.residentBegin || i >= s_batch.residentEnd) render_fields(i);
    composite(entry);
}

}  // namespace SliderRenderer
