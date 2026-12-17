// Copyright (c) 2011, PG & 2026, WH, All rights reserved.
#include "ConsoleWidgets.h"

#include "CBaseUIButton.h"
#include "ConVar.h"
#include "Console.h"
#include "Engine.h"
#include "Font.h"
#include "Graphics.h"
#include "Keyboard.h"
#include "Mouse.h"
#include "UIStyle.h"

#include "fmt/format.h"
#include "Algorithms.h"

#include <cmath>

namespace Mc {
float consoleLogScale(float scale) { return std::round(scale + 0.255f) * cv::console_overlay_scale.getFloat(); }
}  // namespace Mc

ConsoleTextbox::ConsoleTextbox(std::string name, ConsoleSuggestionList *suggestions)
    : CBaseUIStyledTextEntry(std::move(name)), suggestions(suggestions) {
    suggestions->setCommandCallback(SA::MakeDelegate<&ConsoleTextbox::onSuggestionPicked>(this));
}

void ConsoleTextbox::drawText() {
    // the top match dimmed behind the text, as long as the text is still a prefix of it (and nothing's being composed)
    if(cv::consolebox_draw_preview.getBool() && this->suggestions->isVisible() && !this->text.empty() &&
       keyboard->getComposition(this) == nullptr) {
        const std::string_view top = this->suggestions->getTopCommand();
        if(top.starts_with(this->text)) {
            g->setColor(uiStyle().palette.textDim);
            g->pushTransform();
            {
                g->translate((int)(this->getPos().x + this->iTextAddX + this->fTextScrollAddX),
                             (int)(this->getPos().y + this->iTextAddY));
                g->drawString(this->font, top);
            }
            g->popTransform();
        }
    }

    CBaseUIStyledTextEntry::drawText();
}

void ConsoleTextbox::onKeyDown(KeyboardEvent &e) {
    if(!this->isFocused() || !this->bVisible) return;

    // an edit ends up in setText, which syncs the suggestions
    CBaseUIStyledTextEntry::onKeyDown(e);

    if(this->hitEnter()) {
        this->submit();
    } else if(this->suggestions->isVisible()) {
        if(e == KEY_DOWN || (e == KEY_TAB && !keyboard->isShiftDown()))
            this->complete(this->suggestions->cycle(1));
        else if(e == KEY_UP || (e == KEY_TAB && keyboard->isShiftDown()))
            this->complete(this->suggestions->cycle(-1));
    } else if(e == KEY_DOWN || e == KEY_UP) {
        if(const std::string_view entry = Console::cycleHistory(e == KEY_DOWN ? 1 : -1); !entry.empty())
            this->complete(std::string{entry});
    }
}

void ConsoleTextbox::onFocusStolen() {
    CBaseUIStyledTextEntry::onFocusStolen();

    // the popup goes with the keyboard, as the source engine's does (a press elsewhere, escape, the console closing)
    this->suggestions->clear();
}

void ConsoleTextbox::onMouseDownOutside(MouseButtonFlags buttons) {
    // a press on the popup keeps the keyboard here, the click on a suggestion needs the popup to stay
    if(this->suggestions->isVisible() && this->suggestions->getRect().contains(mouse->getPos())) return;

    CBaseUIStyledTextEntry::onMouseDownOutside(buttons);
}

CBaseUITextbox *ConsoleTextbox::setText(std::string text) {
    CBaseUIStyledTextEntry::setText(std::move(text));

    // every way the text changes (typing, deleting, pasting, clearing) goes through here, complete() excepted
    if(this->text != this->sSuggestionsInput) {
        this->sSuggestionsInput = this->text;
        this->suggestions->rebuild(this->text);
    }
    return this;
}

void ConsoleTextbox::submit() {
    // the box is cleared before the command runs: it may swap the console style, i.e. close this view
    const std::string command{this->text};
    this->clear();
    Console::submit(command);
}

void ConsoleTextbox::complete(std::string text) {
    this->sSuggestionsInput = text;
    this->setText(std::move(text));
    this->setCursorPosRight();
}

void ConsoleTextbox::onSuggestionPicked(std::string command) {
    // unlike a keyboard cycle, a pick is an edit: the suggestions follow the completed text (nothing matches a name
    // plus a space, so the popup closes, as the source engine's does)
    this->setText(std::move(command));
    this->setCursorPosRight();
    this->requestFocus();  // the click on the popup took it
}

namespace {
constexpr uSz VISIBLE_ROWS{4};

// one match: the command with its value and, dimmed, its help text. a hovered row and the one the keyboard cycled to
// are highlighted
class ConsoleSuggestionRow final : public CBaseUIButton {
    NOCOPY_NOMOVE(ConsoleSuggestionRow)
   public:
    ConsoleSuggestionRow(std::string command, std::string text, std::string helpText, const ConsoleSuggestionList &list,
                         int index)
        : CBaseUIButton(0, 0, 0, 0, std::move(command), std::move(text)),
          list(list),
          sHelpText(std::move(helpText)),
          iIndex(index) {}
    ~ConsoleSuggestionRow() override = default;

