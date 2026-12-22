#pragma once
// Copyright (c) 2016, PG, All rights reserved.
#include "CBaseUIButton.h"
#include "CBaseUIScrollView.h"
#include "CBaseUITextbox.h"
#include "UICheckbox.h"

#include "Delegate.h"
#include "UniquePtr.h"

#include <string>
#include <vector>

class CBaseUIContainer;

class UIContextMenuButton;
class UIContextMenuCheckbox;
class UIContextMenuTextbox;

class UIContextMenu final : public CBaseUIScrollView {
    NOCOPY_NOMOVE(UIContextMenu)
   public:
    void clampToBottomScreenEdge();
    void clampToRightScreenEdge();

   public:
    UIContextMenu(float xPos = 0, float yPos = 0, float xSize = 0, float ySize = 0, std::string name = {},
                  CBaseUIScrollView *parent = nullptr);
    ~UIContextMenu() override;

    void draw() override;
    void tick() override;
    void updateInput(CBaseUIEventCtx &c) override;

    void onKeyUp(KeyboardEvent &e) override;
    void onKeyDown(KeyboardEvent &e) override;

    using ButtonClickCallback = SA::delegate<void(std::string_view, int)>;
    void setClickCallback(ButtonClickCallback clickCallback) { this->clickCallback = std::move(clickCallback); }

    // gets the id and the new state of a toggled checkbox
    using CheckboxToggleCallback = SA::delegate<void(int, bool)>;
    void setToggleCallback(CheckboxToggleCallback toggleCallback) { this->toggleCallback = std::move(toggleCallback); }

    void setRemoveCallback(ButtonClickCallback removeCallback) { this->removeCallback = std::move(removeCallback); }

    void begin(int minWidth = 0, bool bigStyle = false, bool searchable = false);
    UIContextMenuButton *addButtonJustified(const std::string &text,
                                            TEXT_JUSTIFICATION j = TEXT_JUSTIFICATION::CENTERED, int id = -1);
    inline UIContextMenuButton *addButton(const std::string &text, int id = -1) {
        return this->addButtonJustified(text, TEXT_JUSTIFICATION::LEFT, id);
    };
    UIContextMenuButton *addRemovableButton(const std::string &text, int id = -1);
    UIContextMenuTextbox *addTextbox(const std::string &text, int id = -1);
    // toggling it keeps the menu open
    UIContextMenuCheckbox *addCheckbox(const std::string &text, bool checked, int id = -1);

    enum class EndStyle : u8 {
        CLAMP_TOP = (1 << 0),
        CLAMP_BOT = (1 << 1),
        CLAMP_LEFT = (1 << 2),
        CLAMP_RIGHT = (1 << 3),
        STANDALONE_SCROLL = (1 << 4),
        REPOSITION_ONSCREEN = (1 << 5),
        CLAMP_VERTICAL = CLAMP_TOP | CLAMP_BOT,
        CLAMP_HORIZONTAL = CLAMP_LEFT | CLAMP_RIGHT,
        CLAMP_BOUNDS = CLAMP_VERTICAL | CLAMP_HORIZONTAL,
    };
    void end(bool invertAnimation, EndStyle style);

    // compatibility wrapper to avoid messing with a bunch of code
    inline void end(bool invertAnimation, bool clampUnderflowAndOverflowAndEnableScrollingIfNecessary) {
        return this->end(invertAnimation,
                         clampUnderflowAndOverflowAndEnableScrollingIfNecessary
                             ? (EndStyle)((u8)EndStyle::CLAMP_VERTICAL | (u8)EndStyle::STANDALONE_SCROLL)
                             : EndStyle{0});
    }

    CBaseUIElement *setVisible(bool visible) override {
        // HACHACK: this->bVisible is always true, since we want to be able to put a context menu in a scrollview.
        //          When scrolling, scrollviews call setVisible(false) to clip items, and that breaks the menu.
        (void)visible;
        return this;
    }
    void setVisible2(bool visible2);

    bool isVisible() override { return this->bVisible2; }

    // the search box of a searchable menu while it's open: what its screen types into
    [[nodiscard]] UIContextMenuTextbox *getSearchTextbox() const {
        return this->bVisible2 ? this->searchTextbox : nullptr;
    }

    static constexpr const Color defaultBGColor{rgb(0x222222)};
    static constexpr const Color defaultFrameColor{Colors::WHITE};

   private:
    void onMouseDownOutside(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override;

    void onClick(UIContextMenuButton *button);
    void onRemove(UIContextMenuButton *button);
    void onToggle(CBaseUICheckbox *checkbox);
    void onHitEnter(UIContextMenuTextbox *textbox);

    void updateSearch();
    void highlight(UIContextMenuButton *button);

    std::vector<CBaseUIElement *> selfDeletionCrashWorkaroundScheduledElementDeleteHack;

    CBaseUIScrollView *parent = nullptr;
    UIContextMenuTextbox *containedTextbox = nullptr;
    ButtonClickCallback clickCallback = {};
    ButtonClickCallback removeCallback = {};
    CheckboxToggleCallback toggleCallback = {};

    std::vector<Mc::unique_ptr<UIContextMenuButton>> searchButtons;
    UIContextMenuTextbox *searchTextbox = nullptr;
    CBaseUIScrollView *searchList = nullptr;
    UIContextMenuButton *highlighted = nullptr;
    std::string sSearch;

    i32 iYCounter = 0;
    i32 iWidthCounter = 0;
    AnimFloat fAnimation;

    bool bVisible2 = false;
    bool bInvertAnimation = false;

    bool bBigStyle;
};

MAKE_FLAG_ENUM(UIContextMenu::EndStyle)

class UIContextMenuButton final : public CBaseUIButton {
    NOCOPY_NOMOVE(UIContextMenuButton)
   public:
    UIContextMenuButton(float xPos, float yPos, float xSize, float ySize, std::string name, std::string text, int id);
    ~UIContextMenuButton() override = default;

    void draw() override;
    void updateInput(CBaseUIEventCtx &c) override;

    void onMouseInside() override;
    void onMouseDownInside(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override;

    [[nodiscard]] inline int getID() const { return this->iID; }

    void setTooltipText(std::string_view text);

    using RemoveCallback = SA::delegate<void(UIContextMenuButton *)>;
    void setRemoveCallback(RemoveCallback removeCallback) { this->removeCallback = std::move(removeCallback); }

   protected:
    void onClicked(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override;

   private:
    [[nodiscard]] McRect getRemoveRect() const;
    [[nodiscard]] bool isMouseInsideRemove() const;

    int iID;
    RemoveCallback removeCallback = {};

    std::vector<std::string> tooltipTextLines;
};

class UIContextMenuCheckbox final : public UICheckbox {
    NOCOPY_NOMOVE(UIContextMenuCheckbox)
   public:
    UIContextMenuCheckbox(float xPos, float yPos, float xSize, float ySize, std::string name, std::string text, int id);
    ~UIContextMenuCheckbox() override = default;

    void onMouseInside() override;

    [[nodiscard]] inline int getID() const { return this->iID; }

   protected:
    void onPressed() override;

   private:
    int iID;
};

class UIContextMenuTextbox final : public CBaseUITextbox {
    NOCOPY_NOMOVE(UIContextMenuTextbox)
   public:
    UIContextMenuTextbox(float xPos, float yPos, float xSize, float ySize, std::string name, int id);
    ~UIContextMenuTextbox() override = default;

    [[nodiscard]] inline int getID() const { return this->iID; }

    // how far the text is from the left edge
    void setTextOffsetX(int textOffsetX) { this->iTextOffsetX = textOffsetX; }

   private:
    int iID;
};
