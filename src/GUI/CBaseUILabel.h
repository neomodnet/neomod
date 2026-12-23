#pragma once
// Copyright (c) 2014, PG, All rights reserved.
#include "CBaseUIElement.h"
#include "Color.h"
#include "Graphics_fwd.h"
class McFont;

class CBaseUILabel : public CBaseUIElement {
    NOCOPY_NOMOVE(CBaseUILabel)
   public:
    CBaseUILabel(float xPos = 0, float yPos = 0, float xSize = 0, float ySize = 0, std::string name = {},
                 std::string text = {});
    ~CBaseUILabel() override = default;

    void draw() override;

    // cancer
    void setRelSizeX(float x) { this->relRect.setSize({x, this->relRect.getSize().y}); }

    // set
    CBaseUILabel *setDrawFrame(bool drawFrame) {
        this->bDrawFrame = drawFrame;
        return this;
    }
    CBaseUILabel *setDrawBackground(bool drawBackground) {
        this->bDrawBackground = drawBackground;
        return this;
    }
    CBaseUILabel *setDrawTextOutline(bool drawTextOutline) {
        this->bDrawTextOutline = drawTextOutline;
        return this;
    }
    CBaseUILabel *setFrameColor(Color frameColor) {
        this->frameColor = frameColor;
        return this;
    }
    CBaseUILabel *setBackgroundColor(Color backgroundColor) {
        this->backgroundColor = backgroundColor;
        return this;
    }
    // NOTE: setDrawTextOutline also modifies behavior!
    CBaseUILabel *setTextFX(TextFX fx) {
        this->tfx = fx;
        return this;
    }
    CBaseUILabel *setTextColor(Color textColor) {
        this->tfx.col_text = textColor;
        return this;
    }
    CBaseUILabel *setOutlineColor(Color outlineColor) {
        this->tfx.col_outline = outlineColor;
        return this;
    }
    CBaseUILabel *setText(std::string text) {
        this->sText = std::move(text);
        this->updateStringMetrics();
        return this;
    }
    CBaseUILabel *setFont(McFont *font) {
        this->font = font;
        this->updateStringMetrics();
        return this;
    }

    CBaseUILabel *setSizeToContent(int horizontalBorderSize = 1, int verticalBorderSize = 1) {
        this->setSize(this->fStringWidth + 2 * horizontalBorderSize, this->fStringHeight + 2 * verticalBorderSize);
        return this;
    }
    CBaseUILabel *setWidthToContent(int horizontalBorderSize = 1) {
        this->setSizeX(this->fStringWidth + 2 * horizontalBorderSize);
        return this;
    }
    CBaseUILabel *setTextJustification(TEXT_JUSTIFICATION textJustification) {
        this->textJustification = textJustification;
        return this;
    }
    CBaseUILabel *setScale(float newScale) {
        this->fScale = newScale;
        this->updateStringMetrics();
        return this;
    }

    // get
    [[nodiscard]] inline Color getFrameColor() const { return this->frameColor; }
    [[nodiscard]] inline Color getBackgroundColor() const { return this->backgroundColor; }
    [[nodiscard]] inline Color getTextColor() const { return this->tfx.col_text; }
    [[nodiscard]] inline const TextFX &getTextFX() const { return this->tfx; }
    [[nodiscard]] inline McFont *getFont() const { return this->font; }
    [[nodiscard]] inline std::string_view getText() const { return this->sText; }
    [[nodiscard]] inline float getStringWidth() const { return this->fStringWidth; }
    [[nodiscard]] inline float getScale() const { return this->fScale; }

    void onResized() override { this->updateStringMetrics(); }

   protected:
    virtual void drawText();

    void updateStringMetrics();

    std::string sText;
    McFont *font;

    float fStringWidth{0.f};
    float fStringHeight{0.f};

    Color frameColor{Colors::WHITE};
    Color backgroundColor{Colors::BLACK};
    TextFX tfx;

    float fScale{1.f};
    TEXT_JUSTIFICATION textJustification{TEXT_JUSTIFICATION::LEFT};

    bool bDrawFrame{true};
    bool bDrawBackground{true};

    // TODO: this should probably be enabled by default,
    // but need to look over everything to make sure it looks right
    bool bDrawTextOutline{false};
};
