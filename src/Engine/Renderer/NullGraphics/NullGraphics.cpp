// Copyright (c) 2026, WH, All rights reserved.
// dummy graphics backend for headless mode (no rendering)
#include "NullGraphics.h"

#include "Font.h"
#include "Graphics_private.h"
#include "NullImage.h"
#include "RenderTarget.h"
#include "Shader.h"
#include "VertexArrayObject.h"

namespace {

class NullRenderTarget final : public RenderTarget {
   public:
    using RenderTarget::RenderTarget;

    void enable(bool /*clear*/) override {}
    void disable() override {}
    void bind(unsigned int /*textureUnit*/ = 0) override {}
    void unbind() override {}

   protected:
    void init() override { this->setReady(true); }
    void destroy() override {}
};

class NullShader final : public Shader {
   public:
    NullShader(std::string_view name) : Shader(name, {}, {}) {}

    void enable() override {}
    void disable() override {}

   protected:
    void init() override { this->setReady(true); }
    std::optional<std::string> compile(std::string_view /*vertexShader*/,
                                       std::string_view /*fragmentShader*/) override {
        return std::nullopt;
    }
    void destroy() override {}
    void writeUniform(std::string_view /*name*/, UniformType /*type*/, const void *const /*data*/,
                      unsigned int /*dataSize*/) override {}
};

class NullVertexArrayObject final : public VertexArrayObject {
   public:
    using VertexArrayObject::VertexArrayObject;

    void draw() override {}
};

}  // namespace

void NullGraphics::setColor(Color color) { m_data->color = color; }

void NullGraphics::drawString(McFont *font, std::string_view text, std::optional<TextFX> effects) {
    updateTransform();

    font->drawString(text, effects);
}

Image *NullGraphics::createImage(std::string filePath, bool mipmapped) {
    return new NullImage(std::move(filePath), mipmapped);
}

Image *NullGraphics::createImage(i32 width, i32 height, bool mipmapped) {
    return new NullImage(width, height, mipmapped);
}

RenderTarget *NullGraphics::createRenderTarget(int x, int y, int width, int height, MultisampleType msType) {
    return new NullRenderTarget(x, y, width, height, msType);
}

Shader *NullGraphics::createShader(std::string_view name) { return new NullShader(name); }

VertexArrayObject *NullGraphics::createVertexArrayObject(DrawPrimitive primitive, DrawUsageType usage,
                                                         bool keepInSystemMemory) {
    return new NullVertexArrayObject(primitive, usage, keepInSystemMemory);
}
