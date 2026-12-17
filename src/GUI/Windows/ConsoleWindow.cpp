// Copyright (c) 2026, WH, All rights reserved.
#include "ConsoleWindow.h"

#include "CBaseUIBox.h"
#include "CBaseUISelectableTextView.h"
#include "CBaseUIStyledButton.h"
#include "ContainerRanges.h"
#include "ConVar.h"
#include "Console.h"
#include "ConsoleWidgets.h"
#include "Engine.h"
#include "Environment.h"
#include "Font.h"
#include "Graphics.h"
#include "KeyBindings.h"
#include "KeyboardEvent.h"
#include "Mouse.h"
#include "MakeDelegateWrapper.h"
#include "UIStyle.h"
#include "Algorithms.h"

#include <cmath>
#include <deque>
#include <utility>

// the scrollback: draws wrapped lines straight from its own copy of the log instead of holding one element per
// line; scrolling/scrollbar/wheel and the drag-selection (ctrl+c copies, see ConsoleWindow) come from the bases
class ConsoleLogView final : public CBaseUISelectableTextView {
    NOCOPY_NOMOVE(ConsoleLogView)
   public:
    explicit ConsoleLogView(std::string name)
        : CBaseUISelectableTextView(0, 0, 0, 0, std::move(name)), font(engine->getConsoleFont()) {
        // the text lies on the window body, which shows through; the style draws the scrollbar
        this->setDrawBackground(false);
        this->setDrawFrame(false);
        this->setDrawScrollbars(false);
        this->setHorizontalScrolling(false);
        this->setVerticalScrolling(true);
    }
    ~ConsoleLogView() override = default;

    void draw() override;
    void tick() override;

    void onResized() override;

    // dir > 0 = down
    void page(int dir) { this->scrollY(-dir * (int)this->getSize().y); }

   protected:
    [[nodiscard]] size_t getRunCount() const override { return this->lines.size(); }
    [[nodiscard]] TextRun getRun(size_t index) const override;

   private:
    struct Line {
        std::string text;
        Color color;
        float width;  // of the text, in font units
        u64 entrySeq;
    };

    // the line at the view's bottom edge, kept there across relayouts (by log entry, so it survives a re-wrap)
    struct Anchor {
        bool atBottom;
        u64 entrySeq;
        size_t subLine;
        f64 fraction;
    };

    void rewrap(Console::LogRange range);
    void append(Console::LogRange range);
    void wrapInto(u64 fromSeq, u64 toSeq);
    void updateScrollSize();
    [[nodiscard]] Anchor captureAnchor(f64 viewHeight) const;
    void applyAnchor(const Anchor &anchor);

    [[nodiscard]] float getTextScale() const { return Mc::consoleLogScale(uiStyle().getScale()); }
    [[nodiscard]] float getLineHeight() const {
        return std::round((this->font->getHeight() + 3.f) * this->getTextScale());
    }
    // the same inset as the input box's text
    [[nodiscard]] float getPadding() const { return uiStyle().px(uiStyle().metrics.fieldPadding); }
    [[nodiscard]] float getTextLeft() const { return this->getContentOrigin().x + this->getPadding(); }
    // screen y of the first line
    [[nodiscard]] float getContentTop() const { return this->getContentOrigin().y + this->getPadding(); }

    std::deque<Line> lines;
    McFont *font;
    float fWrapWidth{-1.f};
    f64 fLastHeight{0.};
    Console::LogRange logRange{.first = 0, .next = 0};  // the scrollback range the lines were built from
    bool bRewrapPending{true};
    Anchor pendingAnchor{.atBottom = true, .entrySeq = 0, .subLine = 0, .fraction = 0.};
};

void ConsoleLogView::draw() {
    if(!this->isVisible()) return;

    const float scale = this->getTextScale();
    const float lineHeight = this->getLineHeight();
    const float top = this->getContentTop();

    // only the lines inside the view
    const float scrollY = top - this->getPos().y;
    const size_t firstLine = static_cast<size_t>(Mc::max(0.f, std::floor(-scrollY / lineHeight)));
    const size_t lastLine =
        Mc::min(this->lines.size(), static_cast<size_t>(Mc::max(0.f, (this->getSize().y - scrollY) / lineHeight)) + 1);

    this->setSelectionColor(uiStyle().palette.accent);
    this->drawSelection();

    g->pushClipRect(this->getClipRect());
    {
        const float x = this->getTextLeft();
        const float firstBaseline = top + (this->font->getHeight() + 1) * scale;
        for(size_t i = firstLine; i < lastLine; i++) {
            const Line &line = this->lines[i];
            g->setColor(line.color);
            g->pushTransform();
            {
                g->scale(scale, scale);
                g->translate((int)x, (int)(firstBaseline + i * lineHeight));
                g->drawString(this->font, line.text);
            }
            g->popTransform();
        }
    }
    g->popClipRect();

    CBaseUIScrollView::draw();
    this->drawStyledScrollbar();
}

