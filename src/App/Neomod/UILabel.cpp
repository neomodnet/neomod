// Copyright (c) 2025, kiwec, 2026, WH, All rights reserved.
#include "UILabel.h"

#include "SString.h"
#include "TooltipOverlay.h"
#include "UI.h"

void UILabel::updateInput(CBaseUIEventCtx& c) {
    if(!this->bVisible) return;
    CBaseUILabel::updateInput(c);

    if(this->isMouseInside() && this->tooltipTextLines.size() > 0 && !this->bFocusStolenDelay) {
        ui->getTooltipOverlay()->show(this->tooltipTextLines);
    }

    this->bFocusStolenDelay = false;
}

void UILabel::onFocusStolen() {
    CBaseUILabel::onFocusStolen();
    this->bMouseInside = false;
    this->bFocusStolenDelay = true;
}

void UILabel::setTooltipText(std::string_view text) {
    this->tooltipTextLines = SString::split_newlines<std::string>(text);
}

std::string UILabel::getTooltipText() const { return SString::join(this->tooltipTextLines, '\n'); }
