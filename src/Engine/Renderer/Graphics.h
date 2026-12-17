#pragma once
// Copyright (c) 2012, PG, All rights reserved.

#include "noinclude.h"
#include "Registration.h"
#include "types.h"
#include "Color.h"
#include "Rect.h"
#include "Vectors.h"
#include "Graphics_fwd.h"  // type enums and TextFX
#include "StaticPImpl.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <array>
#include <optional>
#include <functional>

class ConVar;

class Image;
class McFont;
class Shader;
class RenderTarget;
class VertexArrayObject;

struct GraphicsPrivateData;

class Graphics {
    NOCOPY_NOMOVE(Graphics)

   public:
    struct RectOptions {
        float x{0.f}, y{0.f}, width{0.f}, height{0.f}, lineThickness{1.f};
        float cornerRadius{0.f};
        Color top{Colors::WHITE}, right{Colors::WHITE}, bottom{Colors::WHITE}, left{Colors::WHITE};
        bool withColor{false};
    };

    struct FillRectOptions {
        float x{0.f}, y{0.f}, width{0.f}, height{0.f};
        float cornerRadius{0.f};
    };

    struct ScreenshotParams {
        std::string savePath;  // if dataCB supplied, savePath is ignored
        std::function<void(std::vector<u8>)> dataCB;
        bool withAlpha;
    };

    // how many textures a draw can sample: Image/RenderTarget::bind(unit) take a unit below this, which shaders read
    // as "layout(set = 2, binding = unit) uniform sampler2D tex<unit>"
    static constexpr u32 MAX_TEXTURE_UNITS{4};

   public:
    friend class Environment;

    Graphics();
    virtual ~Graphics();

    // scene
    virtual void beginScene() = 0;
    virtual void endScene() = 0;

    // depth buffer
    virtual void clearDepthBuffer() = 0;

    // color
    // draws without vertex colors give every vertex this color instead (inCol in every shader, baked or not). the
    // default shaders draw the vertex color, times the texture if the draw has texcoords
    virtual void setColor(Color color);
    [[nodiscard]] Color getColor() const;
    virtual void setAlpha(float alpha);

    // 2d primitive drawing
    virtual void drawPixels(int x, int y, int width, int height, DrawPixelsType type, const void *pixels);
    virtual void drawPixel(int x, int y);
    virtual void drawLinef(float x1, float y1, float x2, float y2);

    // this is the main drawrect function
    virtual void drawRectf(const RectOptions &opt);
    virtual void fillRectf(const FillRectOptions &opt);
    virtual void drawArcf(float cx, float cy, float radius, float startAngle, float endAngle);

    virtual void fillGradient(int x, int y, int width, int height, Color topLeftColor, Color topRightColor,
                              Color bottomLeftColor, Color bottomRightColor);

    // passthroughs to convert various kinds of arguments to the base implementation
    inline void drawRectf(float x, float y, float width, float height, bool withColor = false,
                          Color top = Colors::WHITE, Color right = Colors::WHITE, Color bottom = Colors::WHITE,
                          Color left = Colors::WHITE) {
        return this->drawRectf(RectOptions{.x = x,
                                           .y = y,
                                           .width = width,
                                           .height = height,
                                           .top = top,
                                           .right = right,
                                           .bottom = bottom,
                                           .left = left,
                                           .withColor = withColor});
    }

    inline void drawLine(int x1, int y1, int x2, int y2) {
        return this->drawLinef((float)x1 + 0.5f, (float)y1 + 0.5f, (float)x2 + 0.5f, (float)y2 + 0.5f);
    }
    inline void drawLine(vec2 pos1, vec2 pos2) { return this->drawLinef(pos1.x, pos1.y, pos2.x, pos2.y); }
    inline void drawRectf(float x, float y, float width, float height, Color top, Color right, Color bottom,
                          Color left) {
        return this->drawRectf(x, y, width, height, true, top, right, bottom, left);
    }
    inline void drawRect(int x, int y, int width, int height) {
        return this->drawRectf((float)x + 0.5f, (float)y + 0.5f, (float)width, (float)height);
    }
    inline void drawRect(int x, int y, int width, int height, Color top, Color right, Color bottom, Color left) {
        return this->drawRectf((float)x + 0.5f, (float)y + 0.5f, (float)width, (float)height, top, right, bottom, left);
    }
    inline void drawRect(vec2 pos, vec2 size) {
        return this->drawRect((int)pos.x, (int)pos.y, (int)size.x, (int)size.y);
    }
    inline void drawRect(vec2 pos, vec2 size, Color top, Color right, Color bottom, Color left) {
        return this->drawRect((int)pos.x, (int)pos.y, (int)size.x, (int)size.y, top, right, bottom, left);
    }

    inline void drawRect(const McRect &rect) { return this->drawRect(rect.getMin(), rect.getSize()); }
    inline void drawRect(const McRect &rect, Color top, Color right, Color bottom, Color left) {
        return this->drawRect(rect.getMin(), rect.getSize(), top, right, bottom, left);
    }

