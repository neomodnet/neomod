// Copyright (c) 2016, PG, All rights reserved.
#include "UICheckbox.h"

#include <utility>

#include "Engine.h"
#include "SString.h"
#include "TooltipOverlay.h"
#include "UI.h"

UICheckbox::UICheckbox(float xPos, float yPos, float xSize, float ySize, std::string name, std::string text)
    : CBaseUICheckbox(xPos, yPos, xSize, ySize, std::move(name), std::move(text)) {
    this->bFocusStolenDelay = false;
}

void UICheckbox::updateInput(CBaseUIEventCtx &c) {
    if(!this->bVisible || !this->bEnabled) return;
    CBaseUICheckbox::updateInput(c);

    if(this->isMouseInside() && this->tooltipTextLines.size() > 0 && !this->bFocusStolenDelay) {
        ui->getTooltipOverlay()->show(this->tooltipTextLines);
    }

    this->bFocusStolenDelay = false;
}

void UICheckbox::onFocusStolen() {
    CBaseUICheckbox::onFocusStolen();

    this->bMouseInside = false;
    this->bFocusStolenDelay = true;
}

void UICheckbox::setTooltipText(std::string_view text) {
    this->tooltipTextLines = SString::split_newlines<std::string>(text);
}
