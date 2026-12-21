// Copyright (c) 2013, PG, All rights reserved.
#include "RenderTarget.h"

#include "ConVar.h"
#include "Engine.h"
#include "VertexArrayObject.h"
#include "Graphics.h"
#include "Logging.h"

static_assert(MultisampleType::X0 == MultisampleType{0});

RenderTarget::RenderTarget(int x, int y, int width, int height, MultisampleType multiSampleType)
    : Resource(RENDERTARGET),
      vao1(g->createVertexArrayObject(DrawPrimitive::TRIANGLES, DrawUsageType::STATIC, false)),
      vao2(g->createVertexArrayObject(DrawPrimitive::TRIANGLES, DrawUsageType::STATIC, false)),
      vPos(vec2{x, y}),
      vSize(width, height),
      multiSampleType(multiSampleType) {}

RenderTarget::~RenderTarget() = default;

namespace {
std::array<vec3, 6> quadVertices(int x, int y, int width, int height) {
    return {vec3{x, y, 0.f},     {x, y + height, 0.f}, {x + width, y + height, 0.f}, {x + width, y + height, 0.f},
            {x + width, y, 0.f}, {x, y, 0.f}};
}

// all draw*() functions of the RenderTarget class guarantee correctly flipped images
// if bind() is used, no guarantee can be made about the texture orientation (assuming an anonymous Renderer)
void drawCached(RenderTarget *rt, VertexArrayObject *vao, std::array<vec3, 6> &lastDrawVerts, int x, int y, int width,
                int height, Color color) {
    if(!rt->isReady()) {
        logIfCV(debug_rt, "WARNING: RenderTarget is not ready!");
        return;
    }

    g->setColor(color);

    rt->bind();
    {
        const std::array<vec3, 6> newVertices = quadVertices(x, y, width, height);

        if(!vao->isReady() || lastDrawVerts != newVertices) {
            vao->release();

            lastDrawVerts = newVertices;

            vao->setVertices(lastDrawVerts);

            const float vTop = g->hasFlippedTextureOrigin() ? 1.f : 0.f;
            const float vBot = g->hasFlippedTextureOrigin() ? 0.f : 1.f;
            vao->setTexcoords(
                std::array<vec2, 6>{vec2{0.f, vTop}, {0.f, vBot}, {1.f, vBot}, {1.f, vBot}, {1.f, vTop}, {0.f, vTop}});

            vao->loadAsync();
            vao->load();
        }

        g->drawVAO(vao);
    }
    rt->unbind();
}

CONSTINIT std::array<vec3, 6> lastDrawVerts1{};
CONSTINIT std::array<vec3, 6> lastDrawVerts2{};
}  // namespace

void RenderTarget::draw(int x, int y, Color color) {
    drawCached(this, this->vao1.get(), lastDrawVerts1, x, y, (int)this->vSize.x, (int)this->vSize.y, color);
}

void RenderTarget::draw(int x, int y, int width, int height) {
    drawCached(this, this->vao2.get(), lastDrawVerts2, x, y, width, height, Colors::WHITE);
}

void RenderTarget::drawRect(int x, int y, int width, int height) {
    if(!this->bReady) {
        logIfCV(debug_rt, "WARNING: RenderTarget is not ready!");
        return;
    }

    const float texCoordWidth0 = x / this->vSize.x;
    const float texCoordWidth1 = (x + width) / this->vSize.x;
    float texCoordHeight1 = y / this->vSize.y;
    float texCoordHeight0 = (y + height) / this->vSize.y;
    if(g->hasFlippedTextureOrigin()) {
        texCoordHeight1 = 1.0f - texCoordHeight1;
        texCoordHeight0 = 1.0f - texCoordHeight0;
    }

    g->setColor(Colors::WHITE);

    this->bind();
    {
        auto rectVAO = VertexArrayObject::temp(DrawPrimitive::TRIANGLES);
        rectVAO->setVertices(quadVertices(x, y, width, height));

        rectVAO->setTexcoords(std::array<vec2, 6>{vec2{texCoordWidth0, texCoordHeight1},
                                                  {texCoordWidth0, texCoordHeight0},
                                                  {texCoordWidth1, texCoordHeight0},
                                                  {texCoordWidth1, texCoordHeight0},
                                                  {texCoordWidth1, texCoordHeight1},
                                                  {texCoordWidth0, texCoordHeight1}});

        g->drawVAO(rectVAO.get());
    }
    this->unbind();
}

void RenderTarget::rebuild(int x, int y, int width, int height, MultisampleType multiSampleType) {
    this->vPos.x = x;
    this->vPos.y = y;
    this->vSize.x = width;
    this->vSize.y = height;
    this->multiSampleType = multiSampleType;

    this->vao1->release();
    this->vao2->release();
    this->reload();
}

void RenderTarget::rebuild(int x, int y, int width, int height) {
    this->rebuild(x, y, width, height, this->multiSampleType);
}

void RenderTarget::rebuild(int width, int height) {
    this->rebuild(this->vPos.x, this->vPos.y, width, height, this->multiSampleType);
}

void RenderTarget::rebuild(int width, int height, MultisampleType multiSampleType) {
    this->rebuild(this->vPos.x, this->vPos.y, width, height, multiSampleType);
}
