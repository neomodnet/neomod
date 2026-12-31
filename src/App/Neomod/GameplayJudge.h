#pragma once
#include "noinclude.h"
#include "types.h"

#include "BeatmapPrimitives.h"
#include "Color.h"
#include "DatabaseBeatmapTypes.h"
#include "HitObjects.h"
#include "ReplayFile.h"
#include "Vectors.h"
#include "UniquePtr.h"
#include "Span.h"

#include <memory>
#include <vector>

class LiveScore;
class PlayfieldView;
class DatabaseBeatmap;
using BeatmapDifficulty = DatabaseBeatmap;
struct PlayedMap;
enum class LiveHitResult : uint8_t;
namespace Replay {
struct Mods;
}
namespace neomod {
namespace HitSoundUtils {
struct Set_Slider_Hit;
}
}  // namespace neomod

struct Click {
    u64 timestampNS;      // Timing::getTicksNS() when the event occurred
    vec2 cursorPos{0.f};  // osu!px
    i32 musicPosMS;
};

// judges a play from its input frames into a score
// BeatmapInterface steps this and listens to it for the sounds and effects
class GameplayJudge final {
    NOCOPY_NOMOVE(GameplayJudge)
   public:
    using DBBreak = neomod::DatabaseBeatmapTypes::BREAK;

    class Listener {
       public:
        Listener() = default;
        virtual ~Listener() = default;
        Listener(const Listener &) = default;
        Listener &operator=(const Listener &) = default;
        Listener(Listener &&) = default;
        Listener &operator=(Listener &&) = default;

        virtual void playHitSound(neomod::DatabaseBeatmapTypes::HITSAMPLE_BITS samples, vec2 rawPos, i32 delta,
                                  i32 timeMS);
        virtual void playSliderTickSound(neomod::DatabaseBeatmapTypes::HITSAMPLE_BITS samples, vec2 rawPos, i32 timeMS);
        virtual std::vector<neomod::HitSoundUtils::Set_Slider_Hit> updateSliderSlideSounds(
            bool sliding, neomod::DatabaseBeatmapTypes::HITSAMPLE_BITS samples, vec2 rawPos,
            const std::vector<neomod::HitSoundUtils::Set_Slider_Hit> &started);
        virtual void stopSliderSounds(const std::vector<neomod::HitSoundUtils::Set_Slider_Hit> &started);
        // ratio: of the spinning speed needed
        virtual void playSpinnerSpinSound(f32 ratio, neomod::DatabaseBeatmapTypes::HITSAMPLE_BITS samples);
        virtual void stopSpinnerSpinSound();
        virtual void playSpinnerBonusSound(neomod::DatabaseBeatmapTypes::HITSAMPLE_BITS samples);
        virtual void addTargetHit(f32 delta, f32 angle);  // target mod hits by distance and angle from the center

        // every judgement that wasn't overridden by Perfect/SuddenDeath
        // object: its index, -1 for some slider breaks
        // timed: whether delta is a hit error, which counts towards the unstable rate
        virtual void onHitResult(i32 object, LiveHitResult hit, i32 delta, bool timed);
        virtual void onComboBreak();  // called right before the combo is reset
        virtual void onExtraClick();  // a click that hit nothing and wasn't punished
        virtual void onHealthGain(f64 healthBefore);
        virtual bool onFail(bool byMods);  // byMods true when fail is caused by Perfect/SuddenDeath
    };

    GameplayJudge(DatabaseBeatmap *map, LiveScore &score, const PlayfieldView *view = nullptr,
                  Listener *listener = nullptr);
    ~GameplayJudge();

    // attempt to read the map and make its objects (fileData: the .osu file, if it shouldn't be read from disk)
    neomod::Primitives::LoadError load(std::shared_ptr<const std::vector<u8>> fileData = nullptr);
    void unload();

    // play from the start again, or seek to curPos with everything before it done (a slider or spinner going on at curPos
    // stays playable, unless leaveOutStarted: then what started by curPos is done, as for a play that starts there)
    void reset(i32 curPos = 0, bool leaveOutStarted = false);

