// Copyright (c) 2014, PG & 2026, WH, All rights reserved.
#include "CBaseUIWindow.h"

#include "CBaseUIBox.h"
#include "CBaseUIButton.h"
#include "CBaseUIStyledLabel.h"
#include "Engine.h"
#include "MakeDelegateWrapper.h"
#include "Mouse.h"
#include "UIStyle.h"
#include "Algorithms.h"

#include <utility>

namespace {
// (units)
constexpr float GRIP{4.f};  // how far in from its edges a press resizes it
constexpr vec2 MIN_SIZE{100.f, 90.f};

class CloseButton final : public CBaseUIButton {
    NOCOPY_NOMOVE(CloseButton)
   public:
    explicit CloseButton(std::string name) : CBaseUIButton(0, 0, 0, 0, std::move(name), {}) {}
    ~CloseButton() override = default;

    void draw() override {
        if(!this->isVisible()) return;

        using enum UIStyle::ControlState;
        const UIStyle::ControlState state = this->bActive && this->bMouseInside ? PRESSED
                                            : this->bMouseInside                ? HOVERED
                                                                                : NORMAL;
        const UIStyle &style = uiStyle();
        style.drawRow(this->getRect(), state);
        style.drawMark(this->getRect(), UIStyle::Mark::CLOSE, state);
    }
};
}  // namespace

CBaseUIWindow::CBaseUIWindow(std::string name) : CBaseUIContainer(0, 0, 0, 0, name) {
    // presses on its title bar and its edges move and resize it
    this->bClickThroughSelf = false;

    const UIStyle &style = uiStyle();

    // its parts are named after it, for scripts
    this->title = new CBaseUIStyledLabel({}, name + "_title");
    this->title->setJustification(TEXT_JUSTIFICATION::CENTERED);
    auto *closeButton = new CloseButton(name + "_close");
    closeButton->setClickCallback(SA::MakeDelegate<&CBaseUIWindow::close>(this));

    // the title bar keeps the grip around its close button free
    this->titleBar =
        (new CBaseUIBox(CBaseUIBox::Axis::ROW, name + "_titlebar"))->setPadding(GRIP)->setGap(style.metrics.gap);
    this->titleBar->add(this->title, BoxItem::flex())
        ->add(closeButton, BoxItem::fixed(style.metrics.controlHeight - 2.f * GRIP));

    this->content = (new CBaseUIBox(CBaseUIBox::Axis::COLUMN, name + "_content"))
                        ->setPadding(style.metrics.padding)
                        ->setGap(style.metrics.gap);

    this->frame = new CBaseUIBox(CBaseUIBox::Axis::COLUMN, name + "_frame");
    this->frame->add(this->titleBar, BoxItem::fixed(style.metrics.controlHeight))->add(this->content, BoxItem::flex());
    this->addBaseUIElement(this->frame);

    this->setVisible(false);
}

CBaseUIWindow::~CBaseUIWindow() = default;

void CBaseUIWindow::open() {
    if(this->isVisible()) return;
    this->setVisible(true);
    // a hidden container leaves its children where they were
    this->update_pos();
}

void CBaseUIWindow::close() {
    if(!this->isVisible()) return;
    this->setVisible(false);
    this->endDrag();
    this->onClosed();
}

CBaseUIWindow *CBaseUIWindow::setTitle(std::string text) {
    this->title->setText(std::move(text));
    return this;
}

CBaseUIWindow *CBaseUIWindow::setOpacity(float opacity) {
    this->opacity = opacity;
    return this;
}

void CBaseUIWindow::onResolutionChange(vec2 newResolution) {
    this->setSize(Mc::min(this->getSize().x, newResolution.x), Mc::min(this->getSize().y, newResolution.y));
    this->setPos(Mc::clamp(this->getPos().x, 0.f, newResolution.x - this->getSize().x),
                 Mc::clamp(this->getPos().y, 0.f, newResolution.y - this->getSize().y));
}

void CBaseUIWindow::draw() {
    if(!this->isVisible()) return;
    uiStyle().drawWindow(this->getRect(), this->titleBar->getSize().y, this->opacity);
    CBaseUIContainer::draw();
}

