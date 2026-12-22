// Copyright (c) 2026, WH, All rights reserved.
#pragma once

#include "AnimationHandler.h"
#include "Color.h"
#include "CBaseUIContainer.h"
#include "MouseListener.h"

#include <span>
#include <string_view>
#include <string>
#include <functional>

class McFont;

namespace neomod::mainmenu {

class WrappedText final : public CBaseUIContainer {
    NOCOPY_NOMOVE(WrappedText)
   public:
    WrappedText(std::nullptr_t, float xPos = 0, float yPos = 0, float xSize = 0, float ySize = 0) = delete;
    WrappedText(McFont *font, float xPos = 0, float yPos = 0, float xSize = 0, float ySize = 0);
    ~WrappedText() override = default;

    WrappedText *setFont(McFont *font);
    // wraps the text at wrapWidth and sizes itself to the lines
    WrappedText *setText(const std::string &text, float wrapWidth);
    WrappedText *setTextColor(Color color);
    WrappedText *setOnMouseUpInsideCallback(std::function<void(MouseButtonFlags)> cb);

    void draw() override;

    void onMouseInside() override;
    void onMouseOutside() override;
    void onMouseUpInside(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override;

    void setVisibleCallback(float visible) { (void)this->setVisible(!!static_cast<int>(visible)); }

   private:
    McFont *font;
    Color textColor{rgb(200, 200, 200)};
    std::string lastText;
    float lastWrapWidth{0.f};
    AnimFloat hoverAnim;  // glows while it can be clicked
    std::function<void(MouseButtonFlags)> onMouseUpCB{nullptr};
};

std::string getCurrentTip();

void cycleTip(int addIndex);
void cycleToPreviousTip();
void cycleToNextTip();

}  // namespace neomod::mainmenu
