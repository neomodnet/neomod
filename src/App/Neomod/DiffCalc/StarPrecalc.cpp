// Copyright (c) 2026, WH, All rights reserved.
#include "StarPrecalc.h"

#include "BeatmapPrimitives.h"
#include "ContainerRanges.h"
#include "DifficultyCalculator.h"
#include "ModFlags.h"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace neomod;

namespace StarPrecalc {

MOD_COMBO_INDEX mod_combo_index(ModFlags flags) {
    using namespace flags::operators;
    using enum ModFlags;

    // extract the 3 relevant bits into a key
    const u8 hr = flags::has<HardRock>(flags) << 0;
    const u8 hd = flags::has<Hidden>(flags) << 1;
    const u8 ez = flags::has<Easy>(flags) << 2;
    const u8 key = hr | hd | ez;

    static constexpr std::array LUT{0,      // 0: None
                                    1,      // 1: HR
                                    2,      // 2: HD
                                    4,      // 3: HR|HD
                                    3,      // 4: EZ
                                    0xFF,   // 5: EZ|HR (disallowed)
                                    5,      // 6: EZ|HD
                                    0xFF};  // 7: all (disallowed)

    return static_cast<MOD_COMBO_INDEX>(LUT[key]);
}

// never fail, return closest
uSz speed_index(f32 speed) {
    auto it = Mc::ranges::lower_bound(SPEEDS, speed);
    if(it == SPEEDS.begin()) return 0;
    if(it == SPEEDS.end()) return SPEEDS.size() - 1;

    auto prev = std::prev(it);
    return (speed - *prev <= *it - speed) ? std::distance(SPEEDS.begin(), prev) : std::distance(SPEEDS.begin(), it);
}

const char *dbgstr_idx(u8 idx) {
    static thread_local std::array<char, 16> buf{};
    static thread_local u8 last_idx{0xFF};

    if(last_idx == idx) {
        return buf.data();
    }

    last_idx = idx;

    if(idx >= NUM_PRECALC_RATINGS) {
        std::snprintf(buf.data(), buf.size(), "invalid");
        return buf.data();
    }

    std::snprintf(buf.data(), buf.size(), "%s@%sx", MOD_NAMES[idx % NUM_MOD_COMBOS], SPEED_NAMES[idx / NUM_MOD_COMBOS]);
    return buf.data();
}

Primitives::LoadError calculate(MapStars &out, Primitives::PRIMITIVE_CONTAINER &primitives, f32 base_ar, f32 base_cs,
                                f32 base_od, f32 base_hp, const Sync::stop_token &stoken) {
    using DiffCalc::DifficultyHitObject;

    // AR/CS/OD/HP variant: {multiplier for AR/OD/HP, multiplier for CS}
    // BASE=nomod, HR=1.4x (CS=1.3x), EZ=0.5x
    struct ArCsVariant {
        f32 ar_od_hp_mul;
        f32 cs_mul;
        // mod combo indices: [hidden=false, hidden=true]
        u8 combo_idx[2];
        bool hr;  // stacking offset direction
    };
    static constexpr std::array VARIANTS{
        ArCsVariant{1.0f, 1.0f, {0, 2}, false},  // BASE: None(0), HD(2)
        ArCsVariant{1.4f, 1.3f, {1, 4}, true},   // HR: HR(1), HD|HR(4)
        ArCsVariant{0.5f, 0.5f, {3, 5}, false},  // EZ: EZ(3), HD|EZ(5)
    };

    // build DifficultyHitObjects once at speed=1.0, every AR/CS variant restacks them.
    // object construction and stacking are speed-independent;
    // only the timing fields need rescaling per speed.
    auto diffres = DiffCalc::loadDifficultyHitObjects(primitives, Mc::clamp(base_ar, 0.f, 10.f),
                                                      Mc::clamp(base_cs, 0.f, 10.f), 1.0f, VARIANTS[0].hr, stoken);
    if(stoken.stop_requested()) return diffres.error;

    out.length_ms = diffres.diffobjects.empty()
                        ? 0
                        : (u32)(diffres.diffobjects.back().baseEndTime - diffres.diffobjects[0].baseTime);

    if(diffres.error.errc) return diffres.error;

    // save base slider timing (overwritten by speed rescaling below).
    // baseTime/baseEndTime are already preserved on DifficultyHitObject,
    // but spanDuration and scoringTimes have no base counterpart.
    std::vector<f32> base_span_durations;
    std::vector<f32> base_scoring_times;
    for(const auto &obj : diffres.diffobjects) {
        if(obj.type == DifficultyHitObject::TYPE::SLIDER) {
            base_span_durations.push_back(obj.spanDuration);
            for(const auto &st : obj.scoringTimes) {
                base_scoring_times.push_back(st.time);
            }
        }
    }

    // rescale timing fields from base values
    const auto rescale = [&](f64 inv_speed) {
        uSz si = 0, sti = 0;
        for(auto &obj : diffres.diffobjects) {
            obj.time = (i32)((f64)obj.baseTime * inv_speed);
            obj.endTime = (i32)((f64)obj.baseEndTime * inv_speed);
            if(obj.type == DifficultyHitObject::TYPE::SLIDER) {
                obj.spanDuration = (f32)((f64)base_span_durations[si] * inv_speed);
                for(auto &st : obj.scoringTimes) {
                    st.time = (f32)((f64)base_scoring_times[sti] * inv_speed);
                    sti++;
                }
                si++;
            }
        }
    };

    for(const auto &var : VARIANTS) {
        if(stoken.stop_requested()) return diffres.error;

        const f32 ar = Mc::clamp(base_ar * var.ar_od_hp_mul, 0.f, 10.f);
        const f32 cs = Mc::clamp(base_cs * var.cs_mul, 0.f, 10.f);
        const f32 od = Mc::clamp(base_od * var.ar_od_hp_mul, 0.f, 10.f);
        const f32 hp = Mc::clamp(base_hp * var.ar_od_hp_mul, 0.f, 10.f);

        if(&var != &VARIANTS[0]) {
            // stacking reads the unscaled times
            rescale(1.0);
            DiffCalc::restackDifficultyHitObjects(diffres, primitives, ar, cs, var.hr);
        }

        for(u8 speed_idx = 0; speed_idx < SPEEDS_NUM; speed_idx++) {
            if(stoken.stop_requested()) return diffres.error;
            const f32 speed = SPEEDS[speed_idx];
            rescale(1.0 / (f64)speed);

            // HD=0: full calculation, saving raw difficulty values
            const u8 flat_idx = speed_idx * NUM_MOD_COMBOS + var.combo_idx[0];

            DiffCalc::BeatmapDiffcalcData diffcalc_data{.sortedHitObjects = diffres.diffobjects,
                                                        .CS = cs,
                                                        .HP = hp,
                                                        .AR = ar,
                                                        .OD = od,
                                                        .fileCS = diffres.fileCS,
                                                        .fileHP = diffres.fileHP,
                                                        .fileOD = diffres.fileOD,
                                                        .hidden = false,
                                                        .relax = false,
                                                        .autopilot = false,
                                                        .touchDevice = false,
                                                        .speedMultiplier = speed,
                                                        .breakDuration = primitives.totalBreakDuration};

            DiffCalc::RawDifficultyValues raw_diff{};

            // NOTE: the speed component of diffres.strainState never matches here (the timing
            // fields were just rescaled above), so this always recomputes, as it must
            DiffCalc::StarCalcParams star_params{.outAttributes = nullptr,
                                                 .beatmapData = diffcalc_data,
                                                 .outAimStrains = nullptr,
                                                 .outSpeedStrains = nullptr,
                                                 .upToObjectIndex = -1,
                                                 .cancelCheck = stoken,
                                                 .outRawDifficulty = &raw_diff,
                                                 .strainState = &diffres.strainState};

            out.star_ratings[flat_idx] = static_cast<f32>(DiffCalc::calculateStarDiffForHitObjects(star_params));

            if(stoken.stop_requested()) return diffres.error;

            // HD=1: recompute star rating from cached raw difficulty values.
            // strains are identical (hidden only affects the final rating transform),
            // so we skip the whole preprocessing, strain calc, and calculate_difficulty.
            const u8 hd_flat_idx = speed_idx * NUM_MOD_COMBOS + var.combo_idx[1];
            diffcalc_data.hidden = true;
            out.star_ratings[hd_flat_idx] = static_cast<f32>(DiffCalc::recomputeStarRating(raw_diff, diffcalc_data));
        }
    }

    return diffres.error;
}

}  // namespace StarPrecalc
