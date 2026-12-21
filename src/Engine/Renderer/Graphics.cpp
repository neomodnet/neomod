// Copyright (c) 2016, PG, All rights reserved.
#include "Graphics.h"

#include "Camera.h"
#include "ConVar.h"
#include "Engine.h"
#include "Environment.h"
#include "Font.h"
#include "Paths.h"
#include "Image.h"
#include "Logging.h"
#include "ResourceManager.h"
#include "Shader.h"
#include "VertexArrayObject.h"

#include "Graphics_private.h"
#include "Algorithms.h"

#include <cmath>
#include <initializer_list>
#include <tuple>
#include <utility>

namespace {
// emit outer/inner vertex pairs for a triangle strip outline
inline void addArcStripVertices(VertexArrayObject &vao, float cx, float cy, float rInner, float rOuter,
                                float startAngle, float endAngle) {
    const int numSteps = Mc::max(1, (int)((endAngle - startAngle) / 0.05f));
    const float step = (endAngle - startAngle) / (float)numSteps;

    // rotate (c,s) by step each iteration
    const float cs = std::cos(step), ss = std::sin(step);
    float c = std::cos(startAngle), s = std::sin(startAngle);
    for(int i = 0; i < numSteps; i++) {
        vao.addVertex(rOuter * c + cx, rOuter * s + cy);
        vao.addVertex(rInner * c + cx, rInner * s + cy);
        const float nc = c * cs - s * ss;
        s = s * cs + c * ss;
        c = nc;
    }
    // final pair at exact endAngle
    c = std::cos(endAngle);
    s = std::sin(endAngle);
    vao.addVertex(rOuter * c + cx, rOuter * s + cy);
    vao.addVertex(rInner * c + cx, rInner * s + cy);
}
}  // namespace

void Graphics::addArcVertices(VertexArrayObject &vao, float cx, float cy, float radius, float startAngle,
                              float endAngle) {
    constexpr float step = 0.05f;
    const int numSteps = (int)((endAngle - startAngle) / step);

    // rotate (c,s) by step each iteration
    const float cs = std::cos(step), ss = std::sin(step);
    float c = std::cos(startAngle), s = std::sin(startAngle);
    for(int i = 0; i <= numSteps; i++) {
        vao.addVertex(radius * c + cx, radius * s + cy);
        const float nc = c * cs - s * ss;
        s = s * cs + c * ss;
        c = nc;
    }
    vao.addVertex(radius * std::cos(endAngle) + cx, radius * std::sin(endAngle) + cy);
}

vec2 Graphics::getAnchoredOrigin(AnchorPoint anchor, vec2 size) {
    vec2 ret;
    switch(anchor) {
        case AnchorPoint::CENTER:
            ret.x = -size.x / 2;
            ret.y = -size.y / 2;
            break;
        case AnchorPoint::TOP_LEFT:
            ret.x = 0;
            ret.y = 0;
            break;
        case AnchorPoint::TOP_RIGHT:
            ret.x = -size.x;
            ret.y = 0;
            break;
        case AnchorPoint::BOTTOM_LEFT:
            ret.x = 0;
            ret.y = -size.y;
            break;
        case AnchorPoint::LEFT:
            ret.x = 0;
            ret.y = -size.y / 2;
            break;
        default:
            if constexpr(Env::cfg(BUILD::DEBUG)) {
                debugLog("AnchorPoint {} not implemented", static_cast<size_t>(anchor));
                ret.x = 0;
                ret.y = 0;
            } else {
                std::unreachable();
            }
            break;
    }
    return ret;
}

void Graphics::takeScreenshot(ScreenshotParams params) { m_data->pendingScreenshots.push_back(std::move(params)); }

void Graphics::takeScreenshot(std::string_view savePath) {
    std::string path{savePath};
    if(!path.empty() && !Environment::isAbsolutePath(path)) path = fmt::format("{}/{}", Mc::Paths::data(), path);
    takeScreenshot(ScreenshotParams{std::move(path), {}, false});
}

