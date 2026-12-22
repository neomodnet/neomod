#pragma once
// Copyright (c) 2016, PG, All rights reserved.
#include "AnimationHandler.h"
#include "UIScreen.h"
#include "Span.h"

class TooltipOverlay final : public UIScreen {
    NOCOPY_NOMOVE(TooltipOverlay)
   public:
    TooltipOverlay();
    ~TooltipOverlay() override = default;

    void draw() override;

    void begin();
    void addLine(std::string text);
    void end();
    // begin() with these lines, then end()
    void show(Mc::span<const std::string> lines);

   private:
    AnimFloat fAnim;
    std::vector<std::string> lines;

    bool bDelayFadeout;
};