    void step(const Replay::Frame &frame, f64 frameTimeSecs, u8 clickKeys);
    void simulate_to(i32 musicPos);
    std::vector<Replay::Frame> replay;

    // judges a whole replay into score, whose mods it's played with. a failed play goes on.
    // works on any thread, with a map and a (simulating) score that no other thread uses.
    static neomod::Primitives::LoadError judgeReplay(DatabaseBeatmap *map, std::vector<Replay::Frame> replay,
                                                     LiveScore &score,
                                                     std::shared_ptr<const std::vector<u8>> fileData = nullptr);

    void animate(f64 curPos);  // TODO: this shouldn't be in this class

    // updates all objects at curPos, even those outside of the PVS
    void updateAll(i32 curPos, f64 frameTimeSecs);

    // whether the last step judged something (or changed the judgement of future steps)
    [[nodiscard]] inline bool needsReplayFrame() const { return this->bNeedsReplayFrame; }
    void markReplayFrame() { this->bNeedsReplayFrame = true; }

    void fail(bool byMods = false);
    void markFailed() { this->bFailed = true; }
    void cancelFailing();
    [[nodiscard]] inline bool hasFailed() const { return this->bFailed; }
    [[nodiscard]] inline f64 getHealth() const { return this->fHealth; }
    void setHealth(f64 health) { this->fHealth = health; }
    bool bTempSeekNF{false};  // prevents health drain after seeking

    [[nodiscard]] inline const BeatmapDifficulty *getBeatmap() const { return this->beatmap; }
    [[nodiscard]] inline BeatmapDifficulty *getBeatmapMutable() const { return this->beatmap; }
    [[nodiscard]] inline const PlayedMap *getMapData() const { return this->mapData.get(); }

    [[nodiscard]] f32 getMapAR() const;
    [[nodiscard]] f32 getMapCS() const;
    [[nodiscard]] f32 getMapOD() const;
    [[nodiscard]] f32 getMapHP() const;
    [[nodiscard]] f32 getMapStackLeniency() const;
    [[nodiscard]] i32 getMapVersion() const;
    [[nodiscard]] const neomod::Primitives::TimingPoints &getMapTimingPoints() const;
    [[nodiscard]] inline const std::vector<Color> &getComboColors() const { return this->comboColors; }
    [[nodiscard]] inline u8 getDefaultSampleSet() const { return this->defaultSampleSet; }

    [[nodiscard]] const Replay::Mods &getMods() const;
    [[nodiscard]] inline LiveScore &getScore() const { return this->score; }

    // the current difficulty attributes as set by mods and time
    [[nodiscard]] f32 getRawAR() const;
    [[nodiscard]] f32 getAR() const;
    [[nodiscard]] f32 getCS() const;
    [[nodiscard]] f32 getHP() const;
    [[nodiscard]] f32 getRawOD() const;
    [[nodiscard]] f32 getOD() const;
    [[nodiscard]] f32 getApproachTime() const;
    [[nodiscard]] f32 getRawApproachTime() const;
    // the speed the song plays at now, timewarp included. the speed mod alone is getMods().speed
    [[nodiscard]] f32 getSpeedMultiplier() const;
    [[nodiscard]] f64 getHitWindow300() const;
    [[nodiscard]] f32 getRawHitWindow300() const;
    [[nodiscard]] f64 getHitWindow100() const;
    [[nodiscard]] f64 getHitWindow50() const;
    [[nodiscard]] f32 getApproachRateForSpeedMultiplier() const;
    [[nodiscard]] f32 getRawARForSpeedMultiplier() const;
    [[nodiscard]] f32 getConstantApproachRateForSpeedMultiplier() const;
    [[nodiscard]] f32 getOverallDifficultyForSpeedMultiplier() const;
    [[nodiscard]] f32 getRawODForSpeedMultiplier() const;
    [[nodiscard]] f32 getConstantOverallDifficultyForSpeedMultiplier() const;
    [[nodiscard]] u32 getScoreV1DifficultyMultiplier() const;
    [[nodiscard]] LiveHitResult getHitResult(i32 delta) const;