void Graphics::processPendingScreenshot() {
    if(m_data->pendingScreenshots.empty()) return;

    // (taken out first: a callback may ask for the next one)
    auto screenshots = std::exchange(m_data->pendingScreenshots, {});
    for(auto &screenshot : screenshots) {
        auto &savePath = screenshot.savePath;
        auto &callback = screenshot.dataCB;

        if(savePath.empty() && !callback) {
            static i32 num = 0;
            Environment::createDirectory(Mc::Paths::screenshots());
            while(Environment::fileExists(fmt::format("{}/test_screenshot{}.png", Mc::Paths::screenshots(), num)))
                num++;
            savePath = fmt::format("{}/test_screenshot{}.png", Mc::Paths::screenshots(), num);
        }

        std::vector<u8> pixels = this->getScreenshot(screenshot.withAlpha);
        if(pixels.empty()) {
            if(callback) {
                callback({});
            } else {
                debugLog("failed to get pixel data (tried to save to {})", savePath);
            }
            continue;
        }

        if(callback) {
            callback(std::move(pixels));
        } else {
            Environment::createDirectory(savePath.substr(0, savePath.find_last_of("/\\")));
            const auto res = this->getResolution();
            if(Image::saveToImage(pixels.data(), (i32)res.x, (i32)res.y, screenshot.withAlpha ? 4 : 3, savePath)) {
                debugLog("saved to {}", savePath);
            }
        }
    }
}

Graphics::Graphics() : m_data() {
    // init matrix stacks
    m_data->bTransformUpToDate = false;
    m_data->worldTransformStack.emplace_back();
    m_data->projectionTransformStack.emplace_back();

    // init 3d gui scene stack
    m_data->bIs3dScene = false;
    m_data->scene3d_stack.push_back(false);

    cv::vsync.setCallback([](float on) -> void { return !!g ? g->setVSync(!!static_cast<int>(on)) : (void)0; });
}

Graphics::~Graphics() = default;

void Graphics::setBlending(bool enabled) { m_data->bBlendingEnabled = enabled; }
bool Graphics::getBlending() const { return m_data->bBlendingEnabled; }
void Graphics::setBlendMode(DrawBlendMode blendMode) { m_data->currentBlendMode = blendMode; }
DrawBlendMode Graphics::getBlendMode() const { return m_data->currentBlendMode; }
Color Graphics::getColor() const { return m_data->color; }

void Graphics::setColor(Color color) { m_data->color = color; }

void Graphics::setAlpha(float alpha) { m_data->color.setA(alpha); }

void Graphics::drawPixels(int /*x*/, int /*y*/, int /*width*/, int /*height*/, DrawPixelsType /*type*/,
                          const void * /*pixels*/) {
    // TODO: implement
}

void Graphics::drawPixel(int x, int y) {
    // TODO: this isn't really good...?
    this->drawLinef((float)x, (float)y, (float)x + 1.f, (float)y);
}

void Graphics::drawLinef(float x1, float y1, float x2, float y2) {
    this->updateTransform();

    auto lineVAO = VertexArrayObject::temp(DrawPrimitive::LINES);
    {
        lineVAO->addVertex(x1, y1);
        lineVAO->addVertex(x2, y2);
    }
    this->drawVAO(lineVAO.get());
}

