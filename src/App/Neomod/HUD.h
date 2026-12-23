#pragma once
// Copyright (c) 2016, PG, All rights reserved.
#include "AnimationHandler.h"
#include "Graphics_fwd.h"
#include "UIScreen.h"
#include "StrainGraph.h"
#include "types.h"
#include "UniquePtr.h"

#include <array>
#include <cassert>
#include <limits>
#include <optional>
#include <string>
#include <vector>

class UIAvatar;
class ScoreboardSlot;
struct Skin;
class McFont;
class ConVar;
class Image;
class SkinImage;
class BeatmapInterface;
class Shader;
class VertexArrayObject;

class CBaseUIContainer;
namespace Replay {
enum KeyFlags : uint8_t;
}
using GameplayKeys = Replay::KeyFlags;

enum class WinCondition : uint8_t;

struct SCORE_ENTRY {
    std::string name{};
    i32 player_id = 0;

    f32 accuracy{0.f};
    f64 pp{0.f};
    u64 score{0};
    i32 currentCombo{0};
    i32 maxCombo{0};
    i32 misses{0};
    bool dead{false};
    bool highlight{false};
};

class HUD final : public UIScreen {
    NOCOPY_NOMOVE(HUD)
   public:
    HUD();
    ~HUD() override;

    void draw() override;
    void updateInput(CBaseUIEventCtx &c) override;
    void drawDummy();
    static void drawRuntimeInfo();

    void drawCursor(vec2 pos, f32 alphaMultiplier = 1.0f, bool secondTrail = false, bool updateAndDrawTrail = true);
    void drawCursorTrail(
        vec2 pos, f32 alphaMultiplier = 1.0f,
        bool secondTrail = false);  // NOTE: only use if drawCursor() with updateAndDrawTrail = false (FPoSu)
    void drawCursorRipples();
    // hardware cursor: the os draws the skin cursor image, so drawCursor() only draws the trail and ripples (and the
    // image where the os hides it).
    // enable = true turns it on (if the skin cursor image can be loaded), false goes back to the system cursor.
    // returns true if the hardware cursor is on. call it every update, it only rebuilds the cursor on changes.
    bool updateHardwareCursor(bool enable);
    void drawFps();
    // how much of the screen's bottom right corner drawFps() covers (none while it's off), with room for four-digit
    // rates: what a screen keeps its controls out of
    static vec2 getFpsCounterSize();
    void drawHitErrorBar(BeatmapInterface *pf);
    void drawPlayfieldBorder(vec2 playfieldCenter, vec2 playfieldSize, f32 hitcircleDiameter);
    void drawPlayfieldBorder(vec2 playfieldCenter, vec2 playfieldSize, f32 hitcircleDiameter, f32 borderSize);
    void drawLoadingSmall(std::string_view text);

    struct SkinDigitDrawOpts {  // NOLINT
        u64 number;
        f32 scale{1.f};
        bool combo;                             // true == skin combo digits, false == skin score digits
        u32 minDigits{0};                       // left pad with N zeroes
        AnchorPoint anchor{AnchorPoint::LEFT};  // horizontal alignment to the current origin (LEFT/CENTER/RIGHT)
        const Skin *skin{nullptr};              // NULL: the current one
    };
    static void drawNumberWithSkinDigits(const SkinDigitDrawOpts &opts);
    static void drawComboSimple(i32 combo, f32 scale = 1.0f);  // used by RankingScreen
    static void drawAccuracySimple(f32 accuracy, f32 scale = 1.0f);
    static void drawWarningArrow(vec2 pos, bool flipVertically, bool originLeft = true);

    [[nodiscard]] bool shouldDrawScoreboard() const;

    [[nodiscard]] inline WinCondition getScoringMetric() const { return this->scoring_metric; }
    void updateScoringMetric();

    // rebuilds the scoreboard for the current play
    void resetScoreboard();
    // refreshes the live scores and ranks, cheap enough for every score change
    void updateScoreboard(bool animate);

    void drawScorebarBg(f32 alpha, f32 breakAnim);

