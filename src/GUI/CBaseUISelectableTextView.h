#pragma once
// Copyright (c) 2026, WH, All rights reserved.
#include "CBaseUIScrollView.h"

#include <compare>
#include <string>
#include <string_view>
#include <utility>

class McFont;

// a scrollview over text that can be selected with the mouse and copied out (logs and the like): a drag over the
// text selects it in place of the base's drag-scroll, a double click a word and a triple click a line, children keep
// their clicks. the subclass describes its text as runs in reading order (getRunCount()/getRun()) and draws the
// highlight behind its text (drawSelection())
class CBaseUISelectableTextView : public CBaseUIScrollView {
    NOCOPY_NOMOVE(CBaseUISelectableTextView)
   public:
    using CBaseUIScrollView::CBaseUIScrollView;
    ~CBaseUISelectableTextView() override = default;

    [[nodiscard]] std::optional<CURSORTYPE> getCursorShape() override;

    CBaseUISelectableTextView *setSelectionColor(Color color) {
        this->selectionColor = color;
        return this;
    }

    [[nodiscard]] bool hasSelection() const { return this->bHasSelection && this->selAnchor != this->selHead; }
    [[nodiscard]] std::string getSelectedText() const;
    void clearSelection() { this->bHasSelection = this->bSelecting = false; }

   protected:
    struct TextRun {
        std::string_view text;
        McFont *font;
        vec2 pos;                    // top left of the text's row, relative to the content origin
        float height;                // of the row
        float width;                 // of the text, in font units
        float scale;                 // the text is drawn at this scale
        std::string_view separator;  // what the copied text puts between the previous run and this one
    };

    // the runs in reading order: top to bottom, left to right within a row (the runs of a row share their pos.y). a
    // line starts at a run whose separator has a newline
    [[nodiscard]] virtual size_t getRunCount() const = 0;
    [[nodiscard]] virtual TextRun getRun(size_t index) const = 0;

    // screen position of the content's top left, which the runs are placed against (moves with the scrolling)
    [[nodiscard]] vec2 getContentOrigin() const;

    // the highlight behind the selected text; the subclass draws it before its text
    void drawSelection() const;

    // the first removedRuns runs are gone: the selection and the line being clicked on slide along with the rest
    void shiftSelection(size_t removedRuns);

    void onMouseDownInside(MouseButtonFlags buttons) override;
    void onMouseUpInside(MouseButtonFlags buttons) override;
    void onMouseUpOutside(MouseButtonFlags buttons) override;
    void onMouseCancel() override;
    void onCapturedMouseMove() override;
    void onCapturedMoveThrough() override;

    Color selectionColor{rgb(0x2a5a9a)};

   private:
    // a position in the text: run index + byte offset into it (x = that boundary's offset in font units, derived
    // from the two and only kept for drawing)
    struct TextPos {
        size_t run;
        size_t byte;
        float x;
        auto operator<=>(const TextPos &o) const {
            return this->run != o.run ? this->run <=> o.run : this->byte <=> o.byte;
        }
        bool operator==(const TextPos &o) const { return this->run == o.run && this->byte == o.byte; }
    };

    [[nodiscard]] TextPos posAt(size_t index, size_t byte) const;
    // the run under pos and pos.x in its font units (above the first row: its start, below a row: its end)
    [[nodiscard]] std::pair<size_t, float> runAt(vec2 pos) const;
    [[nodiscard]] TextPos hitTest(vec2 pos) const;
    // the runs [first, end) of the line the run at index is in
    [[nodiscard]] std::pair<size_t, size_t> lineOf(size_t index) const;
    // the word under pos, or its line when the selection goes by lines
    [[nodiscard]] std::pair<TextPos, TextPos> unitAt(vec2 pos) const;
    void beginSelection(vec2 pos, int clicks);
    void extendSelection(vec2 pos);
    void endSelection();

    TextPos selAnchor{};
    TextPos selHead{};
    // the presses in a row that began the selection: it extends by characters (1), by words (2) or by lines (3)
    int iSelectClicks{1};
    // the word or line a selection by words or lines began on
    TextPos unitStart{};
    TextPos unitEnd{};
    // the runs removed from the front so far: added to a run index, it names the same run across removals
    size_t iRemovedRuns{0};
    vec2 vPressPos;  // where a press on a child landed (the selection's anchor if the drag takes it)
    bool bHasSelection{false};
    bool bSelecting{false};
};