void ConsoleLogView::tick() {
    CBaseUIScrollView::tick();

    // the range moves at its end for new entries and at its start when old ones fall out (or on clear)
    const Console::LogRange range = Console::getLogRange();
    if(this->bRewrapPending)
        this->rewrap(range);
    else if(range.first != this->logRange.first || range.next != this->logRange.next)
        this->append(range);
}

void ConsoleLogView::onResized() {
    // whatever the new size, the line at the bottom edge stays there (following the newest line keeps following)
    const Anchor anchor = this->captureAnchor(this->fLastHeight);
    this->fLastHeight = this->getSize().y;

    CBaseUIScrollView::onResized();

    if(this->getSize().x != this->fWrapWidth) {
        // the anchor is applied once the lines are re-wrapped (in tick())
        this->bRewrapPending = true;
        this->pendingAnchor = anchor;
    } else
        this->applyAnchor(anchor);
}

void ConsoleLogView::rewrap(Console::LogRange range) {
    this->bRewrapPending = false;
    this->fWrapWidth = this->getSize().x;

    this->lines.clear();
    this->clearSelection();
    this->wrapInto(range.first, range.next);
    this->logRange = range;
    this->updateScrollSize();
    this->applyAnchor(this->pendingAnchor);
}

void ConsoleLogView::append(Console::LogRange range) {
    const bool wasAtBottom = this->isAtBottom();

    // entries older than the retained range fell out of the scrollback: the selection slides along
    size_t dropped = 0;
    while(!this->lines.empty() && this->lines.front().entrySeq < range.first) {
        this->lines.pop_front();
        dropped++;
    }
    if(dropped > 0) this->shiftSelection(dropped);

    const bool appended = range.next > this->logRange.next;
    this->wrapInto(Mc::max(this->logRange.next, range.first), range.next);
    this->logRange = range;
    this->updateScrollSize();

    // follow the newest line unless the user scrolled up (then the dropped rows must not shift the view)
    if(wasAtBottom && appended)
        this->scrollToY(-(int)this->vScrollSize.y, false);
    else if(dropped > 0 && !this->lines.empty())
        this->scrollToY((int)(this->vScrollPos.y + dropped * this->getLineHeight()), false);
}

void ConsoleLogView::wrapInto(u64 fromSeq, u64 toSeq) {
    const float scale = this->getTextScale();
    const f64 maxWidth =
        Mc::max(1.f, this->getSize().x - 2.f * this->getPadding() - cv::ui_scrollview_scrollbarwidth.getFloat()) /
        scale;
    for(u64 seq = fromSeq; seq < toSeq; seq++) {
        const Console::LogEntry &entry = Console::getLogEntry(seq);
        for(auto &text : this->font->wrap(entry.text, maxWidth)) {
            const float width = this->font->getStringWidth(text);
            this->lines.push_back({.text = std::move(text), .color = entry.color, .width = width, .entrySeq = seq});
        }
    }
}

void ConsoleLogView::updateScrollSize() {
    this->vScrollSize.x = 1.;
    this->vScrollSize.y = Mc::max(1.f, this->lines.size() * this->getLineHeight() + 2 * this->getPadding());

    // content that fits shows from the top (same as CBaseUIScrollView::onResized)
    if(this->vScrollSize.y < this->getSize().y && this->vScrollPos.y != 1) this->scrollToY(1);

    this->updateScrollbars();
}

ConsoleLogView::Anchor ConsoleLogView::captureAnchor(f64 viewHeight) const {
    // content y at the view's bottom edge
    const f64 bottomY = -this->vScrollPos.y + viewHeight;
    if(this->lines.empty() || bottomY >= this->vScrollSize.y)
        return {.atBottom = true, .entrySeq = 0, .subLine = 0, .fraction = 0.};

    const f64 row = (bottomY - this->getPadding()) / this->getLineHeight();
    const size_t index = static_cast<size_t>(Mc::clamp(std::floor(row), 0., static_cast<f64>(this->lines.size() - 1)));
    const u64 entrySeq = this->lines[index].entrySeq;
    size_t subLine = 0;
    while(index - subLine > 0 && this->lines[index - subLine - 1].entrySeq == entrySeq) subLine++;
    return {.atBottom = false, .entrySeq = entrySeq, .subLine = subLine, .fraction = row - std::floor(row)};
}

void ConsoleLogView::applyAnchor(const Anchor &anchor) {
    if(anchor.atBottom) {
        this->scrollToY(-(int)this->vScrollSize.y, false);
        return;
    }

    // the anchored entry's line again (it may wrap differently now, or have fallen out of the scrollback)
    const auto it = Mc::ranges::lower_bound(this->lines, anchor.entrySeq, {}, &Line::entrySeq);
    if(it == this->lines.end()) {
        this->scrollToY(-(int)this->vScrollSize.y, false);
        return;
    }
    size_t index = static_cast<size_t>(it - this->lines.begin());
    for(size_t sub = 0;
        sub < anchor.subLine && index + 1 < this->lines.size() && this->lines[index + 1].entrySeq == anchor.entrySeq;
        sub++)
        index++;

    const f64 bottomY = (static_cast<f64>(index) + anchor.fraction) * this->getLineHeight() + this->getPadding();
    this->scrollToY(static_cast<int>(std::round(this->getSize().y - bottomY)), false);
}