void Graphics::drawRectf(const RectOptions &opts) {
    if(opts.cornerRadius > 0.f) {
        this->updateTransform();

        // draw as a filled triangle strip to avoid line rasterization differences
        const float r = opts.cornerRadius;
        const float x2 = opts.x + opts.width, y2 = opts.y + opts.height;
        const float hw = opts.lineThickness / 2.f;
        const float rInner = r - hw, rOuter = r + hw;
        auto triStripVAO = VertexArrayObject::temp(DrawPrimitive::TRIANGLE_STRIP);
        {
            addArcStripVertices(*triStripVAO, opts.x + r, opts.y + r, rInner, rOuter, PI_F, 1.5f * PI_F);
            addArcStripVertices(*triStripVAO, x2 - r, opts.y + r, rInner, rOuter, 1.5f * PI_F, 2.f * PI_F);
            addArcStripVertices(*triStripVAO, x2 - r, y2 - r, rInner, rOuter, 0.f, 0.5f * PI_F);
            addArcStripVertices(*triStripVAO, opts.x + r, y2 - r, rInner, rOuter, 0.5f * PI_F, PI_F);
            // close back to first vertex pair
            triStripVAO->addVertex(opts.x - hw, opts.y + r);
            triStripVAO->addVertex(opts.x + hw, opts.y + r);
        }
        this->drawVAO(triStripVAO.get());
        return;
    }

    // the edges are filled bands rather than lines to avoid different rasterization behavior across backends
    const float t = Mc::max(opts.lineThickness, 1.f);  // a thinner band can miss every pixel center of an edge
    const float ht = t / 2.f;
    const float x = opts.x, y = opts.y, w = opts.width, h = opts.height;

    this->updateTransform();

    // the bands don't overlap, so they go in one draw. each is split into triangles like a fillRectf() strip
    auto bandsVAO = VertexArrayObject::temp(DrawPrimitive::TRIANGLES);
    const auto addBand = [&](float bx, float by, float bw, float bh, Color color) {
        const vec2 tl{bx, by}, bl{bx, by + bh}, tr{bx + bw, by}, br{bx + bw, by + bh};
        for(const vec2 corner : {tl, bl, tr, tr, bl, br}) {
            bandsVAO->addVertex(corner);
            if(opts.withColor) bandsVAO->addColor(color);
        }
    };
    addBand(x - ht, y - ht, w, t, opts.top);
    addBand(x - ht, y + ht, t, h, opts.left);
    addBand(x + ht, y + h - ht, w, t, opts.bottom);
    addBand(x + w - ht, y - ht, t, h, opts.right);
    this->drawVAO(bandsVAO.get());
}

void Graphics::fillRectf(const FillRectOptions &opts) {
    this->updateTransform();

    if(opts.cornerRadius > 0.f) {
        const float r = opts.cornerRadius;
        const float x2 = opts.x + opts.width, y2 = opts.y + opts.height;
        auto triFanVAO = VertexArrayObject::temp(DrawPrimitive::TRIANGLE_FAN);
        {
            triFanVAO->addVertex(opts.x + opts.width * 0.5f, opts.y + opts.height * 0.5f);  // center (fan hub)

            addArcVertices(*triFanVAO, opts.x + r, opts.y + r, r, PI_F, 1.5f * PI_F);
            addArcVertices(*triFanVAO, x2 - r, opts.y + r, r, 1.5f * PI_F, 2.f * PI_F);
            addArcVertices(*triFanVAO, x2 - r, y2 - r, r, 0.f, 0.5f * PI_F);
            addArcVertices(*triFanVAO, opts.x + r, y2 - r, r, 0.5f * PI_F, PI_F);
            // close the fan back to the first perimeter vertex
            triFanVAO->addVertex(opts.x, opts.y + r);
        }
        this->drawVAO(triFanVAO.get());
    } else {
        auto triStripVAO = VertexArrayObject::temp(DrawPrimitive::TRIANGLE_STRIP);
        {
            triStripVAO->addVertex(opts.x, opts.y);
            triStripVAO->addVertex(opts.x, opts.y + opts.height);
            triStripVAO->addVertex(opts.x + opts.width, opts.y);
            triStripVAO->addVertex(opts.x + opts.width, opts.y + opts.height);
        }
        this->drawVAO(triStripVAO.get());
    }
}

void Graphics::drawArcf(float cx, float cy, float radius, float startAngle, float endAngle) {
    this->updateTransform();

    auto lineStripVAO = VertexArrayObject::temp(DrawPrimitive::LINE_STRIP);
    {
        addArcVertices(*lineStripVAO, cx, cy, radius, startAngle, endAngle);
    }
    this->drawVAO(lineStripVAO.get());
}