void CBaseUIWindow::onResized() {
    this->frame->setSize(this->getSize());
    CBaseUIContainer::onResized();
}

bool CBaseUIWindow::isBusy() { return this->isVisible() && (this->bBusy || CBaseUIContainer::isBusy()); }

CBaseUIWindow::Edges CBaseUIWindow::edgesAt(vec2 pos) const {
    const float grip = uiStyle().px(GRIP);
    const McRect &rect = this->getRect();
    return {.left = pos.x < rect.getX() + grip,
            .top = pos.y < rect.getY() + grip,
            .right = pos.x >= rect.getX() + rect.getWidth() - grip,
            .bottom = pos.y >= rect.getY() + rect.getHeight() - grip};
}

std::optional<CURSORTYPE> CBaseUIWindow::getCursorShape() {
    // over an edge, and the dragged one's while a resize goes on
    const Edges edges = this->dragEdges.any() ? this->dragEdges
                        : this->bMoving       ? Edges{}
                                              : this->edgesAt(mouse->getPos());
    if((edges.left && edges.top) || (edges.right && edges.bottom)) return CURSORTYPE::CURSOR_SIZE_VH;
    if((edges.left && edges.bottom) || (edges.right && edges.top)) return CURSORTYPE::CURSOR_SIZE_HV;
    if(edges.left || edges.right) return CURSORTYPE::CURSOR_SIZE_H;
    if(edges.top || edges.bottom) return CURSORTYPE::CURSOR_SIZE_V;
    return std::nullopt;
}

void CBaseUIWindow::onMouseDownInside(MouseButtonFlags /*buttons*/) {
    this->bBusy = true;
    this->grabRect = this->getRect();
    this->grabPos = mouse->getPos();
    this->dragEdges = this->edgesAt(this->grabPos);
    this->bMoving = !this->dragEdges.any() && this->grabPos.y < this->getPos().y + this->titleBar->getSize().y;
    // a started move or resize follows the cursor through captured moves, also outside the window
    if(this->bMoving || this->dragEdges.any()) this->lockCapture();
}

void CBaseUIWindow::onMouseUpInside(MouseButtonFlags /*buttons*/) { this->endDrag(); }
void CBaseUIWindow::onMouseUpOutside(MouseButtonFlags /*buttons*/) { this->endDrag(); }
void CBaseUIWindow::onMouseCancel() { this->endDrag(); }

void CBaseUIWindow::endDrag() {
    this->bBusy = false;
    this->bMoving = false;
    this->dragEdges = {};
}

void CBaseUIWindow::onCapturedMouseMove() {
    const vec2 delta = mouse->getPos() - this->grabPos;
    if(this->bMoving) {
        this->setPos(this->grabRect.getMin() + delta);
        return;
    }
    if(!this->dragEdges.any()) return;

    // the dragged edges follow the cursor, as far as the window stays between its smallest size and the screen
    const UIStyle &style = uiStyle();
    const vec2 min{style.px(MIN_SIZE.x), style.px(MIN_SIZE.y)};
    const vec2 max = engine->getScreenSize();
    vec2 topLeft = this->grabRect.getMin();
    vec2 bottomRight = this->grabRect.getMax();
    if(this->dragEdges.left) topLeft.x = Mc::clamp(topLeft.x + delta.x, bottomRight.x - max.x, bottomRight.x - min.x);
    if(this->dragEdges.right) bottomRight.x = Mc::clamp(bottomRight.x + delta.x, topLeft.x + min.x, topLeft.x + max.x);
    if(this->dragEdges.top) topLeft.y = Mc::clamp(topLeft.y + delta.y, bottomRight.y - max.y, bottomRight.y - min.y);
    if(this->dragEdges.bottom) bottomRight.y = Mc::clamp(bottomRight.y + delta.y, topLeft.y + min.y, topLeft.y + max.y);
    this->setPos(topLeft);
    this->setSize(bottomRight - topLeft);
}

bool CBaseUIWindow::onWheel(WheelDelta /*vertical*/, WheelDelta /*horizontal*/) {
    // a window is an opaque surface: a wheel over its frame must not scroll whatever lies beneath
    // (scrollable children are visited after us, so they still get first refusal)
    return true;
}