    void animateCombo();
    void addHitError(i32 delta, bool miss = false, bool misaim = false);
    void addTarget(f32 delta, f32 angle);
    void animateInputOverlay(GameplayKeys key_flag, bool down, std::optional<i32> musicPos = std::nullopt);

    void addCursorRipple(vec2 pos);
    void animateCursorExpand();
    void animateCursorShrink();
    void animateKiBulge();
    void animateKiExplode();

    void resetHitErrorBar();
    void resetInputOverlayTrail();

    McRect getSkipClickRect();

    void drawSkip();

    // ILLEGAL:
    [[nodiscard]] inline f32 getScoreBarBreakAnim() const { return this->fScoreBarBreakAnim; }

    static f32 getCursorScaleFactor();

   private:
    void drawScoreboard();

    // in rank order
    std::vector<Mc::unique_ptr<ScoreboardSlot>> slots;
    ScoreboardSlot *player_slot{nullptr};  // pointer to an entry inside "slots"
    // progress of the slots to their new rows (0 to 1), shared so that they stay evenly spaced
    AnimFloat slots_move;

    // for drawDummy
    std::vector<ScoreboardSlot> dummy_slots;

    WinCondition scoring_metric{};

    struct CursorTrailElement {
        vec2 pos{0.f};
        f32 time;
        f32 alpha;
        f32 scale;
    };

    // ring buffer
    struct CursorTrail {
       private:
        std::vector<CursorTrailElement> buffer;
        uSz head{0};  // index of oldest element
        uSz tail{0};  // index where next element will be written
        uSz count{0};

       public:
        CursorTrail();

        [[nodiscard]] uSz size() const { return count; }
        [[nodiscard]] bool empty() const { return count == 0; }
        [[nodiscard]] uSz capacity() const { return buffer.size(); }

        void push_back(const CursorTrailElement &elem) {
            if(!buffer.empty()) next() = elem;
        }
        void pop_front();
        CursorTrailElement &front() { return buffer[head]; }
        [[nodiscard]] const CursorTrailElement &front() const { return buffer[head]; }
        CursorTrailElement &back() { return buffer[(tail + buffer.size() - 1) % buffer.size()]; }
        [[nodiscard]] const CursorTrailElement &back() const {
            return buffer[(tail + buffer.size() - 1) % buffer.size()];
        }
        CursorTrailElement &next();
        // index 0 = oldest (front), index size()-1 = newest (back)
        CursorTrailElement &operator[](uSz i) { return buffer[(head + i) % buffer.size()]; }
        const CursorTrailElement &operator[](uSz i) const { return buffer[(head + i) % buffer.size()]; }

        void clear() { head = tail = count = 0; }
    };

    struct CursorRippleElement {
        vec2 pos{0.f};
        f32 time;
    };

    struct HITERROR {
        f32 time;
        i32 delta;
        bool miss;
        bool misaim;
    };

    struct TARGET {
        f32 time;
        f32 delta;
        f32 angle;
    };

    struct BREAK {
        f32 startPercent;
        f32 endPercent;
    };

    struct HUDStats {
        i32 misses, sliderbreaks;
        i32 retries;
        i32 maxPossibleCombo;
        f32 liveStars, totalStars;
        i32 bpm;

        f32 ar, cs, od, hp;
        i32 nps;
        i32 nd;
        i32 ur;
        f32 pp, ppfc;

        f32 hitWindow300;
        i32 hitdeltaMin, hitdeltaMax;
    };