void Graphics::fillGradient(int x, int y, int width, int height, Color topLeftColor, Color topRightColor,
                            Color bottomLeftColor, Color bottomRightColor) {
    this->updateTransform();

    auto triStripVAO = VertexArrayObject::temp(DrawPrimitive::TRIANGLE_STRIP);
    {
        triStripVAO->addVertex((float)x, (float)y);
        triStripVAO->addColor(topLeftColor);
        triStripVAO->addVertex((float)x, (float)y + (float)height);
        triStripVAO->addColor(bottomLeftColor);
        triStripVAO->addVertex((float)x + (float)width, (float)y);
        triStripVAO->addColor(topRightColor);
        triStripVAO->addVertex((float)x + (float)width, (float)y + (float)height);
        triStripVAO->addColor(bottomRightColor);
    }
    this->drawVAO(triStripVAO.get());
}

void Graphics::drawQuad(int x, int y, int width, int height) {
    this->updateTransform();

    auto triStripVAO = VertexArrayObject::temp(DrawPrimitive::TRIANGLE_STRIP);
    {
        triStripVAO->addVertex((float)x, (float)y);
        triStripVAO->addTexcoord(0, 0);
        triStripVAO->addVertex((float)x, (float)y + (float)height);
        triStripVAO->addTexcoord(0, 1);
        triStripVAO->addVertex((float)x + (float)width, (float)y);
        triStripVAO->addTexcoord(1, 0);
        triStripVAO->addVertex((float)x + (float)width, (float)y + (float)height);
        triStripVAO->addTexcoord(1, 1);
    }
    this->drawVAO(triStripVAO.get());
}

void Graphics::drawQuad(vec2 topLeft, vec2 topRight, vec2 bottomRight, vec2 bottomLeft, Color topLeftColor,
                        Color topRightColor, Color bottomRightColor, Color bottomLeftColor) {
    this->updateTransform();

    auto triStripVAO = VertexArrayObject::temp(DrawPrimitive::TRIANGLE_STRIP);
    {
        triStripVAO->addVertex(topLeft.x, topLeft.y);
        triStripVAO->addColor(topLeftColor);
        triStripVAO->addVertex(bottomLeft.x, bottomLeft.y);
        triStripVAO->addColor(bottomLeftColor);
        triStripVAO->addVertex(topRight.x, topRight.y);
        triStripVAO->addColor(topRightColor);
        triStripVAO->addVertex(bottomRight.x, bottomRight.y);
        triStripVAO->addColor(bottomRightColor);
    }
    this->drawVAO(triStripVAO.get());
}

void Graphics::drawImage(const Image *image, AnchorPoint anchor, float edgeSoftness, McRect clipRect) {
    // skip entirely transparent images
    if(image == nullptr || !image->isGPUReady()) {
        if(image && cv::r_debug_drawimage.getBool()) {
            const vec2 size = image->getSize();
            const vec2 pos = getAnchoredOrigin(anchor, size);
            this->setColor(rgba(0xff00ff, 0xbb));
            Graphics::drawRectf(pos.x, pos.y, size.x, size.y);
        }
        return;
    }

    this->updateTransform();

    const vec2 size = image->getSize();
    const vec2 pos = getAnchoredOrigin(anchor, size);
    const auto [x, y, width, height] = std::tuple{pos.x, pos.y, size.x, size.y};

    // smoothing without a clip rect uses the exact image size
    const bool clipRectSpecified = vec::length(clipRect.getSize()) != 0;
    Shader *smoothClip = nullptr;
    if(edgeSoftness > 0.f)
        smoothClip = this->enableSmoothClip(clipRectSpecified ? clipRect : McRect{pos, size}, edgeSoftness);

    const bool fallbackClip = clipRectSpecified && !smoothClip;
    if(fallbackClip) this->pushClipRect(clipRect);

    auto triStripVAO = VertexArrayObject::temp(DrawPrimitive::TRIANGLE_STRIP);
    {
        triStripVAO->addVertex(x, y);
        triStripVAO->addTexcoord(0, 0);
        triStripVAO->addVertex(x, y + height);
        triStripVAO->addTexcoord(0, 1);
        triStripVAO->addVertex(x + width, y);
        triStripVAO->addTexcoord(1, 0);
        triStripVAO->addVertex(x + width, y + height);
        triStripVAO->addTexcoord(1, 1);
    }

    image->bind();
    {
        this->drawVAO(triStripVAO.get());
    }
    image->unbind();

    if(smoothClip) {
        smoothClip->disable();
    } else if(fallbackClip) {
        this->popClipRect();
    }

    if(cv::r_debug_drawimage.getBool()) {
        this->setColor(rgba(0xff00ff, 0xbb));
        Graphics::drawRectf(x, y, width, height);
    }
}

