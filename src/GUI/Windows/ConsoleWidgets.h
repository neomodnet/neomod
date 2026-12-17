#pragma once
// Copyright (c) 2011, PG & 2026, WH, All rights reserved.
#include "CBaseUIScrollView.h"
#include "CBaseUIStyledTextEntry.h"
#include "MakeDelegateWrapper.h"

#include <string>
#include <string_view>
#include <utility>

class CBaseUIButton;
class ConsoleSuggestionList;

namespace Mc {
// integer text scale for the console font (tahoma 8 @ 96 dpi without antialiasing, only crisp in whole steps)
[[nodiscard]] float consoleLogScale(float scale);
}  // namespace Mc

// the command input. it drives the suggestion popup (the owner's element, placed by the owner): every edit rebuilds
// it, the top match is previewed dimmed behind the text, up/down/tab cycle it (up/down cycle the command history
// while there are no suggestions), enter submits, losing the keyboard dismisses it
class ConsoleTextbox final : public CBaseUIStyledTextEntry {
    NOCOPY_NOMOVE(ConsoleTextbox)
   public:
    ConsoleTextbox(std::string name, ConsoleSuggestionList *suggestions);
    ~ConsoleTextbox() override = default;

    void onKeyDown(KeyboardEvent &e) override;
    void onFocusStolen() override;

    CBaseUITextbox *setText(std::string text) override;

    // runs the text as a command and clears the box
    void submit();

   protected:
    void drawText() override;
    void onMouseDownOutside(MouseButtonFlags buttons) override;

   private:
    // puts a completion or a history entry into the box without touching the suggestions (tab keeps cycling)
    void complete(std::string text);
    void onSuggestionPicked(std::string command);

    ConsoleSuggestionList *suggestions;
    std::string sSuggestionsInput;  // the text the suggestions were last synced to
};

// the suggestion popup, drawn by the style: one row per matching convar, with keyboard cycling. it sizes its height to
// its rows (at most 4 show) and is visible while it has any; the owner gives it its width and places it
class ConsoleSuggestionList final : public CBaseUIScrollView {
    NOCOPY_NOMOVE(ConsoleSuggestionList)
   public:
    explicit ConsoleSuggestionList(std::string name);
    ~ConsoleSuggestionList() override = default;

    void draw() override;
    void onResized() override;

    // replaces the rows with the matches for the input text
    void rebuild(std::string_view input);
    // dismisses the popup
    void clear();

    // moves the selection down (dir > 0) or up, wrapping around, and returns the completed command for the input box
    std::string cycle(int dir);

    // called with the completed command when a suggestion is clicked
    void setCommandCallback(SA::delegate<void(std::string)> callback) { this->commandCallback = std::move(callback); }

    [[nodiscard]] std::string_view getTopCommand() const;
    [[nodiscard]] int getSelected() const { return this->iSelected; }

   private:
    void layoutRows();
    void onSuggestionClicked(CBaseUIButton *button);

    SA::delegate<void(std::string)> commandCallback;
    int iSelected{-1};
};
