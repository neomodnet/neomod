#pragma once
// Copyright (c) 2026, WH, All rights reserved.
#include "CBaseUITextbox.h"

#include <string>

// a line of text to type in, drawn by the style (see UIStyle), with the keys of a plain textbox. a subclass gives it
// other keys by overriding onKeyDown() (see CBaseUIStyledTextbox for a form's field)
class CBaseUIStyledTextEntry : public CBaseUITextbox {
    NOCOPY_NOMOVE(CBaseUIStyledTextEntry)
   public:
    explicit CBaseUIStyledTextEntry(std::string name = {});
    ~CBaseUIStyledTextEntry() override;

    // how wide it wants to be (units); it's as high as the style's controls
    CBaseUIStyledTextEntry *setNaturalWidth(float units);

    void draw() override;
    void onResized() override;
    [[nodiscard]] vec2 getNaturalSize() override;

   private:
    float naturalWidth{140.f};
};