void Graphics::drawString(McFont *font, std::string_view text, std::optional<TextFX> effects) {
    if(font == nullptr || text.length() < 1 || !font->isReady()) return;

    this->updateTransform();

    if(cv::r_debug_flush_drawstring.getBool()) this->flush();

    font->drawString(text, effects);
}

void Graphics::pushViewport(const McRect &viewport) {
    m_data->viewportStack.push_back(this->getViewport());
    this->setViewport((int)viewport.getX(), (int)viewport.getY(), (int)viewport.getWidth(), (int)viewport.getHeight());
}

void Graphics::popViewport() {
    if(m_data->viewportStack.empty()) {
        debugLog("WARNING: viewport stack underflow!");
        return;
    }

    const auto [x, y, width, height] = m_data->viewportStack.back();
    m_data->viewportStack.pop_back();
    this->setViewport(x, y, width, height);
}

void Graphics::pushClipRect(const McRect &clipRect) {
    auto &stack = m_data->clipRectStack;
    stack.push_back(stack.empty() ? clipRect : stack.back().intersect(clipRect));

    this->setClipRect(stack.back());
}

void Graphics::popClipRect() {
    auto &stack = m_data->clipRectStack;
    stack.pop_back();

    if(!stack.empty())
        this->setClipRect(stack.back());
    else
        this->setClipping(false);
}

Shader *Graphics::enableSmoothClip(const McRect &clipRect, float edgeSoftness) {
    auto *&shader = m_data->smoothClipShader;
    if(!shader) shader = resourceManager->createShaderAuto("smoothclip");
    if(!shader->isReady()) return nullptr;

    const vec2 clipMin = this->getSmoothClipMin(clipRect);
    const vec2 clipMax = clipMin + clipRect.getSize();

    shader->enable();
    shader->setUniform2f("rect_min", clipMin.x, clipMin.y);
    shader->setUniform2f("rect_max", clipMax.x, clipMax.y);
    shader->setUniform1f("edge_softness", edgeSoftness);
    shader->setUniform4f("col", m_data->color);
    shader->setMVP(m_data->MP);
    return shader;
}

void Graphics::pushTransform() {
    m_data->worldTransformStack.push_back(m_data->worldTransformStack.back());
    m_data->projectionTransformStack.push_back(m_data->projectionTransformStack.back());
}

void Graphics::popTransform() {
    if(m_data->worldTransformStack.size() < 2) {
        engine->showMessageErrorFatal("World Transform Stack Underflow", "Too many pop*()s!");
        engine->shutdown();
        return;
    }

    if(m_data->projectionTransformStack.size() < 2) {
        engine->showMessageErrorFatal("Projection Transform Stack Underflow", "Too many pop*()s!");
        engine->shutdown();
        return;
    }

    m_data->worldTransformStack.pop_back();
    m_data->projectionTransformStack.pop_back();
    m_data->bTransformUpToDate = false;
}

void Graphics::translate(float x, float y, float z) {
    m_data->worldTransformStack.back().translate(x, y, z);
    m_data->bTransformUpToDate = false;
}

