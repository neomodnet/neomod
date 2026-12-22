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

    void draw(WinCondition scoring_metric, float override_alpha = -1.f /* for HUD::drawDummy */);
    void updateIndex(int new_index, bool animate,
                     int player_index = -1 /* if -1 then we are the player, otherwise this is the player slot index */);
    [[nodiscard]] int getIndex() const { return this->index; }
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
    AnimFloat y;
    AnimFloat fAlpha;
    AnimFloat fFlash;
    bool is_friend = false;
    bool was_visible = false;
};
