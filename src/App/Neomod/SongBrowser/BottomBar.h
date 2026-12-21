#pragma once
// Copyright (c) 2025, kiwec, All rights reserved.

#include "CBaseUIContainer.h"
#include "Delegate.h"

#include <array>
#include <string>

class ScreenBackable;

// the song select bar at the bottom: the mode, mods, random and options buttons, the back button and the user card.
// osu!stable skins rely on its quirks: hitboxes follow the hover images, so they can overlap,
// and the button art is often an overlay covering the whole screen.
class BottomBar final : public CBaseUIContainer {
    NOCOPY_NOMOVE(BottomBar)
   public:
    enum Button : u8 { MODE = 0, MODS = 1, RANDOM = 2, OPTIONS = 3, BTN_MAX = 4 };
    // what each button does, by Button
    using Actions = std::array<SA::delegate<void()>, BTN_MAX>;

    // screen: the one the bar is on, whose back button it draws
    BottomBar(ScreenBackable *screen, const Actions &actions);
    ~BottomBar() override = default;

    void draw() override;
    void tick() override;
    void updateInput(CBaseUIEventCtx &c) override;

    // for keyboard shortcuts: flashes the button unless it's hovered, then runs its action
    void press_button(Button btn);
    [[nodiscard]] f32 get_height() const;
    [[nodiscard]] static f32 get_min_height();

    static void update_export_progress(float progress, std::string entry_being_processed,
                                       const std::string &collection);
    static void update_export_progress_cb(float progress, std::string entry_being_processed) {
        return update_export_progress(progress, std::move(entry_being_processed), "");
    }

   private:
    class SelectionButton;
    std::array<SelectionButton *, BTN_MAX> btns{};
    ScreenBackable *screen;
};
