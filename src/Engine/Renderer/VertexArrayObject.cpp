// Copyright (c) 2016, PG, All rights reserved.
#include "VertexArrayObject.h"

#include "ContainerRanges.h"
#include "Algorithms.h"
#include "Thread.h"
#include "noinclude.h"

#include <array>
#include <cassert>
#include <utility>

static_assert(DrawUsageType::STATIC == DrawUsageType{0});
static_assert(DrawPrimitive::TRIANGLES == DrawPrimitive{2});

namespace {
// a stack: handles are scoped, so they are always returned in reverse order
CONSTINIT std::array<VertexArrayObject, 4> s_tempVAOs{};
CONSTINIT size_t s_tempDepth{0};
}  // namespace

VertexArrayObject::Temp VertexArrayObject::temp(DrawPrimitive primitive) noexcept {
    assert(McThread::is_main_thread() && "temp vaos belong to the main thread");
    assert(s_tempDepth < s_tempVAOs.size() && "temp vaos nested too deep");
    VertexArrayObject &vao = s_tempVAOs[s_tempDepth++];
    vao.VertexArrayObject::destroy();
    vao.primitive = primitive;
    vao.blockIndices.clear();
    return Temp{&vao};
}

VertexArrayObject::Temp::~Temp() {
    assert(this->vao == &s_tempVAOs[s_tempDepth - 1]);
    --s_tempDepth;
}

void VertexArrayObject::init() {
    // this->bReady may only be set in inheriting classes, if baking was successful
}

void VertexArrayObject::initAsync() { this->setAsyncReady(true); }

void VertexArrayObject::destroy() {
    this->clear();

    this->iNumVertices = 0;
    this->bHasTexcoords = false;
    this->bHasColors = false;
}

void VertexArrayObject::clear() noexcept {
    this->iNumVertices = this->vertices.size();
    this->bHasTexcoords = !this->texcoords.empty();
    this->bHasColors = !this->colors.empty();
    this->vertices.clear();
    this->texcoords.clear();
    this->normals.clear();
    this->colors.clear();

    this->partialUpdateVertexIndices.clear();
    this->partialUpdateColorIndices.clear();
    // NOTE: do NOT set m_iNumVertices to 0! (also don't change m_bHasTexcoords)
}

void VertexArrayObject::addVertex(vec3 v) noexcept {
    this->vertices.push_back(v);
    ++this->iNumVertices;
}

void VertexArrayObject::addTexcoord(vec2 uv) noexcept { this->texcoords.push_back(uv); }

void VertexArrayObject::addNormal(vec3 normal) noexcept { this->normals.push_back(normal); }

void VertexArrayObject::addColor(Color color) noexcept { this->colors.push_back(color); }

void VertexArrayObject::addVertices(std::vector<vec3> vertices) noexcept {
    Mc::ranges::append(this->vertices, std::move(vertices));
    this->iNumVertices = this->vertices.size();
}

void VertexArrayObject::addTexcoords(std::vector<vec2> texcoords) noexcept {
    Mc::ranges::append(this->texcoords, std::move(texcoords));
}

void VertexArrayObject::addNormals(std::vector<vec3> normals) noexcept {
    Mc::ranges::append(this->normals, std::move(normals));
}

void VertexArrayObject::addColors(std::vector<Color> colors) noexcept {
    Mc::ranges::append(this->colors, std::move(colors));
}

void VertexArrayObject::addVertices(std::span<const vec3> vertices) noexcept {
    Mc::ranges::append(this->vertices, vertices);
    this->iNumVertices = this->vertices.size();
}

void VertexArrayObject::addTexcoords(std::span<const vec2> texcoords) noexcept {
    Mc::ranges::append(this->texcoords, texcoords);
}

void VertexArrayObject::addNormals(std::span<const vec3> normals) noexcept {
    Mc::ranges::append(this->normals, normals);
}

void VertexArrayObject::addColors(std::span<const Color> colors) noexcept { Mc::ranges::append(this->colors, colors); }

void VertexArrayObject::setVertices(std::span<const vec3> vertices) noexcept {
    Mc::ranges::assign(this->vertices, vertices);
    this->iNumVertices = this->vertices.size();
}

void VertexArrayObject::setTexcoords(std::span<const vec2> texcoords) noexcept {
    Mc::ranges::assign(this->texcoords, texcoords);
    this->bHasTexcoords = !this->texcoords.empty();
}

void VertexArrayObject::setNormals(std::span<const vec3> normals) noexcept {
    Mc::ranges::assign(this->normals, normals);
}