ConsoleLogView::TextRun ConsoleLogView::getRun(size_t index) const {
    const Line &line = this->lines[index];
    // a wrapped continuation of the same entry rejoins with the space the wrap dropped
    const bool continues = index > 0 && this->lines[index - 1].entrySeq == line.entrySeq;
    return {.text = line.text,
            .font = this->font,
            .pos = {this->getPadding(), this->getPadding() + index * this->getLineHeight()},
            .height = this->getLineHeight(),
            .width = line.width,
            .scale = this->getTextScale(),
            .separator = continues ? " " : "\n"};
}

ConsoleWindow::ConsoleWindow() : CBaseUIWindow("consolewindow") {
    this->setTitle("Console");

    this->logView = new ConsoleLogView("consolewindow_log");
    this->suggestions = new ConsoleSuggestionList("consolewindow_suggestions");
    this->input = new ConsoleTextbox("consolewindow_input", this->suggestions);
    auto *submitButton = new CBaseUIStyledButton("Submit", "consolewindow_submit");
    submitButton->setClickCallback([this]() -> void { this->input->submit(); });

    auto *inputRow = (new CBaseUIBox(CBaseUIBox::Axis::ROW, "consolewindow_inputrow"))->setGap(uiStyle().metrics.gap);
    inputRow->add(this->input, BoxItem::flex())->add(submitButton, BoxItem::fit());
    this->getContent()->add(this->logView, BoxItem::flex())->add(inputRow, BoxItem::fit());

    // not in the content: the popup hangs out of the window below the input box, and draws and hit-tests above it
    this->addBaseUIElement(this->suggestions);

    cv::console_window_alpha.setCallback(SA::MakeDelegate<&ConsoleWindow::onAlphaChangedCallback>(this));
    this->onAlphaChangedCallback(cv::console_window_alpha.getFloat());
}

ConsoleWindow::~ConsoleWindow() { cv::console_window_alpha.removeAllCallbacks(); }

void ConsoleWindow::onAlphaChangedCallback(float newValue) {
    // the surfaces' opacity is the user's (the text, the frames, the controls and the popup are not affected)
    this->setOpacity(newValue);
}

void ConsoleWindow::tick() {
    if(!this->isVisible()) return;

    CBaseUIWindow::tick();

    // the popup follows the input box, which the boxes may have laid out anew in this tick
    this->placeSuggestions();
}

void ConsoleWindow::updateInput(CBaseUIEventCtx &c) {
    if(!this->isVisible()) return;

    CBaseUIWindow::updateInput(c);

    // a press anywhere inside the window keeps the keyboard on the input box (the log, the buttons and the frame
    // are no focus holders); only a press outside releases it, through the textbox's own onMouseDownOutside
    if(mouse->isLeftPressed() && this->getRect().contains(mouse->getPos())) this->input->requestFocus();
}

void ConsoleWindow::onKeyDown(KeyboardEvent &e) {
    if(!this->isVisible()) return;

    // ctrl+c copies a log selection (unless the input box has its own selection to copy)
    if(e == KEY_C && (e.getModifiers() & KEYMOD_CLIPBOARD) && this->logView->hasSelection() &&
       !this->input->hasSelectedText()) {
        env->setClipBoardText(this->logView->getSelectedText());
        e.consume();
        return;
    }

    // the focused textbox consumes the keys it types or edits with, which only stops the listener chain, not the
    // checks below
    const bool focused = this->input->isFocused();
    CBaseUIWindow::onKeyDown(e);
    if(!focused) return;

    if(e == KEY_ESCAPE) {
        this->close();
        e.consume();
    } else if(e == KEY_PAGEUP || e == KEY_PAGEDOWN) {
        this->logView->page(e == KEY_PAGEDOWN ? 1 : -1);
        e.consume();
    }
}

void ConsoleWindow::toggle() {
    if(this->isVisible())
        this->close();
    else
        this->show();
}

void ConsoleWindow::show() {
    if(!this->bPlaced) {
        this->bPlaced = true;

        const vec2 screen = engine->getScreenSize();
        const vec2 size{std::round(screen.x * 0.6f), std::round(screen.y * 0.55f)};
        this->setSize(size);
        this->setPos(std::round((screen.x - size.x) / 2.f), std::round((screen.y - size.y) / 2.f));
    }

    this->open();
    this->input->requestFocus();
}

void ConsoleWindow::onClosed() { this->input->stealFocus(); }

void ConsoleWindow::placeSuggestions() {
    // right below the input box and as wide, so that it covers none of the log (a no-op unless the input box moved or
    // changed its width, so calling this every tick costs a few compares)
    const UIStyle &style = uiStyle();
    this->suggestions->setSizeX(this->input->getSize().x);
    const vec2 relPos =
        this->input->getPos() - this->getPos() + vec2{0.f, this->input->getSize().y + style.px(style.metrics.gap)};
    if(relPos == this->suggestions->getRelPos()) return;
    this->suggestions->setRelPos(relPos);
    this->update_pos();
}
