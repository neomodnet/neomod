#pragma once
// Copyright (c) 2014, PG, All rights reserved.
#include "CBaseUIElement.h"
#include "Color.h"

#include <array>
#include <memory>

class CBaseUIButton;
class CBaseUIContainer;

class McFont;

class CBaseUIWindow : public CBaseUIElement {
    NOCOPY_NOMOVE(CBaseUIWindow)
   public:
    CBaseUIWindow(float xPos = 0, float yPos = 0, float xSize = 0, float ySize = 0, std::string name = {});
    ~CBaseUIWindow() override;

    void draw() override;
    virtual void drawCustomContent() { ; }
    void tick() override;
    void updateInput(CBaseUIEventCtx &c) override;

    void onKeyDown(KeyboardEvent &e) override;
    void onKeyUp(KeyboardEvent &e) override;

    // actions
    void close();
    void open();

    // set
    CBaseUIWindow *setSizeToContent(int horizontalBorderSize = 1, int verticalBorderSize = 1);
    CBaseUIWindow *setTitle(std::string text);
    CBaseUIWindow *setDrawFrame(bool drawFrame) {
        this->bDrawFrame = drawFrame;
        return this;
    }
    CBaseUIWindow *setDrawBackground(bool drawBackground) {
        this->bDrawBackground = drawBackground;
        return this;
    }

    CBaseUIWindow *setBackgroundColor(Color backgroundColor) {
        this->backgroundColor = backgroundColor;
        return this;
    }
    CBaseUIWindow *setFrameColor(Color frameColor) {
        this->frameColor = frameColor;
        return this;
    }

    // get
    bool isBusy() override;
    bool isActive() override;
    [[nodiscard]] inline CBaseUIContainer *getContainer() const { return this->container.get(); }

    // events
    void onMouseDownInside(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override;
    void onMouseUpInside(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override;
    void onMouseUpOutside(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override;
    void onMouseCancel() override;
    void onCapturedMouseMove() override;
    [[nodiscard]] std::optional<CURSORTYPE> getCursorShape() override;
    bool onWheel(WheelDelta vertical, WheelDelta horizontal) override;

    void onMoved() override;
    void onResized() override;

    virtual void onResolutionChange(vec2 newResolution);

    void onEnabled() override;
    void onDisabled() override;

    [[nodiscard]] std::span<CBaseUIElement *const> getAllChildren() const override { return this->children; }

   protected:
    void updateTitleBarMetrics();
    void updateResizeAndMoveLogic(bool captureMouse);
    void updateWindowLogic();

    virtual void onClosed() { ; }

   private:
    // title bar
    std::unique_ptr<CBaseUIContainer> titleBarContainer;
    CBaseUIButton *closeButton;  // owned by the title bar container
    McFont *titleFont;
    std::string sTitle;
    float fTitleFontWidth;
    float fTitleFontHeight;
    int iTitleBarHeight;

    // main container
    std::unique_ptr<CBaseUIContainer> container;

    // title bar + main container, for tree walkers
    std::array<CBaseUIElement *, 2> children{};

    // resizing
    vec2 vResizeLimit{0.f};
    vec2 vLastSize{0.f};

    // moving
    vec2 vMousePosBackup{0.f};
    vec2 vLastPos{0.f};

    // colors
    Color frameColor;
    Color frameBrightColor;
    Color frameDarkColor;
    Color backgroundColor;
    Color titleColor;

    enum class RESIZETYPE : uint8_t {
        UNKNOWN = 0,
        TOPLEFT = 1,
        LEFT = 2,
        BOTLEFT = 3,
        BOT = 4,
        BOTRIGHT = 5,
        RIGHT = 6,
        TOPRIGHT = 7,
        TOP = 8,
    };

    // the frame's handle at a position, if one is there
    [[nodiscard]] RESIZETYPE resizeHandleAt(vec2 pos) const;

    RESIZETYPE iResizeType : 4;

    bool bResizeable;

    bool bDrawFrame;
    bool bDrawBackground;
    bool bRoundedRectangle;
    bool bResizing;

    bool bDrawTitleBarLine;
    bool bMoving;
};