    [[nodiscard]] u32 getLength() const;
    [[nodiscard]] u32 getLengthPlayable() const;
    [[nodiscard]] u32 getBreakDurationTotal() const;
    [[nodiscard]] DBBreak getBreakForTimeRange(i32 startMS, i32 positionMS, i32 endMS) const;
    [[nodiscard]] inline const std::vector<DBBreak> &getBreaks() const { return this->breaks; }

    // Potentially Visible Set gate time size, for optimizing draw() and update() when iterating over all hitobjects
    [[nodiscard]] i32 getPVS() const;

    // the objects, in the order they are played, and their indices sorted by end time
    [[nodiscard]] inline const neomod::HitObjects &getHitObjects() const { return this->hitobjects; }
    [[nodiscard]] inline neomod::HitObjects &getHitObjects() { return this->hitobjects; }
    [[nodiscard]] Mc::span<const u32> getHitObjectsSortedByEndTime() const;

    [[nodiscard]] uSz getFirstLiveObject(f64 time) const;
    [[nodiscard]] uSz getFirstLiveObjectByEndTime(f64 time) const;
    [[nodiscard]] uSz getFirstFutureObjectByEndTime(f64 time) const;

    // the unfinished objects the last clicks could have been meant for (see cv::hiterrorbar_misaims)
    [[nodiscard]] Mc::span<const u32> getMisaimObjects() const;

    [[nodiscard]] inline i32 getCurMusicPos() const { return this->iCurMusicPos; }
    // the latest started object index, -1 if none started
    [[nodiscard]] inline i32 getCurrentHitObject() const { return this->currentHitObject; }
    [[nodiscard]] inline i32 getCurrentHitObjectIndex() const { return this->iCurrentHitObjectIndex; }
    [[nodiscard]] inline i32 getNextHitObjectTime() const { return this->iNextHitObjectTime; }
    [[nodiscard]] inline i32 getPreviousHitObjectTime() const { return this->iPreviousHitObjectTime; }
    [[nodiscard]] inline i32 getPreviousFollowPointObjectIndex() const { return this->iPreviousFollowPointObjectIndex; }
    [[nodiscard]] inline bool isInBreak() const { return this->bInBreak; }
    [[nodiscard]] bool isPassing() const;  // section pass/fail state for storyboards
    [[nodiscard]] inline bool isInSkippableSection() const { return this->bIsInSkippableSection; }
    [[nodiscard]] inline bool isSpinnerActive() const { return this->bIsSpinnerActive; }
    [[nodiscard]] inline int getNPS() const { return this->iNPS; }
    [[nodiscard]] inline int getND() const { return this->iND; }
    [[nodiscard]] inline int getNumCirclesFinished() const { return this->iCurrentNumCircles; }
    [[nodiscard]] inline int getNumSlidersFinished() const { return this->iCurrentNumSliders; }
    [[nodiscard]] inline int getNumSpinnersFinished() const { return this->iCurrentNumSpinners; }

    [[nodiscard]] vec2 getCursorPos() const;
    [[nodiscard]] inline vec2 getAutoCursorPos() const { return this->vAutoCursorPos; }
    // where autoplay has the cursor on object i at curPosMS
    [[nodiscard]] vec2 getAutoCursorPos(u32 i, i32 curPosMS) const;
    // whether a click at musicPos on cursorPos (osu!px) would hit object i
    [[nodiscard]] bool isClickable(u32 i, i32 musicPos, vec2 cursorPos) const;
    [[nodiscard]] inline u8 getKeys() const { return this->current_keys; }
    [[nodiscard]] bool isClickHeld() const;

    [[nodiscard]] vec2 osuCoords2Pixels(vec2 coords) const;
    [[nodiscard]] inline f32 getPlayfieldRotation() const { return this->fPlayfieldRotation; }

