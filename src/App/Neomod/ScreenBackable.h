#pragma once
// Copyright (c) 2016, PG, All rights reserved.
#include "UIScreen.h"
#include "UniquePtr.h"

class UIBackButton;

class ScreenBackable : public UIScreen {
    NOCOPY_NOMOVE(ScreenBackable)
   public:
    ScreenBackable();
    ~ScreenBackable() override;

    void draw() override;
    void tick() override;
    void updateInput(CBaseUIEventCtx &c) override;
    void onKeyDown(KeyboardEvent &e) override;
    void onResolutionChange(vec2 newResolution) override;
    virtual void onBack() = 0;
    virtual void updateLayout();

    Mc::unique_ptr<UIBackButton> backButton;
    bool backable{true};
};