void Graphics::rotate(float deg, float x, float y, float z) {
    m_data->worldTransformStack.back().rotate(deg, x, y, z);
    m_data->bTransformUpToDate = false;
}

void Graphics::scale(float x, float y, float z) {
    m_data->worldTransformStack.back().scale(x, y, z);
    m_data->bTransformUpToDate = false;
}

void Graphics::translate3D(float x, float y, float z) {
    Matrix4 translation;
    translation.translate(x, y, z);
    this->setWorldMatrixMul(translation);
}

void Graphics::rotate3D(float deg, float x, float y, float z) {
    Matrix4 rotation;
    rotation.rotate(deg, x, y, z);
    this->setWorldMatrixMul(rotation);
}

void Graphics::setWorldMatrix(Matrix4 &worldMatrix) {
    m_data->worldTransformStack.pop_back();
    m_data->worldTransformStack.push_back(worldMatrix);
    m_data->bTransformUpToDate = false;
}

void Graphics::setWorldMatrixMul(Matrix4 &worldMatrix) {
    m_data->worldTransformStack.back() *= worldMatrix;
    m_data->bTransformUpToDate = false;
}

void Graphics::setProjectionMatrix(Matrix4 &projectionMatrix) {
    m_data->projectionTransformStack.pop_back();
    m_data->projectionTransformStack.push_back(projectionMatrix);
    m_data->bTransformUpToDate = false;
}

Matrix4 Graphics::getWorldMatrix() const { return m_data->worldTransformStack.back(); }
Matrix4 Graphics::getProjectionMatrix() const { return m_data->projectionTransformStack.back(); }
Matrix4 Graphics::getMVP() const { return m_data->MP; }

void Graphics::push3DScene(const McRect &region) {
    if(cv::r_debug_disable_3dscene.getBool()) return;

    // you can't yet stack 3d scenes!
    if(m_data->scene3d_stack.back()) {
        m_data->scene3d_stack.push_back(false);
        return;
    }

    // reset & init
    m_data->v3dSceneOffset = vec3{};
    constexpr float fov = 60.0f;

    // push true, set region
    m_data->bIs3dScene = true;
    m_data->scene3d_stack.push_back(true);
    m_data->scene3d_region = region;

    // backup transforms
    this->pushTransform();

    // calculate height to fit viewport angle
    float angle = (180.0f - fov) / 2.0f;
    float b = (engine->getScreenHeight() / std::sin(vec::radians(fov))) * std::sin(vec::radians(angle));
    float hc = std::sqrt(std::pow(b, 2.0f) - std::pow((engine->getScreenHeight() / 2.0f), 2.0f));

    // set projection matrix
    Matrix4 trans2 = Matrix4().translate(-1 + (region.getWidth()) / (float)engine->getScreenWidth() +
                                             (region.getX() * 2) / (float)engine->getScreenWidth(),
                                         1 - region.getHeight() / (float)engine->getScreenHeight() -
                                             (region.getY() * 2) / (float)engine->getScreenHeight(),
                                         0);
    Matrix4 projectionMatrix =
        trans2 * Camera::buildMatrixPerspectiveFovVertical(
                     vec::radians(fov), ((float)engine->getScreenWidth()) / ((float)engine->getScreenHeight()),
                     cv::r_3dscene_zn.getFloat(), cv::r_3dscene_zf.getFloat());
    m_data->scene3d_projection_matrix = projectionMatrix;

    // set world matrix
    Matrix4 trans = Matrix4().translate(-(float)region.getWidth() / 2 - region.getX(),
                                        -(float)region.getHeight() / 2 - region.getY(), 0);
    m_data->scene3d_world_matrix = Camera::buildMatrixLookAt(vec3(0, 0, -hc), vec3(0, 0, 0), vec3(0, -1, 0)) * trans;

    // force transform update
    this->updateTransform(true);
}

