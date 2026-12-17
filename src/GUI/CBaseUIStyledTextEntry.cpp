// Copyright (c) 2026, WH, All rights reserved.
#include "CBaseUIStyledTextEntry.h"

#include "UIStyle.h"

#include <cmath>
#include <utility>

CBaseUIStyledTextEntry::CBaseUIStyledTextEntry(std::string name) : CBaseUITextbox(0, 0, 0, 0, std::move(name)) {
    // (the style draws them)
    this->setDrawBackground(false);
    this->setDrawFrame(false);
}

CBaseUIStyledTextEntry::~CBaseUIStyledTextEntry() = default;

CBaseUIStyledTextEntry *CBaseUIStyledTextEntry::setNaturalWidth(float units) {
    if(units == this->naturalWidth) return this;
    this->naturalWidth = units;
    this->requestLayout();
    return this;
}

void CBaseUIStyledTextEntry::draw() {
    if(!this->isVisible()) return;

    using enum UIStyle::ControlState;
    const UIStyle::ControlState state = !this->isEnabled() ? DISABLED : this->bMouseInside ? HOVERED : NORMAL;
    const UIStyle &style = uiStyle();
    style.drawField(this->getRect(), state, this->isFocused());

    // the text, the selection and the caret (which keeps its blinking) in the style's colours
    this->textColor = state == DISABLED ? style.palette.textDisabled : style.palette.text;
    this->selectionColor = style.palette.accent;
    const float caretAlpha = this->caretColor.Af();
    this->caretColor = style.palette.text;
    this->caretColor.setA(caretAlpha);
    CBaseUITextbox::draw();
}

vec2 CBaseUIStyledTextEntry::getNaturalSize() {
    const UIStyle &style = uiStyle();
    return {style.px(this->naturalWidth), style.px(style.metrics.controlHeight)};
}

void CBaseUIStyledTextEntry::onResized() {
    const UIStyle &style = uiStyle();
    this->iTextOffsetX = (int)std::round(style.px(style.metrics.fieldPadding));
    CBaseUITextbox::onResized();
}
