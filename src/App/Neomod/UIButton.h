#pragma once
// Copyright (c) 2016, PG, All rights reserved.
#include "AnimationHandler.h"
#include "CBaseUIButton.h"

class UIButton : public CBaseUIButton {
   public:
    UIButton(float xPos, float yPos, float xSize, float ySize, std::string name, std::string text)
        : CBaseUIButton(xPos, yPos, xSize, ySize, std::move(name), std::move(text)) {}

    void draw() override;
    void updateInput(CBaseUIEventCtx &c) override;

    UIButton *setColor(Color color) {
        this->color = color;
        return this;
    }
    UIButton *setUseDefaultSkin() {
        this->bDefaultSkin = true;
        return this;
    }

    UIButton *setTooltipText(std::string_view text);

    void onMouseInside() override;
    void onMouseOutside() override;

    void animateClickColor();
    bool is_loading = false;

    // HACKHACK: enough is enough
    bool bVisible2 = true;

   private:
    void onClicked(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override;
    void onFocusStolen() override;

    bool bDefaultSkin{false};
    Color color{Colors::WHITE};
    AnimFloat fClickAnim;
    float fHoverAlpha{0.f};

    std::vector<std::string> tooltipTextLines;
    bool bFocusStolenDelay{false};
};

// Hacky vertical button - only used for main menu's "Online Beatmaps" button
// I tried inheriting UIButton but it didn't like getting rotated :(
class UIButtonVertical : public CBaseUIButton {
   public:
    UIButtonVertical(float xPos, float yPos, float xSize, float ySize, std::string name, std::string text)
        : CBaseUIButton(xPos, yPos, xSize, ySize, std::move(name), std::move(text)) {}

    UIButtonVertical *setSizeToContent(int horizontalBorderSize = 1, int verticalBorderSize = 1) override;
    void drawText() override;
};