    void onCursorTrailMaxChange();
    void addCursorTrailPosition(CursorTrail &trail, vec2 pos) const;
    void drawCursorTrailInt(Shader *trailShader, CursorTrail &trail, vec2 pos, f32 alphaMultiplier = 1.0f,
                            bool emptyTrailFrame = false);
    void drawCursorTrailRaw(f32 alpha, vec2 pos);
    void drawAccuracy(f32 accuracy);
    void drawCombo(i32 combo);
    static void drawScore(u64 score);
    void drawHPBar(double health, f32 alpha, f32 breakAnim);
    static void drawSection(const SkinImage &image, f32 alpha);
    static void drawWarningArrows();
    void drawHitErrorBar(f32 hitWindow300, f32 hitWindow100, f32 hitWindow50, f32 hitWindowMiss, i32 ur);
    void drawHitErrorBarInt(f32 hitWindow300, f32 hitWindow100, f32 hitWindow50, f32 hitWindowMiss);
    static void drawHitErrorBarInt2(vec2 center, i32 ur);
    void drawClock(f32 percent, bool waiting);
    static void drawStatistics(const HUDStats &stats);
    void drawTargetHeatmap(f32 hitcircleDiameter);
    void drawScrubbingTimeline(u32 beatmapTime, u32 beatmapLengthPlayable, u32 beatmapStartTimePlayable,
                               f32 beatmapPercentFinishedPlayable, const std::vector<BREAK> &breaks);
    void drawInputOverlay(i32 numK1, i32 numK2, i32 numM1, i32 numM2);
    void drawInputOverlayTrail(f32 xStart, f32 yStart, f32 oScale, f32 scale);
    void updateInputOverlayDemo();

    static bool shouldDrawRuntimeInfo();
    // the fps counter's distance from the screen's edges, and the room it leaves below itself for the runtime info
    struct FpsCounterMargins {
        i32 edge;
        i32 below;
    };
    static FpsCounterMargins getFpsCounterMargins();

    static f32 getCursorTrailScaleFactor();

    static f32 getScoreScale();

    static i32 gameplayKeyToInputOverlayIndex(GameplayKeys key);

    // shit code
    f32 fAccuracyXOffset{0.f};
    f32 fAccuracyYOffset{0.f};
    f32 fScoreHeight{0.f};

    AnimFloat fComboAnim1;
    AnimFloat fComboAnim2;

    // fps counter
    f32 fCurFps{60.f};
    f32 fCurFpsSmooth{60.f};
    f32 fFpsUpdate{0.f};

    // hit error bar
    std::vector<HITERROR> hiterrors;

    // scrubbing timeline
    class SeekArea;
    SeekArea *seekArea;
    StrainGraph strainGraph;
    f64 fLastCursorMoveTime{0.};
    vec2 lastCursorMovePos{};

    // inputoverlay / key overlay
    enum InputOverlayKey : u8 {
        IOKEY_K1,
        IOKEY_K2,
        IOKEY_M1,
        IOKEY_M2,
    };
    struct InputOverlayElement {
        AnimFloat scale{1.f};
        AnimFloat color{0.f};
    };
    std::array<InputOverlayElement, 4> inputOverlayKeys;

    // key overlay trail (times in music position ms, negative during lead-in)
    static constexpr i32 TRAIL_BLOCK_OPEN = std::numeric_limits<i32>::max();
    struct InputOverlayTrailBlock {
        i32 startTime;
        i32 endTime;  // TRAIL_BLOCK_OPEN while the key is still held
    };
    std::array<std::vector<InputOverlayTrailBlock>, 4> inputOverlayTrails;

    // looping fake keypresses for the options menu HUD preview (drawDummy), on an engine time clock
    struct InputOverlayDemo {
        f64 loopStart{0.0};
        f64 lastUpdate{0.0};
        uSz eventIdx{0};
        u8 keysHeld{0};
        std::array<i32, 4> counts{};
    };
    InputOverlayDemo inputOverlayDemo;

    // cursor & trail & ripples
    AnimFloat fCursorExpandAnim{1.f};
    bool bHardwareCursor{false};
    CursorTrail cursorTrail;
    CursorTrail cursorTrail2;
    Shader *cursorTrailShader;
    Mc::unique_ptr<VertexArrayObject> cursorTrailVAO;
    Mc::unique_ptr<VertexArrayObject> inputOverlayTrailVAO;
    std::vector<CursorRippleElement> cursorRipples;

    // target heatmap
    std::vector<TARGET> targets;

    // health
    double fHealth{1.0};
    AnimFloat fScoreBarBreakAnim;
    AnimFloat fKiScaleAnim{0.8f};
};
