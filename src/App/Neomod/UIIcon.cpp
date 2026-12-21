// Copyright (c) 2025, kiwec, All rights reserved.
#include "UIIcon.h"

#include "Osu.h"
#include "UniString.h"

UIIcon::UIIcon(char32_t icon) : UILabel(0.f, 0.f, 0.f, 0.f, "", UniString::to_utf8(std::u32string_view{&icon, 1})) {
    this->setFont(osu->getFontIcons());
    this->setDrawBackground(false);
    this->setDrawFrame(false);
    // hover-tooltip decoration: must not win the single-target click over the surface beneath
    this->setHandleLeftMouse(false);
}