    // for the hitobjects to report what they judged
    LiveHitResult addHitResult(i32 object, LiveHitResult hit, i32 delta, bool isEndOfCombo = false,
                               bool ignoreOnHitErrorBar = false, bool hitErrorBarOnly = false, bool ignoreCombo = false,
                               bool ignoreScore = false, bool ignoreHealth = false);
    void addSliderBreak();

    // and what they play and show besides that (see Listener)
    void playHitSound(neomod::DatabaseBeatmapTypes::HITSAMPLE_BITS samples, vec2 rawPos, i32 delta, i32 timeMS = -1);
    void playSliderTickSound(neomod::DatabaseBeatmapTypes::HITSAMPLE_BITS samples, vec2 rawPos, i32 timeMS);
    std::vector<neomod::HitSoundUtils::Set_Slider_Hit> updateSliderSlideSounds(
        bool sliding, neomod::DatabaseBeatmapTypes::HITSAMPLE_BITS samples, vec2 rawPos,
        const std::vector<neomod::HitSoundUtils::Set_Slider_Hit> &started);
    void stopSliderSounds(const std::vector<neomod::HitSoundUtils::Set_Slider_Hit> &started);
    void playSpinnerSpinSound(f32 ratio, neomod::DatabaseBeatmapTypes::HITSAMPLE_BITS samples);
    void stopSpinnerSpinSound();
    void playSpinnerBonusSound(neomod::DatabaseBeatmapTypes::HITSAMPLE_BITS samples);
    void addTargetHit(f32 delta, f32 angle);

    // for judging and animating the objects without recalculating it for each one every frame
    [[nodiscard]] forceinline f32 getCachedApproachTimeForUpdate() const { return this->fCachedApproachTimeForUpdate; }

    void updateHitobjectMetrics();
    void calculateStacks();
    void computeDrainRate();

    f64 fHpMultiplierComboEnd = 1.0;
    f64 fHpMultiplierNormal = 1.0;
    i32 iMaxPossibleCombo = 0;
    u32 iScoreV2ComboPortionMaximum = 0;
    u32 nb_hitobjects = 0;
    f32 fHitcircleDiameter = 0.f;
    f32 fRawHitcircleDiameter = 0.f;
    f32 fSliderFollowCircleDiameter = 0.f;
    u8 lastPressedKey = 0;
    bool holding_slider = false;

   private:
    void update(f64 frameTimeSecs);

    // judging object i: at curPosMS after the step clicks (circles and sliders), and when notelock misses it
    void updateObject(u32 i, i32 curPosMS, f64 frameTimeSecs);
    void missObject(u32 i, i32 curPosMS);
    // done at curPosMS when it's before it (or going on), not when it's past
    void resetObject(u32 i, i32 curPosMS);
    void resetCommon(u32 i);

    // a judgement for object i with its look (see showHitResult()). Target judges by targetDelta instead of the time
    void addObjectHitResult(u32 i, LiveHitResult result, i32 delta, bool isEndOfCombo, vec2 posRaw,
                            f32 targetDelta = 0.0f, f32 targetAngle = 0.0f, bool ignoreOnHitErrorBar = false,
                            bool ignoreCombo = false, bool ignoreHealth = false,
                            bool addObjectDurationToSkinAnimationTimeStartOffset = true);
    // shows a hit result at posRaw without judging anything
    void showHitResult(u32 i, LiveHitResult result, i32 delta, vec2 posRaw,
                       bool addObjectDurationToSkinAnimationTimeStartOffset);
    // whether hits start animations on the drawn objects
    [[nodiscard]] bool animatesHits() const;

    void updateCircle(u32 i, i32 curPosMS);
    void clickCircle(u32 i);
    void missCircle(u32 i, i32 curPosMS);
    void hitCircle(u32 i, LiveHitResult result, i32 delta, f32 targetDelta = 0.0f, f32 targetAngle = 0.0f);
    void resetCircle(u32 i, i32 curPosMS);
    [[nodiscard]] bool isCircleClickable(u32 i, i32 music_pos, vec2 cursor_pos) const;

