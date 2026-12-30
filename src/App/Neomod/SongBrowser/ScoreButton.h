#pragma once
// Copyright (c) 2018, PG, All rights reserved.
#include "AnimationHandler.h"
#include "CBaseUIButton.h"
#include "UniquePtr.h"

#include <string>
#include <vector>

class DatabaseBeatmap;
using BeatmapDifficulty = DatabaseBeatmap;
using BeatmapSet = DatabaseBeatmap;

namespace Replay {
struct Mods;
}

enum class ScoreGrade : uint8_t;

struct FinishedScore;
class SkinImage;

class UIAvatar;
class UIContextMenu;

// what can be done with a score, shown in a menu that belongs to the screen the score is on.
// it acts on a copy of the score, so the button it was opened from can go away or show another score meanwhile
class ScoreContextMenu final {
    NOCOPY_NOMOVE(ScoreContextMenu)
   public:
    explicit ScoreContextMenu(UIContextMenu *menu);
    ~ScoreContextMenu();

    // at the mouse cursor
    void open(const FinishedScore &score);
    // also true while the screen shows something else in its menu
    [[nodiscard]] bool isMenuVisible() const;

   private:
    enum Action : int { VIEW_PROFILE, USE_MODS, WATCH_REPLAY, DELETE_SCORE, DELETE_SCORE_CONFIRMED };

    void onAction(std::string_view text, int id);
    void confirmDelete();
    void deleteScore();

    UIContextMenu *menu;
    Mc::unique_ptr<FinishedScore> score;
};

class ScoreButton final : public CBaseUIButton {
    NOCOPY_NOMOVE(ScoreButton)
   public:
    static std::string getModsStringForDisplay(const Replay::Mods &mods);
    static std::vector<std::string> getExtraModNamesForDisplay(const Replay::Mods &mods);
    static std::string getNotelockNameForDisplay(int notelockType);
    // whether song browser score buttons show pp instead of score (the sort order and the scores_*_pp convars decide)
    static bool showsPP();

    enum class STYLE : uint8_t { SONG_BROWSER, TOP_RANKS };
    ScoreButton(ScoreContextMenu *contextMenu, float xPos, float yPos, float xSize, float ySize,
                STYLE style = STYLE::SONG_BROWSER);
    ~ScoreButton() override;

    void draw() override;
    void tick() override;
    void updateInput(CBaseUIEventCtx &c) override;

    void highlight();
    void resetHighlight();

    void setScore(const FinishedScore &score, const DatabaseBeatmap *map, int index = 1, std::string titleString = {},
                  float weight = 1.0f);
    void setIndex(int index) { this->iScoreIndexNumber = index; }

    [[nodiscard]] inline const FinishedScore &getScore() const { return *this->storedScore; }
    [[nodiscard]] inline std::string_view getDateTime() const { return this->sScoreDateTime; }
    [[nodiscard]] inline int getIndex() const { return this->iScoreIndexNumber; }

    void onMouseUpInside(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override;
    void onMouseInside() override;
    void onMouseOutside() override;

    void onFocusStolen() override;

   protected:
    void onClicked(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override;

   private:
    static std::string recentScoreIconString;

    void updateElapsedTimeString();

    Mc::unique_ptr<UIAvatar> avatar{nullptr};
    ScoreContextMenu *contextMenu;

    // STYLE::SCORE_BROWSER
    // TODO: clean up this mess of confusing variable/names
    std::string sScoreTime;
    std::string sScoreUsername;
    std::string sFmtedScoreScoreWithCombo;
    std::string sFmtedScorePPWithCombo;
    std::string sScoreAccuracy;
    std::string sScoreAccuracyFC;
    std::string sScoreMods;
    std::string sCustom;

    // STYLE::TOP_RANKS
    std::string sScoreTitle;
    std::string sScoreScorePPWeightedPP;
    std::string sScoreScorePPWeightedWeight;
    std::string sScoreWeight;

    std::vector<std::string> tooltipLines;
    std::string sScoreDateTime;

    // score data
    Mc::unique_ptr<FinishedScore> storedScore;
    int iScoreIndexNumber{1};
    u64 iScoreUnixTimestamp{0};

    ScoreGrade scoreGrade;

    STYLE style;
    AnimFloat fIndexNumberAnim;
    bool bIsPulseAnim{false};

    bool is_friend{false};
    bool is_submitting{false};
};
