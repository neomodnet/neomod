#pragma once
// Copyright (c) 2020, PG & 2026, WH, All rights reserved.
#include "types.h"
#include "Vectors.h"
#include "GameRules.h"
#include "Algorithms.h"

#include <concepts>
#include <type_traits>

namespace neomod::Primitives {

// what stacking reads from an object
template <typename T>
concept HitObjectContainer = requires(const T &object, i32 time) {
    { object.isCircle() } -> std::same_as<bool>;
    { object.isSlider() } -> std::same_as<bool>;
    { object.isSpinner() } -> std::same_as<bool>;
    { object.getClickTime() } -> std::same_as<i32>;
    { object.getEndTime() } -> std::same_as<i32>;
    { object.getDuration() } -> std::same_as<i32>;
    { object.getOriginalRawPosAt(time) } -> std::same_as<vec2>;
    { object.getStack() } -> std::same_as<i32>;
};

// a callable giving the object at an index: a reference to it, or a view of it by value
template <typename G>
concept ObjectGetter =
    std::invocable<const G &, uSz> && HitObjectContainer<std::remove_cvref_t<std::invoke_result_t<const G &, uSz>>>;

// a callable setting the stack of the object at an index
template <typename S>
concept StackSetter = std::invocable<const S &, uSz, i32>;

// osu!'s stacking of objects sorted by time whose stacks are all 0 (maps before v6 stack the old way)
template <ObjectGetter G, StackSetter S>
void calculateStacks(const G &getObj, const S &setStack, uSz numObjects, float AR, int beatmapVersion,
                     float stackLeniency) {
    constexpr float STACK_LENIENCE = 3.f;
    const float approachTime = GameRules::getApproachTimeForStacking(AR);

    if(beatmapVersion > 5) {
        // peppy's algorithm
        // https://gist.github.com/peppy/1167470

        for(sSz i = static_cast<sSz>(numObjects) - 1; i >= 0; i--) {
            const auto &object = getObj(i);
            if(object.getStack() != 0 || object.isSpinner()) continue;

            const bool isHitCircle = object.isCircle();
            const bool isSlider = object.isSlider();

            sSz n = i;
            // the one earlier objects stack onto, moving back as they do
            sSz top = i;

            if(isHitCircle) {
                while(--n >= 0) {
                    const auto &objectI = getObj(top);
                    const auto &objectN = getObj(n);

                    if(objectN.isSpinner()) continue;

                    if((f32)objectI.getClickTime() - (approachTime * stackLeniency) > (f32)(objectN.getEndTime()))
                        break;

                    vec2 objectNEndPosition = objectN.getOriginalRawPosAt(objectN.getEndTime());
                    if(objectN.getDuration() != 0 &&
                       vec::length(objectNEndPosition - objectI.getOriginalRawPosAt(objectI.getClickTime())) <
                           STACK_LENIENCE) {
                        int offset = objectI.getStack() - objectN.getStack() + 1;
                        for(sSz j = n + 1; j <= i; j++) {
                            const auto &objectJ = getObj(j);
                            if(vec::length((objectNEndPosition - objectJ.getOriginalRawPosAt(objectJ.getClickTime()))) <
                               STACK_LENIENCE)
                                setStack(j, objectJ.getStack() - offset);
                        }

                        break;
                    }

                    if(vec::length((objectN.getOriginalRawPosAt(objectN.getClickTime()) -
                                    objectI.getOriginalRawPosAt(objectI.getClickTime()))) < STACK_LENIENCE) {
                        setStack(n, objectI.getStack() + 1);
                        top = n;
                    }
                }
            } else if(isSlider) {
                while(--n >= 0) {
                    const auto &objectI = getObj(top);
                    const auto &objectN = getObj(n);

                    if(objectN.isSpinner()) continue;

                    if((f32)objectI.getClickTime() - (approachTime * stackLeniency) > (f32)objectN.getClickTime())
                        break;

                    if(vec::length(((objectN.getDuration() != 0 ? objectN.getOriginalRawPosAt(objectN.getEndTime())
                                                                : objectN.getOriginalRawPosAt(objectN.getClickTime())) -
                                    objectI.getOriginalRawPosAt(objectI.getClickTime()))) < STACK_LENIENCE) {
                        setStack(n, objectI.getStack() + 1);
                        top = n;
                    }
                }
            }
        }
    } else  // getSelectedDifficulty()->version < 6
    {
        // old stacking algorithm for old beatmaps
        // https://github.com/ppy/osu/blob/master/osu.Game.Rulesets.Osu/Beatmaps/BeatmapProcessor.cs

        for(int i = 0; i < numObjects; i++) {
            const auto &currHitObject = getObj(i);

            const bool isSlider = currHitObject.isSlider();

            if(currHitObject.getStack() != 0 && !isSlider) continue;

            i32 startTime = currHitObject.getEndTime();
            int sliderStack = 0;

            for(int j = i + 1; j < numObjects; j++) {
                const auto &objectJ = getObj(j);

                if((f32)objectJ.getClickTime() - (approachTime * stackLeniency) > (f32)startTime) break;

                // "The start position of the hitobject, or the position at the end of the path if the hitobject is a
                // slider"
                const vec2 position2 = isSlider ? currHitObject.getOriginalRawPosAt(currHitObject.getEndTime())
                                                : currHitObject.getOriginalRawPosAt(currHitObject.getClickTime());

                if(vec::length((objectJ.getOriginalRawPosAt(objectJ.getClickTime()) -
                                currHitObject.getOriginalRawPosAt(currHitObject.getClickTime()))) < 3) {
                    setStack(i, currHitObject.getStack() + 1);
                    startTime = objectJ.getEndTime();
                } else if(vec::length((objectJ.getOriginalRawPosAt(objectJ.getClickTime()) - position2)) < 3) {
                    // "Case for sliders - bump notes down and right, rather than up and left."
                    sliderStack++;
                    setStack(j, objectJ.getStack() - sliderStack);
                    startTime = objectJ.getEndTime();
                }
            }
        }
    }

    return;
}

// objects (sorted by time) fall into runs that stack only among themselves: calculateStacks() over one run alone gives
// it the stacks it gets over all objects. returns where the run after the one at `start` starts: the first object that
// starts further after every earlier end in the run than objects stack across (numObjects if there's none). only the
// objects from `start` on are looked at
template <ObjectGetter G>
uSz nextStackingRun(const G &getObj, uSz numObjects, uSz start, float AR, float stackLeniency) {
    const float window = GameRules::getApproachTimeForStacking(AR) * stackLeniency;
    i32 latestEnd = getObj(start).getEndTime();
    for(uSz i = start + 1; i < numObjects; i++) {
        const auto &object = getObj(i);
        if((f32)object.getClickTime() - window > (f32)latestEnd) return i;
        latestEnd = Mc::max(latestEnd, object.getEndTime());
    }
    return numObjects;
}

}  // namespace neomod::Primitives