    void updateSlider(u32 i, i32 curPosMS);
    void clickSlider(u32 i);
    void missSlider(u32 i, i32 curPosMS);
    void hitSlider(u32 i, LiveHitResult result, i32 delta, bool isEndCircle, f32 targetDelta = 0.0f,
                   f32 targetAngle = 0.0f, bool isEndResultFromStrictTrackingMod = false);
    void hitSliderClick(u32 i, const neomod::SliderClick &click);  // a repeat or a tick
    void resetSlider(u32 i, i32 curPosMS);
    void addSliderHitAnim(u32 i, u8 typeFlags, f32 duration);
    // whatever changes the cursor position or the keys that count calls this
    void updateSliderTracking(u32 i);
    [[nodiscard]] bool isSliderHeld(u32 i) const;  // special logic to disallow hold tapping
    [[nodiscard]] bool isSliderClickable(u32 i, i32 music_pos, vec2 cursor_pos) const;

    void updateSpinner(u32 i, i32 curPosMS, f64 frameTimeSecs);
    void hitSpinner(u32 i);
    void rotateSpinner(u32 i, f32 rad, i32 curPosMS);
    void resetSpinner(u32 i, i32 curPosMS);
    [[nodiscard]] vec2 getSpinnerAutoCursorPos(u32 i, i32 curPosMS) const;
    void updateAutoCursorPos();
    void addHealth(f64 percent, bool isFromHitResult);
    void resetScore();

    BeatmapDifficulty *beatmap;
    LiveScore &score;
    const PlayfieldView *view;
    Listener *listener;
    Mc::unique_ptr<PlayedMap> mapData;
    std::vector<Color> comboColors;
    u8 defaultSampleSet{1};

    // input
    i32 iCurMusicPos = 0;
    u8 current_keys = 0;
    vec2 vCursorPos{0.f};
    std::vector<Click> clicks;
    i32 current_frame_idx = 0;  // in replay
    bool bNeedsReplayFrame = false;

    // health
    bool bFailed = false;
    f64 fHealth = 1.0;
    f64 fDrainRate = 0.0;

    // breaks and sections
    std::vector<DBBreak> breaks;
    bool bInBreak = false;
    bool bLastComboPerfect = true;
    bool bBreakPassed = true;
    // breaks long enough to count toward passing at the end
    i32 iNumLongBreaksPassed = 0;
    i32 iNumLongBreaks = 0;
    bool bIsInSkippableSection = false;
    bool bIsSpinnerActive = false;
    i32 currentHitObject = -1;
    i32 iNextHitObjectTime = 0;
    i32 iPreviousHitObjectTime = 0;
    i32 iPreviousFollowPointObjectIndex = 0;  // TODO: this shouldn't be in this class

    // hitobjects
    neomod::HitObjects hitobjects;
    std::vector<u32> hitobjectsSortedByEndTime;
    std::vector<u32> misaimObjects;

    // running totals over the objects, for finding the live ones without touching the others
    std::vector<i32> latestTimeBefore;           // [i]: the latest start or end among the first i objects
    std::vector<i32> latestTimeBeforeByEndTime;  // the same in end time order
    std::vector<i32> numCirclesBefore;           // [i]: among the first i objects
    std::vector<i32> numSlidersBefore;
    std::vector<i32> earliestStartFrom;  // [i]: the earliest combo start from the i-th object on, in end time order
    // how many objects in a row are finished from the first one, in both orders.
    // objects only become unfinished again through reset().
    uSz numFinishedFirst = 0;
    uSz numFinishedFirstByEndTime = 0;

    // statistics
    i32 iNPS = 0;
    i32 iND = 0;
    i32 iCurrentHitObjectIndex = 0;
    i32 iCurrentNumCircles = 0;
    i32 iCurrentNumSliders = 0;
    i32 iCurrentNumSpinners = 0;

    // playfield
    f32 fPlayfieldRotation = 0.f;  // wobble
    f32 fCachedApproachTimeForUpdate = 0.f;
    neomod::HitObjectDrawing::LookTiming lookTiming{};  // as of the last step, reset or animate()

    // auto
    vec2 vAutoCursorPos{0.f};
    int iAutoCursorDanceIndex = 0;
};