    inline void drawRoundedRect(int x, int y, int width, int height, int radius) {
        return this->drawRectf(RectOptions{.x = (float)x + 0.5f,
                                           .y = (float)y + 0.5f,
                                           .width = (float)width,
                                           .height = (float)height,
                                           .cornerRadius = (float)radius});
    }
    inline void drawRoundedRect(vec2 pos, vec2 size, int radius) {
        return this->drawRoundedRect((int)pos.x, (int)pos.y, (int)size.x, (int)size.y, radius);
    }

    inline void drawArc(int cx, int cy, int radius, float startAngle, float endAngle) {
        return this->drawArcf((float)cx + 0.5f, (float)cy + 0.5f, (float)radius, startAngle, endAngle);
    }

    inline void fillRectf(float x, float y, float width, float height) {
        return this->fillRectf(FillRectOptions{.x = x, .y = y, .width = width, .height = height});
    }
    inline void fillRect(int x, int y, int width, int height) {
        return this->fillRectf((float)x, (float)y, (float)width, (float)height);
    }
    inline void fillRect(vec2 pos, vec2 size) {
        return this->fillRect((int)pos.x, (int)pos.y, (int)size.x, (int)size.y);
    }

    inline void fillRect(const McRect &rect) { return this->fillRect(rect.getMin(), rect.getSize()); }

    inline void fillRoundedRect(int x, int y, int width, int height, int radius) {
        return this->fillRectf(FillRectOptions{.x = (float)x,
                                               .y = (float)y,
                                               .width = (float)width,
                                               .height = (float)height,
                                               .cornerRadius = (float)radius});
    }
    inline void fillRoundedRect(vec2 pos, vec2 size, int radius) {
        return this->fillRoundedRect((int)pos.x, (int)pos.y, (int)size.x, (int)size.y, radius);
    }
    inline void fillGradient(vec2 pos, vec2 size, Color topLeftColor, Color topRightColor, Color bottomLeftColor,
                             Color bottomRightColor) {
        return this->fillGradient((int)pos.x, (int)pos.y, (int)size.x, (int)size.y, topLeftColor, topRightColor,
                                  bottomLeftColor, bottomRightColor);
    }

    virtual void drawQuad(int x, int y, int width, int height);
    virtual void drawQuad(vec2 topLeft, vec2 topRight, vec2 bottomRight, vec2 bottomLeft, Color topLeftColor,
                          Color topRightColor, Color bottomRightColor, Color bottomLeftColor);

    // 2d resource drawing
    virtual void drawImage(const Image *image, AnchorPoint anchor = AnchorPoint::CENTER, float edgeSoftness = 0.0f,
                           McRect clipRect = {});
    virtual void drawString(McFont *font, std::string_view text, std::optional<TextFX> effects = std::nullopt);

    // 3d type drawing
    virtual void drawVAO(VertexArrayObject *vao) = 0;

    // 2d clipping
    void pushClipRect(const McRect &clipRect);
    void popClipRect();

    // draws go to this viewport (in framebuffer pixels) until the matching popViewport()
    void pushViewport(const McRect &viewport);
    void popViewport();

    // stencil buffer
    virtual void pushStencil() = 0;
    virtual void fillStencil(bool inside) = 0;
    virtual void popStencil() = 0;

    // renderer settings
    virtual void setClipping(bool enabled) = 0;
    virtual void setAlphaTesting(bool enabled) = 0;
    virtual void setAlphaTestFunc(DrawCompareFunc alphaFunc, float ref) = 0;
    virtual void setBlending(bool enabled);
    [[nodiscard]] bool getBlending() const;
    virtual void setBlendMode(DrawBlendMode blendMode);
    [[nodiscard]] DrawBlendMode getBlendMode() const;
    virtual void setDepthBuffer(bool enabled) = 0;
    virtual void setColorWriting(bool r, bool g, bool b, bool a) = 0;
    inline void setColorWriting(bool enabled) { this->setColorWriting(enabled, enabled, enabled, enabled); }
    virtual void setCulling(bool enabled) = 0;
    virtual void setVSync(bool enabled) = 0;
    virtual void setAntialiasing(bool enabled) = 0;
    virtual void setWireframe(bool enabled) = 0;

    // renderer actions
    virtual void flush() = 0;

    // can be called any time
    MC_UNREVOCABLE void takeScreenshot(ScreenshotParams params);
    // a relative savePath is taken relative to the data directory
    void takeScreenshot(std::string_view savePath);

    // renderer info
    [[nodiscard]] virtual std::string_view getName() const = 0;