void VertexArrayObject::setColors(std::span<const Color> colors) noexcept { Mc::ranges::assign(this->colors, colors); }

void VertexArrayObject::setVertices(std::vector<vec3> &&vertices) noexcept {
    this->vertices = std::move(vertices);
    this->iNumVertices = this->vertices.size();
}

void VertexArrayObject::setTexcoords(std::vector<vec2> &&texcoords) noexcept {
    this->texcoords = std::move(texcoords);
    this->bHasTexcoords = !this->texcoords.empty();
}

void VertexArrayObject::setNormals(std::vector<vec3> &&normals) noexcept { this->normals = std::move(normals); }

void VertexArrayObject::setColors(std::vector<Color> &&colors) noexcept { this->colors = std::move(colors); }

void VertexArrayObject::setVertices(const std::vector<vec3> &vertices) noexcept {
    Mc::ranges::assign(this->vertices, vertices);
    this->iNumVertices = this->vertices.size();
}

void VertexArrayObject::setTexcoords(const std::vector<vec2> &texcoords) noexcept {
    Mc::ranges::assign(this->texcoords, texcoords);
    this->bHasTexcoords = !this->texcoords.empty();
}

void VertexArrayObject::setNormals(const std::vector<vec3> &normals) noexcept {
    Mc::ranges::assign(this->normals, normals);
}

void VertexArrayObject::setColors(const std::vector<Color> &colors) noexcept {
    Mc::ranges::assign(this->colors, colors);
}

void VertexArrayObject::setVertex(int index, vec2 v) noexcept {
    if(index < 0 || static_cast<size_t>(index) >= this->vertices.size()) return;

    this->vertices[index] = vec3{v.x, v.y, 0.f};

    this->partialUpdateVertexIndices.push_back(index);
}

void VertexArrayObject::setVertex(int index, vec3 v) noexcept {
    if(index < 0 || static_cast<size_t>(index) >= this->vertices.size()) return;

    this->vertices[index] = v;

    this->partialUpdateVertexIndices.push_back(index);
}

void VertexArrayObject::setColor(int index, Color color) noexcept {
    if(index < 0 || static_cast<size_t>(index) >= this->colors.size()) return;

    this->colors[index] = color;

    this->partialUpdateColorIndices.push_back(index);
}

void VertexArrayObject::setBlockIndices(std::span<const u16> pattern, u16 blockSize) noexcept {
    assert(this->primitive == DrawPrimitive::TRIANGLES && "block indices draw triangle lists");
    assert(blockSize > 0 && pattern.size() % 3 == 0);
    Mc::ranges::assign(this->blockIndices, pattern);
    this->blockSize = blockSize;
}

void VertexArrayObject::writeBlockIndices(std::span<const u16> pattern, u16 blockSize, u32 numBlocks,
                                          u32 *out) noexcept {
    for(u32 block = 0, base = 0; block < numBlocks; ++block, base += blockSize)
        for(const u16 index : pattern) *out++ = base + index;
}

void VertexArrayObject::setDrawRange(int fromIndex, int toIndex) noexcept {
    this->iDrawRangeFromIndex = fromIndex;
    this->iDrawRangeToIndex = toIndex;
}

void VertexArrayObject::setDrawPercent(float fromPercent, float toPercent, int nearestMultiple) noexcept {
    this->fDrawPercentFromPercent = Mc::clamp<float>(fromPercent, 0.0f, 1.0f);
    this->fDrawPercentToPercent = Mc::clamp<float>(toPercent, 0.0f, 1.0f);
    this->iDrawPercentNearestMultiple = nearestMultiple;
}

void VertexArrayObject::reserve(size_t vertexCount) noexcept {
    this->vertices.reserve(vertexCount);
    this->texcoords.reserve(vertexCount);
}

std::pair<int, int> VertexArrayObject::getDrawRange() const noexcept {
    const int multiple = this->iDrawPercentNearestMultiple;
    const auto count = this->blockIndices.empty()
                           ? this->iNumVertices
                           : this->iNumVertices / this->blockSize * (unsigned int)this->blockIndices.size();

    int start = this->iDrawRangeFromIndex;
    if(start < 0) {
        start = (int)((float)count * this->fDrawPercentFromPercent);
        if(multiple != 0 && start % multiple != 0) start += multiple - start % multiple;
    }

    int end = this->iDrawRangeToIndex;
    if(end < 0) {
        end = (int)((float)count * this->fDrawPercentToPercent);
        if(multiple != 0) end -= end % multiple;
    }

    return {Mc::clamp<int>(start, 0, (int)count), Mc::clamp<int>(end, 0, (int)count)};
}
