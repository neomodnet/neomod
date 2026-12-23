#pragma once
// Copyright (c) 2024, kiwec, All rights reserved.

#include "AnimationHandler.h"
#include "HUD.h"
#include "Color.h"
#include "UniquePtr.h"

#include <array>

class UIAvatar;
class ScoreboardSlot final {
   public:
    ScoreboardSlot() = delete;
    ScoreboardSlot(const ScoreboardSlot &) = delete;
    ScoreboardSlot &operator=(const ScoreboardSlot &) = delete;

    // move-only
    ScoreboardSlot(const SCORE_ENTRY &score, int index,
                   bool use_dummy_avatar = false,  //
                   int override_is_friend = -1     // if 0 or 1 then don't query online friend status
    );
    ScoreboardSlot(ScoreboardSlot &&) = default;
    ScoreboardSlot &operator=(ScoreboardSlot &&) = default;

    ~ScoreboardSlot() = default;

    static constexpr int NUM_ROWS{6};
    [[nodiscard]] static float getHeight();
    // y of the top edge of a row on screen
    [[nodiscard]] static float getRowY(float row);

    // moves to new_row from where the last move has got to (see getStartY()), or directly if not animated.
    // rows above the first one are off the scoreboard
    void updateIndex(int new_index, int new_row, float move_percent, bool animate);
    [[nodiscard]] int getIndex() const { return this->index; }

    // y of the top edge on screen, move_percent (0 to 1) into the current move
    [[nodiscard]] float getStartY(float move_percent) const;
    // true if the current move takes other from below this slot to above it
    [[nodiscard]] bool isPassedBy(const ScoreboardSlot &other) const;
    void draw(WinCondition scoring_metric, float start_y) const;

    SCORE_ENTRY score;

   private:
    // draw() helpers
    enum SlotColType : u8 { BKGND, COMBOACC, OTHER, COLTYPE_MAX };
    enum SlotColEffect : u8 { DEFAULT, HIGHLIGHT, TOP, DEAD, FRIEND, COLEFFECT_MAX };

    static constexpr const std::array<std::array<Color, COLEFFECT_MAX>, COLTYPE_MAX> slot_colors{
        std::array<Color, COLEFFECT_MAX>{
            // BKGND
            rgb(0x114459),  // DEFAULT
            rgb(0x777777),  // HIGHLIGHT
            rgb(0x1b6a8c),  // TOP
            rgb(0x660000),  // DEAD
            rgb(0x9C205C),  // FRIEND
        },
        std::array<Color, COLEFFECT_MAX>{
            // COMBOACC
            rgb(0x5d9ca1),  // DEFAULT
            rgb(0x99fafe),  // HIGHLIGHT
            rgb(0x84dbe0),  // TOP
            rgb(0x5d9ca1),  // DEAD (unused, same as default)
            rgb(0x5d9ca1),  // FRIEND  (unused, same as default)
        },
        std::array<Color, COLEFFECT_MAX>{
            // OTHER
            rgb(0xaaaaaa),  // DEFAULT
            Colors::WHITE,  // HIGHLIGHT
            rgb(0xeeeeee),  // TOP
            rgb(0xee0000),  // DEAD
            rgb(0xaaaaaa),  // FRIEND  (unused, same as default)
        }};

    [[nodiscard]] forceinline SlotColEffect getCurSlotEffect() const {
        if(this->score.dead) return DEAD;
        if(this->score.highlight) return HIGHLIGHT;
        if(this->index == 0) return TOP;
        if(this->is_friend) return FRIEND;
        return DEFAULT;
    }

    void drawAvatar(vec2 pos, vec2 size, float alpha) const;

    Mc::unique_ptr<UIAvatar> avatar{nullptr};

    int index;
    float start_row = 0.f;
    float target_row = 0.f;
    AnimFloat fFlash;
    bool is_friend = false;
};