    // whether this backend samples textures/render targets with a bottom-left origin (OpenGL) instead of the
    // top-left screen-space convention; callers building texcoords or sampling the framebuffer must flip Y when true
    [[nodiscard]] virtual bool hasFlippedTextureOrigin() const { return false; }
    [[nodiscard]] virtual vec2 getResolution() const = 0;
    virtual std::string_view getVendor() = 0;
    virtual std::string_view getModel() = 0;
    virtual std::string_view getVersion() = 0;
    virtual int getVRAMTotal() = 0;
    virtual int getVRAMRemaining() = 0;

    // callbacks
    virtual void onResolutionChange(vec2 newResolution) = 0;
    virtual void onRestored() {}  // optionally recreate swapchain

    // factory
    virtual Image *createImage(std::string filePath, bool mipmapped, bool keepInSystemMemory) = 0;
    virtual Image *createImage(i32 width, i32 height, bool mipmapped, bool keepInSystemMemory) = 0;
    virtual RenderTarget *createRenderTarget(int x, int y, int width, int height, MultisampleType multiSampleType) = 0;
    // the sources aren't copied: they have to outlive the shader (e.g. embedded data), which compiles from them on load
    virtual Shader *createShaderFromSource(std::string_view vertexShader, std::string_view fragmentShader) = 0;
    virtual VertexArrayObject *createVertexArrayObject(DrawPrimitive primitive, DrawUsageType usage,
                                                       bool keepInSystemMemory) = 0;

   public:
    // provided core functions (api independent)

    // matrices & transforms
    void pushTransform();
    void popTransform();
    void forceUpdateTransform();

    // 2D
    // TODO: rename these to translate2D() etc.
    void translate(float x, float y, float z = 0);
    void translate(vec2 translation) { this->translate(translation.x, translation.y); }
    void translate(vec3 translation) { this->translate(translation.x, translation.y, translation.z); }
    void rotate(float deg, float x = 0, float y = 0, float z = 1);
    void rotate(float deg, vec3 axis) { this->rotate(deg, axis.x, axis.y, axis.z); }
    void scale(float x, float y, float z = 1);
    void scale(vec2 scaling) { this->scale(scaling.x, scaling.y, 1); }
    void scale(vec3 scaling) { this->scale(scaling.x, scaling.y, scaling.z); }

    // 3D
    void translate3D(float x, float y, float z);
    void translate3D(vec3 translation) { this->translate3D(translation.x, translation.y, translation.z); }
    void rotate3D(float deg, float x, float y, float z);
    void rotate3D(float deg, vec3 axis) { this->rotate3D(deg, axis.x, axis.y, axis.z); }
    void setWorldMatrix(Matrix4 &worldMatrix);
    void setWorldMatrixMul(Matrix4 &worldMatrix);
    void setProjectionMatrix(Matrix4 &projectionMatrix);

    [[nodiscard]] Matrix4 getWorldMatrix() const;
    [[nodiscard]] Matrix4 getProjectionMatrix() const;
    [[nodiscard]] Matrix4 getMVP() const;

    // 3d gui scenes
    void push3DScene(const McRect &region);
    void pop3DScene();
    void translate3DScene(float x, float y, float z = 0);
    void rotate3DScene(float rotx, float roty, float rotz);
    void offset3DScene(float x, float y, float z = 0);

   protected:
    static vec2 getAnchoredOrigin(AnchorPoint anchor, vec2 size);

    // appends the points of an arc from startAngle to endAngle (radians) to vao
    static void addArcVertices(VertexArrayObject &vao, float cx, float cy, float radius, float startAngle,
                               float endAngle);

    virtual void setClipRect(const McRect &clipRect) = 0;

    // the viewport draws currently go to, as x, y, width, height
    [[nodiscard]] virtual std::array<int, 4> getViewport() const = 0;
    virtual void setViewport(int x, int y, int width, int height) = 0;

    // enables the smoothclip shader for the clip rect, disable() it after drawing. null if it couldn't be loaded.
    // needs an up to date transform
    [[nodiscard]] Shader *enableSmoothClip(const McRect &clipRect, float edgeSoftness);
    // the clip rect corner with the lowest coordinates, in the framebuffer space read by the smoothclip shader
    [[nodiscard]] virtual vec2 getSmoothClipMin(const McRect &clipRect) const = 0;

    virtual bool init() { return true; }   // must be called after the OS implementation constructor
    virtual void onTransformUpdate() = 0;  // called if matrices have changed and need to be (re-)applied/uploaded

    // takeScreenshot will queue this up to be called at the end of draw()
    virtual std::vector<u8> getScreenshot(bool withAlpha = false) = 0;

    void updateTransform(bool force = false);

    // the transforms of a frame: beginScene() starts them with the 2d projection of the backend, endScene() ends them
    // (debug builds then check that every push*() had its pop*())
    void beginSceneTransform(Matrix4 projection);
    void endSceneTransform();

    void processPendingScreenshot();

    StaticPImpl<GraphicsPrivateData, 600> m_data;
};

// define/managed in Engine.cpp, declared here for convenience
extern Graphics *g;
