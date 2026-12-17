#pragma once
// Copyright (c) 2016, PG, All rights reserved.
#ifndef OPENGLINTERFACE_H
#define OPENGLINTERFACE_H

#include "BaseEnvironment.h"

#if defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32)

#include "Graphics.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <vector>

using GLuint = unsigned int;
using GLsizei = int;

class OpenGLShader;
class OpenGLSync;

typedef struct SDL_Window SDL_Window;

// desktop OpenGL (2.1 and up) or OpenGL ES 3.0 (WebGL 2), whichever the build enables
class OpenGLInterface final : public Graphics {
    NOCOPY_NOMOVE(OpenGLInterface)

   public:
    // the attribute locations of the vertex inputs every shader declares (inPos, inCol, inTex)
    enum VertexInput : u8 { POSITION, COLOR, TEXCOORD, NUM_VERTEX_INPUTS };

    OpenGLInterface(SDL_Window *window);
    OpenGLInterface() = delete;
    ~OpenGLInterface() override;

    // scene
    void beginScene() override;
    void endScene() override;

    // depth buffer
    void clearDepthBuffer() override;

    // 2d primitive drawing
    void drawRectf(const RectOptions &opts) override;

    // 3d type drawing
    void drawVAO(VertexArrayObject *vao) override;

    // stencil
    void pushStencil() override;
    void fillStencil(bool inside) override;
    void popStencil() override;

    // renderer settings
    void setClipping(bool enabled) override;
    void setAlphaTesting(bool enabled) override;
    void setAlphaTestFunc(DrawCompareFunc alphaFunc, float ref) override;
    void setBlending(bool enabled) override;
    void setBlendMode(DrawBlendMode blendMode) override;
    void setDepthBuffer(bool enabled) override;
    void setColorWriting(bool r, bool g, bool b, bool a) override;
    void setCulling(bool culling) override;
    void setVSync(bool vsync) override;
    void setAntialiasing(bool aa) override;
    void setWireframe(bool enabled) override;

    // renderer actions
    void flush() override;

    // renderer info
    [[nodiscard]] std::string_view getName() const override { return Env::cfg(REND::GLES32) ? "OpenGL ES" : "OpenGL"; }
    [[nodiscard]] bool hasFlippedTextureOrigin() const override { return true; }
    [[nodiscard]] vec2 getResolution() const override { return this->vResolution; }
    std::string_view getVendor() override;
    std::string_view getModel() override;
    std::string_view getVersion() override;
    int getVRAMTotal() override;
    int getVRAMRemaining() override;

    // callbacks
    void onResolutionChange(vec2 newResolution) override;

    // factory
    Image *createImage(std::string filePath, bool mipmapped, bool keepInSystemMemory) override;
    Image *createImage(i32 width, i32 height, bool mipmapped, bool keepInSystemMemory) override;
    RenderTarget *createRenderTarget(int x, int y, int width, int height, MultisampleType multiSampleType) override;
    Shader *createShaderFromSource(std::string_view vertexShader, std::string_view fragmentShader) override;
    VertexArrayObject *createVertexArrayObject(DrawPrimitive primitive, DrawUsageType usage,
                                               bool keepInSystemMemory) override;

    // 1x1 transparent texture, bound in place of entirely transparent images (which are never uploaded)
    [[nodiscard]] inline GLuint getTransparentTexture() const { return this->transparentTexture; }

    // the shared index buffer of the vaos with this pattern (see VertexArrayObject::setBlockIndices), grown to
    // numBlocks under the same name, or 0 if that fails
    GLuint reserveBlockIndices(std::span<const u16> pattern, u16 blockSize, u32 numBlocks);
    // binds one of those for an indexed draw, which leaves it bound
    void bindIndexBuffer(GLuint buffer);

    // makes draws go through this shader, or through the default shaders if null
    void bindShader(OpenGLShader *shader);
    [[nodiscard]] inline OpenGLShader *getActiveShader() const { return this->activeShader; }

   protected:
    bool init() override;

    // 2d clipping
    void setClipRect(const McRect &clipRect) override;
    [[nodiscard]] std::array<int, 4> getViewport() const override;
    void setViewport(int x, int y, int width, int height) override;
    [[nodiscard]] vec2 getSmoothClipMin(const McRect &clipRect) const override;

    void onTransformUpdate() override;
    std::vector<u8> getScreenshot(bool withAlpha = false) override;

   private:
    // logs a gl error left over from the frame (debug builds)
    void handleGLErrors();

    // where a draw reads a vertex input from: a buffer at the offset data, or client memory at data while buffer is 0.
    // neither = no data. stride 0 = tightly packed
    struct VertexSource {
        GLuint buffer{0};
        const void *data{nullptr};
        GLsizei stride{0};
    };

    // points the vertex inputs at these sources and binds the shader of a draw from them, up to date
    void setVertexInputs(std::span<const VertexSource, NUM_VERTEX_INPUTS> sources, bool textured);

    void useProgram(GLuint program);

    SDL_Window *window;

    // renderer
    bool bInScene{false};
    vec2 vResolution{0.f};

    // the enabled shader, or null while draws go through the default ones
    OpenGLShader *activeShader{nullptr};

    // the default shaders, by whether the draw is textured. separate programs, since untextured draws would pay for
    // the texture read of a shared one even behind a branch
    std::array<std::unique_ptr<OpenGLShader>, 2> defaultShaders;

    // tracked by name: a deleted program keeps it while bound, so no new program can get it behind this
    GLuint boundProgram{0};

    // tracked by name too: only the block index buffers are bound there, which live as long as this
    GLuint boundIndexBuffer{0};

    // vertex inputs: whether each one points at its place in the stream buffer, whether it is enabled, and the
    // constant color while COLOR isn't
    std::array<bool, NUM_VERTEX_INPUTS> inputStreamed{};
    std::array<bool, NUM_VERTEX_INPUTS> inputEnabled{};
    std::optional<Color> constColor;

    // immediate draws on webgl, which only draws from buffers: every input interleaved into one buffer, so that a
    // draw uploads once and the inputs keep pointing at the same places
    struct StreamVertex {
        vec3 pos;
        Color col;
        vec2 tex;
    };
    std::vector<StreamVertex> streamVertices;
    GLuint streamBuffer{0};
    size_t streamCapacity{0};

    GLuint transparentTexture{0};

    // see reserveBlockIndices()
    struct BlockIndexBuffer {
        std::vector<u16> pattern;
        u16 blockSize;
        u32 numBlocks;
        GLuint buffer;
    };
    std::vector<BlockIndexBuffer> blockIndexBuffers;

    // frame queue management
    std::unique_ptr<OpenGLSync> syncobj;
};

#endif

#endif
