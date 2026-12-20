// Copyright (c) 2026, WH, All rights reserved.
// dummy graphics backend for headless mode (no rendering)
#pragma once

#include "Graphics.h"

class NullGraphics : public Graphics {
   public:
    // scene
    void beginScene() override {}
    void endScene() override {}

    // depth buffer
    void clearDepthBuffer() override {}

    // color
    void setColor(Color color) override;
    void setAlpha(float /*alpha*/) override {}

    // 2d primitive drawing
    void drawLinef(float /*x1*/, float /*y1*/, float /*x2*/, float /*y2*/) override {}
    void drawRectf(const RectOptions & /*opt*/) override {}
    using Graphics::fillRectf;
    void fillRectf(const FillRectOptions & /*opt*/) override {}
    void drawArcf(float /*cx*/, float /*cy*/, float /*radius*/, float /*startAngle*/, float /*endAngle*/) override {}
    void fillGradient(int /*x*/, int /*y*/, int /*width*/, int /*height*/, Color /*topLeftColor*/,
                      Color /*topRightColor*/, Color /*bottomLeftColor*/, Color /*bottomRightColor*/) override {}

    void drawQuad(int /*x*/, int /*y*/, int /*width*/, int /*height*/) override {}
    void drawQuad(vec2 /*topLeft*/, vec2 /*topRight*/, vec2 /*bottomRight*/, vec2 /*bottomLeft*/,
                  Color /*topLeftColor*/, Color /*topRightColor*/, Color /*bottomRightColor*/,
                  Color /*bottomLeftColor*/) override {}

    // 2d resource drawing
    void drawImage(const Image * /*image*/, AnchorPoint /*anchor*/ = AnchorPoint::CENTER, float /*edgeSoftness*/ = 0.0f,
                   McRect /*clipRect*/ = {}) final {}
    void drawString(McFont *font, std::string_view text, std::optional<TextFX> effects = std::nullopt) final;

    // 3d type drawing
    void drawVAO(VertexArrayObject * /*vao*/) override {}

    // stencil buffer
    void pushStencil() override {}
    void fillStencil(bool /*inside*/) override {}
    void popStencil() override {}

    // renderer settings
    void setClipping(bool /*enabled*/) override {}
    void setDepthBuffer(bool /*enabled*/) override {}
    void setColorWriting(bool /*r*/, bool /*g*/, bool /*b*/, bool /*a*/) override {}
    void setCulling(bool /*enabled*/) override {}
    void setVSync(bool /*enabled*/) override {}
    void setAntialiasing(bool /*enabled*/) override {}
    void setWireframe(bool /*enabled*/) override {}

    // renderer actions
    void flush() override {}

    // renderer info
    std::string_view getName() const override { return "NullGraphics"; }
    [[nodiscard]] vec2 getResolution() const override { return {1280.f, 720.f}; }
    std::string_view getVendor() override { return ""; }
    std::string_view getModel() override { return ""; }
    std::string_view getVersion() override { return ""; }
    int getVRAMTotal() override { return 0; }
    int getVRAMRemaining() override { return 0; }

    // callbacks
    void onResolutionChange(vec2 /*newResolution*/) override {}

    // factory
    Image *createImage(std::string filePath, bool mipmapped, bool keepInSystemMemory) override;
    Image *createImage(i32 width, i32 height, bool mipmapped, bool keepInSystemMemory) override;
    RenderTarget *createRenderTarget(int x, int y, int width, int height, MultisampleType msType) override;
    Shader *createShaderFromSource(std::string_view vertexShader, std::string_view fragmentShader) override;
    VertexArrayObject *createVertexArrayObject(DrawPrimitive primitive, DrawUsageType usage,
                                               bool keepInSystemMemory) override;

   protected:
    // 2d clipping
    void setClipRect(const McRect & /*clipRect*/) override {}
    [[nodiscard]] std::array<int, 4> getViewport() const override {
        return {0, 0, (int)this->getResolution().x, (int)this->getResolution().y};
    }
    void setViewport(int /*x*/, int /*y*/, int /*width*/, int /*height*/) override {}

    [[nodiscard]] vec2 getSmoothClipMin(const McRect &clipRect) const override { return clipRect.getPos(); }
    void onTransformUpdate() override {}
    std::vector<u8> getScreenshot(bool /*withAlpha*/) override { return {}; }
};
