// Copyright (c) 2020, PG & 2026, WH, All rights reserved.
#include "BeatmapPrimitives.h"
#include "BeatmapFile.h"

#include "ContainerRanges.h"
#include "GameRules.h"
#include "Parsing.h"
#include "SString.h"
#include "SliderCurves.h"
#include "Vectors.h"
#include "Algorithms.h"
#include "PortableMath.h"

#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <variant>

namespace neomod::Primitives {

const std::array<std::string_view, LoadError::ERRC_COUNT> LoadError::reasons{
    "no error",                               //
    "failed to load file metadata",           //
    "failed to load file",                    //
    "no timingpoints in file",                //
    "no objects in file",                     //
    "too many objects in file",               //
    "async load interrupted",                 //
    "tried to load metadata for beatmapset",  //
    "cannot load non-standard gamemode",      //
    "unknown beatmap version"};

std::string_view LoadError::error_string() const { return reasons[errc]; }

using namespace DatabaseBeatmapTypes;

namespace {

TIMINGPOINT toTimingPoint(const BeatmapFile::TimingPoint &tp) {
    return {.offset = tp.time,
            .msPerBeat = tp.beatLength,
            .sampleSet = tp.sampleSet,
            .sampleIndex = tp.sampleIndex,
            .volume = Mc::clamp(tp.volume, 0, 100),
            .uninherited = tp.uninherited,
            .kiai = (tp.effects & BeatmapFile::TimingPoint::EFFECT_KIAI) != 0,
            .meter = static_cast<u8>(Mc::clamp(tp.meter, 1, 0xff)),
            .omitFirstBarline = (tp.effects & BeatmapFile::TimingPoint::EFFECT_OMIT_FIRST_BARLINE) != 0};
}

// parse a sample set value with lenient handling, matching lazer behavior:
// values outside 0-3 default to Normal (1)
// see: https://github.com/ppy/osu/blob/56ef5eae1409622518fbc19872d5e3477abe90a2/osu.Game/Rulesets/Objects/Legacy/ConvertHitObjectParser.cs#L203
forceinline u8 sampleSetValue(i32 val) {
    return (val >= 0 && val <= 3) ? static_cast<u8>(val) : static_cast<u8>(SampleSetType::NORMAL);
}

// the hit sample's sets, volume, custom sample index and filename. a new filename joins sampleFiles; false if they
// are const and don't have it
template <typename Files>
bool applyHitSample(const BeatmapFile::HitSample &sample, HITSAMPLE_BITS &samples, Files &sampleFiles) {
    samples.normalSet = sampleSetValue(sample.normalSet);
    samples.additionSet = sampleSetValue(sample.additionSet);
    samples.volume = static_cast<u8>(Mc::clamp(sample.volume, 0, 100));  // for some reason this can be negative
    samples.index = static_cast<u16>(Mc::clamp(sample.index, 0, 0xffff));

    samples.filename = 0;
    if(sample.filename.empty()) return true;
    auto it = Mc::ranges::find(sampleFiles, sample.filename);
    if(it == sampleFiles.end()) {
        if constexpr(std::is_const_v<Files>) {
            return false;
        } else {
            if(sampleFiles.size() >= 0xffff) return true;
            it = sampleFiles.emplace(sampleFiles.end(), sample.filename);
        }
    }
    samples.filename = static_cast<u16>(it - sampleFiles.begin() + 1);
    return true;
}

bool sliderScoringTimeComparator(const SLIDER_SCORING_TIME &a, const SLIDER_SCORING_TIME &b) {
    if(a.time != b.time) return a.time < b.time;
    if(a.type != b.type) return static_cast<i32>(a.type) < static_cast<i32>(b.type);
    return false;  // equivalent
};

// a slider's duration, ticks and the times the star calc scores it at, from the map's timing points (there are some)
LoadError calculateSliderTimesClicksTicks(int beatmapVersion, SLIDER &s, const TimingPoints &timingpoints,
                                          float sliderMultiplier, float sliderTickRate, const Limits &limits) {
    LoadError r;

    struct SliderHelper {
        static float getSliderTickDistance(float sliderMultiplier, float sliderTickRate) {
            return ((100.0f * sliderMultiplier) / sliderTickRate);
        }

        static float getSliderTimeForSlider(const SLIDER &slider, const TIMING_INFO &timingInfo,
                                            float sliderMultiplier) {
            const float duration = timingInfo.beatLength * (slider.pixelLength / sliderMultiplier) / 100.0f;
            return (duration >= 1.0f && Mc::isfinite(duration) && !Mc::isnan(duration)) ? duration
                                                                                        : 1.0f;  // sanity check
        }

        static float getSliderVelocity(const TIMING_INFO &timingInfo, float sliderMultiplier, float sliderTickRate) {
            const float beatLength = timingInfo.beatLength;
            if(beatLength > 0.0f)
                return (getSliderTickDistance(sliderMultiplier, sliderTickRate) * sliderTickRate *
                        (1000.0f / beatLength));
            else
                return getSliderTickDistance(sliderMultiplier, sliderTickRate) * sliderTickRate;
        }

        static float getTimingPointMultiplierForSlider(const TIMING_INFO &timingInfo)  // needed for slider ticks
        {
            float beatLengthBase = timingInfo.beatLengthBase;
            if(beatLengthBase == 0.0f)  // sanity check
                beatLengthBase = 1.0f;

            return timingInfo.beatLength / beatLengthBase;
        }
    };

    // calculate duration
    const TIMING_INFO timingInfo = timingpoints.getTimingInfo(s.time);
    s.sliderTimeWithoutRepeats = SliderHelper::getSliderTimeForSlider(s, timingInfo, sliderMultiplier);
    s.sliderTime = s.sliderTimeWithoutRepeats * s.repeat;

    // calculate ticks
    int brk = 0;
    // don't generate ticks for NaN timingpoints and infinite values
    while(!brk++ && !timingInfo.isNaN && !Mc::isnan(s.pixelLength) && Mc::isfinite(s.pixelLength)) {
        const float minTickPixelDistanceFromEnd =
            0.01f * SliderHelper::getSliderVelocity(timingInfo, sliderMultiplier, sliderTickRate);
        const float tickPixelLength =
            (beatmapVersion < 8 ? SliderHelper::getSliderTickDistance(sliderMultiplier, sliderTickRate)
                                : SliderHelper::getSliderTickDistance(sliderMultiplier, sliderTickRate) /
                                      SliderHelper::getTimingPointMultiplierForSlider(timingInfo));

        if(Mc::isnan(tickPixelLength) || !Mc::isfinite(tickPixelLength)) break;

        const float tickDurationPercentOfSliderLength =
            tickPixelLength / (s.pixelLength == 0.0f ? 1.0f : s.pixelLength);
        const int max_ticks = limits.sliderMaxTicks;
        const int tickCount = Mc::min((int)Mc::ceil(s.pixelLength / tickPixelLength) - 1,
                                      max_ticks);  // NOTE: hard sanity limit number of ticks per slider

        if(tickCount > 0) {
            s.ticks.reserve(tickCount);
            const float tickTOffset = tickDurationPercentOfSliderLength;
            float pixelDistanceToEnd = s.pixelLength;
            float t = tickTOffset;
            for(int i = 0; i < tickCount; i++, t += tickTOffset) {
                // skip ticks which are too close to the end of the slider
                pixelDistanceToEnd -= tickPixelLength;
                if(pixelDistanceToEnd <= minTickPixelDistanceFromEnd) break;

                s.ticks.push_back(t);
            }
        }
    }

    // bail if too many predicted heuristic scoringTimes would run out of memory and crash
    if((size_t)Mc::abs(s.repeat) * s.ticks.size() > (size_t)limits.maxSliderScoringTimes) {
        r.errc = LoadError::TOOMANY_HITOBJECTS;
        return r;
    }

    // calculate s.scoringTimesForStarCalc, which should include every point in time where the cursor must be within
    // the followcircle radius and at least one key must be pressed: see
    // https://github.com/ppy/osu/blob/master/osu.Game.Rulesets.Osu/Difficulty/Preprocessing/OsuDifficultyHitObject.cs
    const i32 osuSliderEndInsideCheckOffset = limits.sliderEndInsideCheckOffset;

    // 1) "skip the head circle"
    s.scoringTimesForStarCalc.reserve((size_t)Mc::max(s.repeat - 1, 0) + (size_t)Mc::max(s.repeat, 0) * s.ticks.size() +
                                      1);

    // 2) add repeat times (either at slider begin or end)
    for(int i = 0; i < (s.repeat - 1); i++) {
        const f32 time = s.time + (s.sliderTimeWithoutRepeats * (i + 1));  // see Slider.cpp
        s.scoringTimesForStarCalc.push_back(SLIDER_SCORING_TIME{
            .time = time,
            .type = SLIDER_SCORING_TIME::TYPE::REPEAT,
        });
    }

    // 3) add tick times (somewhere within slider, repeated for every repeat)
    for(int i = 0; i < s.repeat; i++) {
        for(int t = 0; t < s.ticks.size(); t++) {
            const float tickPercentRelativeToRepeatFromStartAbs =
                (((i + 1) % 2) != 0 ? s.ticks[t] : 1.0f - s.ticks[t]);  // see Slider.cpp
            const f32 time = s.time + (s.sliderTimeWithoutRepeats * i) +
                             (tickPercentRelativeToRepeatFromStartAbs * s.sliderTimeWithoutRepeats);  // see Slider.cpp
            s.scoringTimesForStarCalc.push_back(SLIDER_SCORING_TIME{
                .time = time,
                .type = SLIDER_SCORING_TIME::TYPE::TICK,
            });
        }
    }

    // 4) add slider end (potentially before last tick for bullshit sliders, but sorting takes care of that)
    // see https://github.com/ppy/osu/pull/4193#issuecomment-460127543
    const f32 time =
        Mc::max(static_cast<f32>(s.time) + s.sliderTime / 2.0f,
                (static_cast<f32>(s.time) + s.sliderTime) - static_cast<f32>(osuSliderEndInsideCheckOffset));
    s.scoringTimesForStarCalc.push_back(SLIDER_SCORING_TIME{
        .time = time,
        .type = SLIDER_SCORING_TIME::TYPE::END,
    });

    // 5) sort scoringTimes from earliest to latest
    if(s.scoringTimesForStarCalc.size() > 1) {
        Mc::ranges::sort(s.scoringTimesForStarCalc, sliderScoringTimeComparator);
    }

    return r;
}

// the object an object line holds as read by the game, before the combos are counted (with the slider times when the
// map has timing points), handed to `add`; none for a line of no kind, and a limit can refuse it. a sample file it
// names joins the ones in c, and a const c gets no object for a file it doesn't have
template <typename Container, typename Add>
LoadError makeObject(const BeatmapFile::HitObject &ho, u32 line, Container &c, const Limits &limits, const Add &add) {
    using HO = BeatmapFile::HitObject;
    const float sliderSanityRange = limits.sliderCurveMaxLength;  // infinity sanity check, same as before
    const int sliderMaxRepeatRange =
        limits.sliderMaxRepeats;  // NOTE: osu! will refuse to play any beatmap which has sliders with more than
                                  // 9000 repeats, here we just clamp it instead

    // circles:
    // x,y,time,type,hitSounds,hitSamples
    // sliders:
    // x,y,time,type,hitSounds,sliderType|curveX:curveY|...,repeat,pixelLength,edgeHitsound,edgeSets,hitSamples
    // spinners:
    // x,y,time,type,hitSounds,endTime,hitSamples
    const bool newCombo = ho.type & HO::TYPE_NEW_COMBO;
    const u8 colorSkip = (ho.type >> HO::TYPE_COLOUR_SKIP_SHIFT) & 0b111;
    switch(ho.kind) {
        case HO::Kind::NONE:
            break;

        case HO::Kind::CIRCLE: {
            HITCIRCLE h{};
            h.x = (f32)(i32)ho.x;  // NOTE: lazer beatmaps do not truncate here
            h.y = (f32)(i32)ho.y;
            h.time = ho.time;
            h.newCombo = newCombo;
            h.colorSkip = colorSkip;
            // h.clicked = false; // unknown what this field was supposed to be for
            h.samples.hitSounds = (ho.hitSounds & HitSoundType::VALID_HITSOUNDS);
            if(!applyHitSample(ho.sample, h.samples, c.sampleFiles)) break;
            h.line = line;

            add(std::move(h));
            break;
        }

        case HO::Kind::SLIDER: {
            SLIDER slider{};
            slider.time = ho.time;
            slider.newCombo = newCombo;
            slider.colorSkip = colorSkip;
            slider.hoverSamples.hitSounds = (ho.hitSounds & HitSoundType::VALID_SLIDER_HITSOUNDS);

            slider.type = SLIDERCURVETYPE{ho.curveType};
            slider.points.reserve(ho.curvePoints.size() + 1);
            for(const vec2 &point : ho.curvePoints) {
                slider.points.emplace_back(Mc::clamp(point.x, -sliderSanityRange, sliderSanityRange),
                                           Mc::clamp(point.y, -sliderSanityRange, sliderSanityRange));
            }

            // special case: osu! logic for handling the hitobject point vs the controlpoints (since
            // sliders have both, and older beatmaps store the start point inside the control
            // points)
            vec2 xy = vec2(Mc::clamp(ho.x, -sliderSanityRange, sliderSanityRange),
                           Mc::clamp(ho.y, -sliderSanityRange, sliderSanityRange));
            if(slider.points.size() > 0) {
                if(slider.points[0] != xy) slider.points.insert(slider.points.begin(), xy);
            } else {
                slider.points.push_back(xy);
            }

            // partially allow bullshit sliders (add second point to make valid)
            // e.g. https://osu.ppy.sh/beatmapsets/791900#osu/1676490
            if(slider.points.size() == 1) slider.points.push_back(xy);

            // a slider takes only the sample sets from its hit sample: the custom sample index and the volume come from
            // the timing points, and it plays no sample file (as in osu!stable and lazer)
            slider.hoverSamples.normalSet = sampleSetValue(ho.sample.normalSet);
            slider.hoverSamples.additionSet = sampleSetValue(ho.sample.additionSet);

            // an edge the lists leave out plays the object hitsounds and sample sets (as osu!stable sliders without
            // edge fields do, and as read by lazer)
            HITSAMPLE_BITS objectEdge = slider.hoverSamples;
            objectEdge.hitSounds = (u8)(ho.hitSounds & HitSoundType::VALID_HITSOUNDS);
            slider.edgeSamples.reserve(Mc::max<uSz>(Mc::max(ho.edgeSounds.size(), ho.edgeSets.size()), 2));
            for(uSz i = 0; i < Mc::max(ho.edgeSounds.size(), ho.edgeSets.size()); i++) {
                HITSAMPLE_BITS samples = objectEdge;
                if(i < ho.edgeSounds.size()) samples.hitSounds = ho.edgeSounds[i] & HitSoundType::VALID_HITSOUNDS;
                if(i < ho.edgeSets.size()) {
                    samples.normalSet = sampleSetValue(ho.edgeSets[i].normalSet);
                    samples.additionSet = sampleSetValue(ho.edgeSets[i].additionSet);
                }
                slider.edgeSamples.push_back(samples);
            }

            // No start sample specified, use the object samples
            if(slider.edgeSamples.empty()) slider.edgeSamples.push_back(objectEdge);

            // No end sample specified, use the same as start
            if(slider.edgeSamples.size() == 1) slider.edgeSamples.push_back(slider.edgeSamples.front());

            const auto pixelLength = static_cast<f32>(ho.length);
            slider.x = (f32)(i32)ho.x;  // NOTE: lazer beatmaps do not truncate here
            slider.y = (f32)(i32)ho.y;
            slider.repeat = Mc::clamp(ho.slides, 0, sliderMaxRepeatRange);
            slider.pixelLength =
                Mc::isnan(pixelLength) ? 0.f : Mc::clamp(pixelLength, -sliderSanityRange, sliderSanityRange);
            if(slider.pixelLength == 0.f) {
                // without a length: as long as its curve
                slider.pixelLength =
                    Mc::min(SliderCurve{slider.type, slider.points, 0.f}.getPixelLength(), sliderSanityRange);
            }
            slider.line = line;
            // only by timing points: whatever needs slider times checks the map has some
            if(!c.timingpoints.empty()) {
                if(const LoadError error = calculateSliderTimesClicksTicks(
                       c.version, slider, c.timingpoints, c.sliderMultiplier, c.sliderTickRate, limits)) {
                    return error;
                }
            }
            add(std::move(slider));
            break;
        }

        case HO::Kind::SPINNER: {
            // always at the playfield center, whatever position the file has (like osu!stable and lazer)
            SPINNER s{.x = GameRules::OSU_COORD_WIDTH / 2.f,
                      .y = GameRules::OSU_COORD_HEIGHT / 2.f,
                      .time = ho.time,
                      .endTime = ho.endTime,
                      .samples = {},
                      .newCombo = newCombo,
                      .colorSkip = colorSkip,
                      .isEndOfCombo = false,
                      .line = line};
            s.samples.hitSounds = (u8)(ho.hitSounds & HitSoundType::VALID_HITSOUNDS);
            if(!applyHitSample(ho.sample, s.samples, c.sampleFiles)) break;

            add(std::move(s));
            break;
        }
    }
    return {};
}

}  // namespace

TimingPoints::TimingPoints(std::vector<TIMINGPOINT> points) : entries(points.size()) {
    Mc::ranges::stable_sort(points, {}, [](const TIMINGPOINT &p) { return timingOrder(p.offset, p.uninherited); });

    u32 lastUninherited = 0;
    u32 lastInherited = 0;
    for(u32 i = 0; i < points.size(); i++) {
        (points[i].uninherited ? lastUninherited : lastInherited) = i;
        this->entries[i] = {.point = points[i], .lastUninherited = lastUninherited, .lastInherited = lastInherited};
    }
}

TIMING_INFO TimingPoints::getTimingInfo(i32 positionMS) const {
    if(this->entries.empty()) {
        return {.offset = 0,
                .beatLengthBase = 1,
                .beatLength = 1,
                .sampleSet = 0,
                .sampleIndex = 0,
                .volume = 100,
                .isNaN = false};
    }

    // peppy's algorithm (correctly handles aspire & NaNs): the last point at or before the time gives the samples,
    // the last uninherited one the beat length, and the last inherited one a multiplier if it comes after that
    const uSz audioPoint = this->entryAt(positionMS);
    const uSz point = this->entries[audioPoint].lastUninherited;
    const uSz samplePoint = this->entries[audioPoint].lastInherited;

    const TIMINGPOINT &timing = this->entries[point].point;
    const TIMINGPOINT &sample = this->entries[samplePoint].point;
    const TIMINGPOINT &audio = this->entries[audioPoint].point;

    const f32 mult = (samplePoint > point && sample.msPerBeat < 0)
                         ? Mc::clamp<f32>((f32)-sample.msPerBeat, 10.0f, 1000.0f) / 100.0f
                         : 1.f;

    TIMING_INFO ti;
    ti.beatLengthBase = (f32)timing.msPerBeat;
    ti.offset = (i32)timing.offset;
    ti.isNaN = Mc::isnan(sample.msPerBeat) || Mc::isnan(timing.msPerBeat);
    ti.beatLength = ti.beatLengthBase * mult;
    ti.volume = audio.volume;
    ti.sampleSet = audio.sampleSet;
    ti.sampleIndex = audio.sampleIndex;
    return ti;
}

f64 TimingPoints::getBeat(i32 positionMS) const {
    if(this->entries.empty()) return 0.0;
    const TIMINGPOINT &timing = this->getUninherited(positionMS);
    if(!(timing.msPerBeat > 0.0)) return 0.0;  // (NaN too)
    return (positionMS - timing.offset) / timing.msPerBeat;
}

f64 TimingPoints::getBeatLengthMultiplier(i32 positionMS) const {
    if(this->entries.empty()) return 1.0;
    // the multiplier in getTimingInfo()
    const Entry &at = this->entries[this->entryAt(positionMS)];
    const DBType::TIMINGPOINT &sample = this->entries[at.lastInherited].point;
    return at.lastInherited > at.lastUninherited && sample.msPerBeat < 0
               ? Mc::clamp(-sample.msPerBeat, 10.0, 1000.0) / 100.0
               : 1.0;
}

uSz TimingPoints::entryAt(i32 positionMS) const {
    const Entry *const first = this->entries.data();
    const Entry *const after = Mc::upper_bound(first, first + this->entries.size(), positionMS,
                                               [](i32 time, const Entry &e) { return time < e.point.offset; });
    return after == first ? 0 : (after - first) - 1;
}

std::optional<Object> readObject(std::string_view line, u32 number, const PRIMITIVE_CONTAINER &c,
                                 const Limits &limits) {
    BeatmapFile::HitObject record;
    if(!BeatmapFile::parse(line, record)) return std::nullopt;
    std::optional<Object> object;
    if(makeObject(record, number, c, limits, [&](auto &&read) { object = std::forward<decltype(read)>(read); })) {
        return std::nullopt;
    }
    return object;
}

TimingPoints readTimingPoints(const BeatmapFile &file) {
    std::vector<TIMINGPOINT> timingpoints;
    uSz lines = 0;
    for(const auto &section : file.getSections()) {
        if(section.readAs == BeatmapFile::SectionKind::TIMING_POINTS) lines += section.lines;
    }
    timingpoints.reserve(lines);
    BeatmapFile::TimingPoint timingPoint;
    for(const auto line : file.getEntries(BeatmapFile::SectionKind::TIMING_POINTS)) {
        // a time that isn't a number or doesn't fit in 32 bits drops the point, as in osu!lazer
        if(BeatmapFile::parse(line.text, timingPoint) && Mc::abs(timingPoint.time) <= std::numeric_limits<i32>::max()) {
            timingpoints.push_back(toTimingPoint(timingPoint));
        }
    }
    return TimingPoints{std::move(timingpoints)};
}

namespace {
// the loader counts its objects once, so they need no report
template <bool report>
void countCombos(PRIMITIVE_CONTAINER &c, std::vector<uSz> *recounted) {
    int hitobjectsWithoutSpinnerCounter = 0;
    int colorCounter = 1;
    int colorOffset = 0;
    int comboNumber = 1;
    auto nextBreak = c.breaks.cbegin();
    bool forceNewCombo = false;
    bool *previousEndsCombo = nullptr;
    // an object combo is whole once the next object says whether it ends it: then it's known whether it came out
    // otherwise than it was
    uSz index = 0;
    bool previousWasEnd = false;
    bool previousRecounted = false;
    const auto settlePrevious = [&] {
        if constexpr(report) {
            if(previousEndsCombo && (previousRecounted || *previousEndsCombo != previousWasEnd)) {
                recounted->push_back(index - 1);
            }
        }
    };
    const auto number = [&]<typename T>(T &o) {
        constexpr bool isSpinner = std::is_same_v<T, SPINNER>;
        if(!isSpinner) hitobjectsWithoutSpinnerCounter++;
        for(; nextBreak != c.breaks.cend() && nextBreak->endTime < o.time; ++nextBreak) forceNewCombo = true;

        // a combo ends before any object that starts one, a spinner too (as in osu!stable, where spinners in a v8 file
        // always do)
        if(previousEndsCombo && (o.newCombo || forceNewCombo || (isSpinner && c.version <= 8))) {
            *previousEndsCombo = true;
        }
        settlePrevious();
        if constexpr(report) previousWasEnd = o.isEndOfCombo;
        // until the next object says otherwise
        o.isEndOfCombo = false;

        // the first object after spinners or a break starts a new combo whether its line has one or not (as in
        // osu!stable and lazer)
        if(o.newCombo || (forceNewCombo && !isSpinner)) {
            comboNumber = 1;

            // special case 1: if the current object is a spinner, then the raw color counter is not
            // increased (but the offset still is!)
            // special case 2: the first (non-spinner) hitobject in a beatmap is always a new combo,
            // therefore the raw color counter is not increased for it (but the offset still is!)
            if(!isSpinner && hitobjectsWithoutSpinnerCounter > 1) colorCounter++;

            // special case 3: "Bits 4-6 (16, 32, 64) form a 3-bit number (0-7) that chooses how many combo colours to
            // skip." (only a new combo on the object itself skips any)
            if(o.newCombo) colorOffset += o.colorSkip;
        }
        forceNewCombo = isSpinner;

        if constexpr(report) previousRecounted = false;
        if constexpr(!isSpinner) {
            if constexpr(report) {
                previousRecounted =
                    o.number != comboNumber || o.colorCounter != colorCounter || o.colorOffset != colorOffset;
            }
            o.number = comboNumber++;
            o.colorCounter = colorCounter;
            o.colorOffset = colorOffset;
        }
        previousEndsCombo = &o.isEndOfCombo;
        if constexpr(report) index++;
    };
    // not through std::visit, which libc++ dispatches through a function table: slower here
    for(auto &object : c.objects) {
        if(auto *h = std::get_if<HITCIRCLE>(&object)) {
            number(*h);
        } else if(auto *slider = std::get_if<SLIDER>(&object)) {
            number(*slider);
        } else {
            number(std::get<SPINNER>(object));
        }
    }
    if(previousEndsCombo) *previousEndsCombo = true;
    settlePrevious();
}
}  // namespace

void countCombos(PRIMITIVE_CONTAINER &c, std::vector<uSz> *recounted) {
    if(recounted) {
        countCombos<true>(c, recounted);
    } else {
        countCombos<false>(c, nullptr);
    }
}

PRIMITIVE_CONTAINER loadPrimitiveObjectsFromData(Mc::span<const u8> fileBuffer, const Limits &limits,
                                                 const Sync::stop_token &dead) {
    using Kind = BeatmapFile::SectionKind;
    using HO = BeatmapFile::HitObject;

    PRIMITIVE_CONTAINER c{};

    if(dead.stop_requested()) {
        c.error.errc = LoadError::LOAD_INTERRUPTED;
        return c;
    }
    if(fileBuffer.empty()) {
        c.error.errc = LoadError::FILE_LOAD;
        return c;
    }

    const BeatmapFile file{fileBuffer};

    // (e.g. "osu file format v12")
    if(const auto version = file.getVersion()) c.version = *version;

    BeatmapFile::KeyValue kv;

    u8 gamemode{(u8)-1};  // ignore non-standard gamemodes for now
    for(const auto line : file.getEntries(Kind::GENERAL)) {
        if(!BeatmapFile::parse(line.text, kv)) continue;
        if(kv.key == "Mode") {
            if(gamemode == (u8)-1 && Parsing::parse(kv.value, &gamemode) && gamemode != 0) {
                c.error.errc = LoadError::NON_STD_GAMEMODE;
                return c;
            }
        } else if(kv.key == "SampleSet") {
            const std::string sampleSet = SString::to_lower(kv.value);
            if(sampleSet == "normal") {
                c.defaultSampleSet = SampleSetType::NORMAL;
            } else if(sampleSet == "soft") {
                c.defaultSampleSet = SampleSetType::SOFT;
            } else if(sampleSet == "drum") {
                c.defaultSampleSet = SampleSetType::DRUM;
            }
        } else if(kv.key == "StackLeniency") {
            Parsing::parse(kv.value, &c.stackLeniency);
        }
    }

    bool foundAR = false;
    for(const auto line : file.getEntries(Kind::DIFFICULTY)) {
        if(!BeatmapFile::parse(line.text, kv)) continue;
        if(kv.key == "CircleSize") {
            Parsing::parse(kv.value, &c.CS);
        } else if(kv.key == "ApproachRate") {
            foundAR |= Parsing::parse(kv.value, &c.AR);
        } else if(kv.key == "HPDrainRate") {
            Parsing::parse(kv.value, &c.HP);
        } else if(kv.key == "OverallDifficulty") {
            Parsing::parse(kv.value, &c.OD);
        } else if(kv.key == "SliderMultiplier") {
            Parsing::parse(kv.value, &c.sliderMultiplier);
        } else if(kv.key == "SliderTickRate") {
            Parsing::parse(kv.value, &c.sliderTickRate);
        }
    }

    BeatmapFile::Event event;
    for(const auto line : file.getEntries(Kind::EVENTS)) {
        if(BeatmapFile::parse(line.text, event) && event.kind == BeatmapFile::Event::Kind::BREAK) {
            c.breaks.push_back(BREAK{.startTime = event.start, .endTime = event.end});
            // also update total break duration as we go along here
            c.totalBreakDuration += (u32)(event.end - event.start);
        }
    }
    // (as osu!stable keeps them)
    Mc::ranges::stable_sort(c.breaks, {}, &BREAK::startTime);

    std::array<std::optional<Color>, 8> tempColors;
    BeatmapFile::Colour colour;
    for(const auto line : file.getEntries(Kind::COLOURS)) {
        u8 comboNum;
        if(!BeatmapFile::parse(line.text, colour)) continue;
        if(Parsing::parse(colour.name, "Combo", &comboNum) && comboNum >= 1 &&
           comboNum <= 8) {  // bare minimum validation effort
            tempColors[comboNum - 1] = rgb(colour.r, colour.g, colour.b);
        } else if(colour.name == "SliderBorder") {
            c.sliderBorder = rgb(colour.r, colour.g, colour.b);
        } else if(colour.name == "SliderTrackOverride") {
            c.sliderTrackOverride = rgb(colour.r, colour.g, colour.b);
        }
    }

    // (before the objects, the sliders' times come from them)
    c.timingpoints = readTimingPoints(file);

    HO ho;
    // (an object per line at most, so the objects aren't moved while the vector grows)
    uSz lines = 0;
    for(const auto &section : file.getSections()) {
        if(section.readAs == Kind::HIT_OBJECTS) lines += section.lines;
    }
    c.objects.reserve(Mc::min<uSz>(lines, limits.maxHitObjects));
    bool inTimeOrder = true;
    i32 previousTime = std::numeric_limits<i32>::min();
    for(const auto line : file.getEntries(Kind::HIT_OBJECTS)) {
        if(dead.stop_requested()) {
            c.error.errc = LoadError::LOAD_INTERRUPTED;
            return c;
        }

        if(!BeatmapFile::parse(line.text, ho)) continue;
        inTimeOrder = inTimeOrder && ho.time >= previousTime;
        previousTime = ho.time;

        const LoadError error = makeObject(ho, line.number, c, limits, [&](auto &&object) {
            c.objects.emplace_back(std::forward<decltype(object)>(object));
        });
        if(error) {
            c.error = error;
            return c;
        }

        // bail if too many hitobjects would run out of memory and crash
        if(c.objects.size() > limits.maxHitObjects) {
            c.error.errc = LoadError::TOOMANY_HITOBJECTS;
            return c;
        }
    }

    // the objects as they come in time, which a file's lines don't have to follow (osu!stable and lazer sort them too;
    // equal times keep the order of their lines), and their combos in that order
    if(!inTimeOrder) {
        Mc::ranges::stable_sort(
            c.objects, {}, [](const auto &object) { return std::visit([](const auto &o) { return o.time; }, object); });
    }
    countCombos(c);

    // special case: old beatmaps have AR = OD, there is no ApproachRate stored
    if(!foundAR) c.AR = c.OD;

    for(const auto &tempCol : tempColors) {
        if(tempCol.has_value()) {
            c.combocolors.push_back(tempCol.value());
        }
    }

    return c;
}

}  // namespace neomod::Primitives