    void draw() override {
        using enum UIStyle::ControlState;
        const UIStyle::ControlState state = this->bActive && this->bMouseInside ? PRESSED
                                            : this->bMouseInside                ? HOVERED
                                                                                : NORMAL;
        const UIStyle &style = uiStyle();
        style.drawRow(this->getRect(), state, this->list.getSelected() == this->iIndex);

        const float padding = style.px(style.metrics.fieldPadding);
        McRect text{this->getPos().x + padding, this->getPos().y, this->getSize().x - 2.f * padding, this->getSize().y};
        style.drawText(text, this->getText(), TEXT_JUSTIFICATION::LEFT, state);
        if(!cv::consolebox_draw_helptext.getBool() || this->sHelpText.empty()) return;

        // the help text goes after the command, cut to the room the row leaves it (only rows that are drawn need it)
        if(this->getSize().x != this->fFittedWidth) {
            this->fFittedWidth = this->getSize().x;
            const McFont *font = style.font();
            this->fHelpOffset = font->getStringWidth(this->getText()) + style.px(2.f * style.metrics.gap);
            const float room = text.getWidth() - this->fHelpOffset;
            this->sShownHelp = room > 0.f ? font->ellipsize(this->sHelpText, room) : std::string{};
        }
        text.setMinX(text.getX() + this->fHelpOffset);
        style.drawText(text, this->sShownHelp, TEXT_JUSTIFICATION::LEFT, state, true);
    }

   private:
    const ConsoleSuggestionList &list;
    std::string sHelpText;
    std::string sShownHelp;    // as much of it as fits
    float fFittedWidth{-1.f};  // the row's width sShownHelp was cut for
    float fHelpOffset{0.f};
    int iIndex;
};
}  // namespace

ConsoleSuggestionList::ConsoleSuggestionList(std::string name) : CBaseUIScrollView(0, 0, 0, 0, std::move(name)) {
    // the style draws them, see draw()
    this->setDrawBackground(false);
    this->setDrawFrame(false);
    this->setDrawScrollbars(false);
    this->setHorizontalScrolling(false);
    this->setVerticalScrolling(true);
    this->setVisible(false);
}

void ConsoleSuggestionList::draw() {
    if(!this->isVisible()) return;
    uiStyle().drawPopup(this->getRect());
    // a row scrolled partly out stays off the frame
    g->pushClipRect({this->getPos() + 1.f, this->getSize() - 2.f});
    CBaseUIScrollView::draw();
    g->popClipRect();
    this->drawStyledScrollbar();
}

void ConsoleSuggestionList::onResized() {
    CBaseUIScrollView::onResized();
    this->layoutRows();
}

void ConsoleSuggestionList::layoutRows() {
    // the rows fill it inside its 1px frame, which the scroll origin is inset by (a padding would show the next row
    // through it)
    const float rowHeight = uiStyle().px(uiStyle().metrics.rowHeight);
    const auto &rows = this->container.getElements();
    const float scrollbar = rows.size() > VISIBLE_ROWS ? cv::ui_scrollview_scrollbarwidth.getFloat() : 0.f;
    const float width = Mc::max(0.f, this->getSize().x - 2.f - scrollbar);
    for(uSz i = 0; i < rows.size(); i++) {
        rows[i]->setRelPos(0.f, (float)i * rowHeight);
        rows[i]->setSize(width, rowHeight);
    }
    this->container.update_pos();
    this->setScrollSizeToContent(2);
}

void ConsoleSuggestionList::rebuild(std::string_view input) {
    this->clear();

    std::vector<Console::Suggestion> suggestions = Console::getSuggestions(input);
    for(uSz i = 0; i < suggestions.size(); i++) {
        auto &suggestion = suggestions[i];
        auto *row = new ConsoleSuggestionRow(std::string{suggestion.command}, std::move(suggestion.display),
                                             std::string{suggestion.help}, *this, (int)i);
        row->setClickCallback(SA::MakeDelegate<&ConsoleSuggestionList::onSuggestionClicked>(this));
        this->container.addBaseUIElement(row);
    }

    if(!suggestions.empty()) {
        this->setSizeY((float)Mc::min(suggestions.size(), VISIBLE_ROWS) * uiStyle().px(uiStyle().metrics.rowHeight) +
                       2.f);
        this->layoutRows();
        this->scrollToElement(this->container.getElements()[0], 0, 1, false);  // new content, no scroll-in from the old
    }
    this->setVisible(!suggestions.empty());
}

void ConsoleSuggestionList::clear() {
    this->iSelected = -1;
    this->container.freeElements();
    this->setVisible(false);
}

std::string ConsoleSuggestionList::cycle(int dir) {
    const auto &rows = this->container.getElements();
    const int count = static_cast<int>(rows.size());
    if(count < 1) return {};

    if(dir > 0)
        this->iSelected = (this->iSelected < 0 || this->iSelected >= count - 1) ? 0 : this->iSelected + 1;
    else
        this->iSelected = (this->iSelected <= 0) ? count - 1 : this->iSelected - 1;

    this->scrollToElement(rows[this->iSelected], 0, 1);

    return fmt::format("{:s} ", rows[this->iSelected]->getName());
}

std::string_view ConsoleSuggestionList::getTopCommand() const {
    const auto &rows = this->container.getElements();
    return rows.empty() ? std::string_view{} : rows[0]->getName();
}

void ConsoleSuggestionList::onSuggestionClicked(CBaseUIButton *button) {
    if(this->commandCallback) this->commandCallback(fmt::format("{:s} ", button->getName()));
}
