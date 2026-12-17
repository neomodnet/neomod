#pragma once
// Copyright (c) 2026, WH, All rights reserved.
#include "CBaseUIWindow.h"

class ConsoleLogView;
class ConsoleSuggestionList;
class ConsoleTextbox;

// source engine style console: a movable/resizable window with the log scrollback and an input box with suggestions
class ConsoleWindow final : public CBaseUIWindow {
    NOCOPY_NOMOVE(ConsoleWindow)
   public:
    ConsoleWindow();
    ~ConsoleWindow() override;

    void tick() override;
    void updateInput(CBaseUIEventCtx &c) override;

    void onKeyDown(KeyboardEvent &e) override;

    void toggle();
    void show();

   protected:
    void onClosed() override;

   private:
    void placeSuggestions();
    void onAlphaChangedCallback(float newValue);

    // owned by the window
    ConsoleLogView *logView;
    ConsoleTextbox *input;
    ConsoleSuggestionList *suggestions;

    bool bPlaced{false};  // the default geometry is derived from the screen size on first show
};
