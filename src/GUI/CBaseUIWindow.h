#pragma once
// Copyright (c) 2014, PG & 2026, WH, All rights reserved.
#include "CBaseUIContainer.h"

#include <optional>
#include <string>

class CBaseUIBox;
class CBaseUIStyledLabel;

// a window drawn by the style (see UIStyle): a title bar with a close button over a column of content (getContent()),
// moved by its title bar and resized by its edges. it starts out closed. a subclass fills the content, adds elements to
// the window itself to draw them over the content (placed by the subclass), and hears of it closing in onClosed()
class CBaseUIWindow : public CBaseUIContainer {
    NOCOPY_NOMOVE(CBaseUIWindow)
   public:
    explicit CBaseUIWindow(std::string name = {});
    ~CBaseUIWindow() override;

    void open();
    void close();

    CBaseUIWindow *setTitle(std::string text);
    // of its surfaces (see UIStyle::drawWindow())
    CBaseUIWindow *setOpacity(float opacity);
    // a column under the title bar, padded and spaced by the style
    [[nodiscard]] CBaseUIBox *getContent() const { return this->content; }

    // keeps it on a screen of this size
    void onResolutionChange(vec2 newResolution);

    void draw() override;
    void onResized() override;
    bool isBusy() override;
    [[nodiscard]] std::optional<CURSORTYPE> getCursorShape() override;

   protected:
    virtual void onClosed() {}

    void onMouseDownInside(MouseButtonFlags buttons) override;
    void onMouseUpInside(MouseButtonFlags buttons) override;
    void onMouseUpOutside(MouseButtonFlags buttons) override;
    void onMouseCancel() override;
    void onCapturedMouseMove() override;
    bool onWheel(WheelDelta vertical, WheelDelta horizontal) override;

   private:
    // the edges a press resizes it by
    struct Edges {
        bool left, top, right, bottom;
        [[nodiscard]] bool any() const { return this->left || this->top || this->right || this->bottom; }
    };
    [[nodiscard]] Edges edgesAt(vec2 pos) const;
    void endDrag();

    // owned by the window. the frame is as big as the window and holds the title bar over the content
    CBaseUIBox *frame;
    CBaseUIBox *titleBar;
    CBaseUIStyledLabel *title;
    CBaseUIBox *content;

    float opacity{1.f};

    // a drag in progress: the window and the mouse where it was pressed, what it moves
    McRect grabRect;
    vec2 grabPos{0.f};
    Edges dragEdges{};
    bool bMoving{false};
};