void Graphics::pop3DScene() {
    if(!m_data->scene3d_stack.back()) return;

    m_data->scene3d_stack.pop_back();

    // restore transforms
    this->popTransform();

    m_data->bIs3dScene = false;
}

void Graphics::translate3DScene(float x, float y, float z) {
    if(!m_data->scene3d_stack.back()) return;  // block if we're not in a 3d scene

    // translate directly
    m_data->scene3d_world_matrix.translate(x, y, z);

    // force transform update
    this->updateTransform(true);
}

void Graphics::rotate3DScene(float rotx, float roty, float rotz) {
    if(!m_data->scene3d_stack.back()) return;  // block if we're not in a 3d scene

    // first translate to the center of the 3d region, then rotate, then translate back
    Matrix4 rot;
    vec3 centerVec =
        vec3(m_data->scene3d_region.getX() + m_data->scene3d_region.getWidth() / 2 + m_data->v3dSceneOffset.x,
             m_data->scene3d_region.getY() + m_data->scene3d_region.getHeight() / 2 + m_data->v3dSceneOffset.y,
             m_data->v3dSceneOffset.z);
    rot.translate(-centerVec);

    // rotate
    if(rotx != 0) rot.rotateX(-rotx);
    if(roty != 0) rot.rotateY(-roty);
    if(rotz != 0) rot.rotateZ(-rotz);

    rot.translate(centerVec);

    // apply the rotation
    m_data->scene3d_world_matrix = m_data->scene3d_world_matrix * rot;

    // force transform update
    this->updateTransform(true);
}

void Graphics::offset3DScene(float x, float y, float z) { m_data->v3dSceneOffset = vec3(x, y, z); }

void Graphics::forceUpdateTransform() { this->updateTransform(); }

void Graphics::updateTransform(bool force) {
    if(!m_data->bTransformUpToDate || force) {
        m_data->worldMatrix = m_data->worldTransformStack.back();
        m_data->projectionMatrix = m_data->projectionTransformStack.back();

        // HACKHACK: 3d gui scenes
        if(m_data->bIs3dScene) {
            m_data->worldMatrix = m_data->scene3d_world_matrix * m_data->worldTransformStack.back();
            m_data->projectionMatrix = m_data->scene3d_projection_matrix;
        }

        m_data->MP = m_data->projectionMatrix * m_data->worldMatrix;

        this->onTransformUpdate();

        m_data->bTransformUpToDate = true;
    }
}

void Graphics::beginSceneTransform(Matrix4 projection) {
    this->pushTransform();
    this->setProjectionMatrix(projection);
    if(cv::r_globaloffset_x.getFloat() != 0.f || cv::r_globaloffset_y.getFloat() != 0.f)
        this->translate(cv::r_globaloffset_x.getFloat(), cv::r_globaloffset_y.getFloat());
    this->updateTransform();
}

void Graphics::endSceneTransform() {
    this->popTransform();

    if constexpr(!Env::cfg(BUILD::DEBUG)) return;

    if(m_data->worldTransformStack.size() > 1) {
        engine->showMessageErrorFatal("World Transform Stack Leak", "Make sure all push*() have a pop*()!");
        engine->shutdown();
    }

    if(m_data->projectionTransformStack.size() > 1) {
        engine->showMessageErrorFatal("Projection Transform Stack Leak", "Make sure all push*() have a pop*()!");
        engine->shutdown();
    }

    if(m_data->scene3d_stack.size() > 1) {
        engine->showMessageErrorFatal("3DScene Stack Leak", "Make sure all push*() have a pop*()!");
        engine->shutdown();
    }

    if(m_data->clipRectStack.size() > 0) {
        engine->showMessageErrorFatal("ClipRect Stack Leak", "Make sure all push*() have a pop*()!");
        engine->shutdown();
    }

    if(m_data->viewportStack.size() > 0) {
        engine->showMessageErrorFatal("Viewport Stack Leak", "Make sure all push*() have a pop*()!");
        engine->shutdown();
    }
}
