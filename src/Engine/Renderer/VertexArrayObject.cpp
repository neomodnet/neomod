// Copyright (c) 2016, PG, All rights reserved.
#include "VertexArrayObject.h"

#include "ContainerRanges.h"
#include "Algorithms.h"
#include "Thread.h"
#include "noinclude.h"

#include <array>
#include <cassert>
#include <initializer_list>
#include <utility>
#include <vector>

static_assert(DrawUsageType::STATIC == DrawUsageType{0});
static_assert(DrawPrimitive::TRIANGLES == DrawPrimitive{2});

namespace {
// calls fn(index) for every vertex of the convertToTriangles() output that copies source vertex srcIdx
template <typename F>
void forEachConvertedSlot(DrawPrimitive primitive, u32 srcIdx, u32 numSrcVerts, u32 numConvVerts, const F &fn) {
    if(srcIdx >= numSrcVerts) return;

    switch(primitive) {
        case DrawPrimitive::QUADS: {
            // corners 0 and 2 are in both triangles
            const u32 base = (srcIdx / 4) * 6;
            switch(srcIdx % 4) {
                case 0:
                    fn(base + 0);
                    fn(base + 3);
                    break;
                case 1:
                    fn(base + 1);
                    break;
                case 2:
                    fn(base + 2);
                    fn(base + 4);
                    break;
                default:
                    fn(base + 5);
                    break;
            }
            break;
        }
        case DrawPrimitive::TRIANGLE_FAN:
            // the hub is in every triangle, the other vertices in the two next to them
            if(srcIdx == 0) {
                for(u32 i = 0; i < numConvVerts; i += 3) fn(i);
            } else {
                if(srcIdx >= 2) fn((srcIdx - 2) * 3 + 1);
                if(srcIdx + 1 < numSrcVerts) fn((srcIdx - 1) * 3 + 2);
            }
            break;
        default:
            fn(srcIdx);
            break;
    }
}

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

DrawPrimitive VertexArrayObject::convertToTriangles(DrawPrimitive primitive, std::span<const vec3> vertices,
                                                    std::span<const vec2> texcoords, std::span<const Color> colors,
                                                    std::vector<vec3> &outVertices, std::vector<vec2> &outTexcoords,
                                                    std::vector<Color> &outColors) {
    outVertices.clear();
    outTexcoords.clear();
    outColors.clear();

    // partial texcoords can't follow the vertices around, so they are dropped entirely.
    // missing colors repeat the last one
    const bool hasTexcoords = texcoords.size() >= vertices.size();
    const size_t maxColorIdx = colors.empty() ? 0 : colors.size() - 1;
    const auto emit = [&](size_t i) {
        outVertices.push_back(vertices[i]);
        if(hasTexcoords) outTexcoords.push_back(texcoords[i]);
        if(!colors.empty()) outColors.push_back(colors[Mc::min(i, maxColorIdx)]);
    };

    switch(primitive) {
        case DrawPrimitive::QUADS: {
            // a trailing partial quad is dropped
            const size_t numQuadVerts = vertices.size() / 4 * 4;
            outVertices.reserve(numQuadVerts / 4 * 6);
            for(size_t i = 0; i < numQuadVerts; i += 4) {
                for(const size_t corner : {0, 1, 2, 0, 2, 3}) emit(i + corner);
            }
            return DrawPrimitive::TRIANGLES;
        }
        case DrawPrimitive::TRIANGLE_FAN:
            // hub, rim i, rim i - 1
            if(vertices.size() > 2) outVertices.reserve((vertices.size() - 2) * 3);
            for(size_t i = 2; i < vertices.size(); i++) {
                emit(0);
                emit(i);
                emit(i - 1);
            }
            return DrawPrimitive::TRIANGLES;
        default:
            return primitive;
    }
}

std::pair<int, int> VertexArrayObject::convertedRange(DrawPrimitive primitive, std::pair<int, int> range) noexcept {
    const auto [start, end] = range;
    switch(primitive) {
        case DrawPrimitive::QUADS:
            // 6 per quad
            return {(start + 3) / 4 * 6, end / 4 * 6};
        case DrawPrimitive::TRIANGLE_FAN:
            // 3 per triangle, triangle i - 2 spans rim vertices i - 1 and i
            return {Mc::max(start - 1, 0) * 3, Mc::max(end - 2, 0) * 3};
        default:
            return range;
    }
}

u32 VertexArrayObject::convertedSource(DrawPrimitive primitive, u32 index) noexcept {
    switch(primitive) {
        case DrawPrimitive::QUADS: {
            static constexpr std::array<u32, 6> corners{0, 1, 2, 0, 2, 3};
            return index / 6 * 4 + corners[index % 6];
        }
        case DrawPrimitive::TRIANGLE_FAN: {
            // triangle t is the hub, rim vertex t + 2, rim vertex t + 1
            const u32 triangle = index / 3;
            return index % 3 == 0 ? 0 : index % 3 == 1 ? triangle + 2 : triangle + 1;
        }
        default:
            return index;
    }
}

void VertexArrayObject::takeConvertedUpdates(u32 numConverted, std::vector<u32> &dirty) {
    dirty.clear();

    // the baked output is authoritative for how many source vertices made it in: the source arrays may have grown
    // since, or end in a partial quad
    u32 numBakedSrc = numConverted;
    if(this->primitive == DrawPrimitive::QUADS)
        numBakedSrc = numConverted / 6 * 4;
    else if(this->primitive == DrawPrimitive::TRIANGLE_FAN)
        numBakedSrc = numConverted / 3 + 2;

    const auto addSlots = [&](u32 srcIdx) {
        forEachConvertedSlot(this->primitive, srcIdx, numBakedSrc, numConverted,
                             [&](u32 index) { dirty.push_back(index); });
    };
    for(const int index : this->partialUpdateVertexIndices) addSlots((u32)index);
    if(!this->colors.empty()) {
        const auto lastColor = (u32)this->colors.size() - 1;
        for(const int index : this->partialUpdateColorIndices) {
            if((u32)index > lastColor) continue;
            // baking repeats the last color for the vertices after it
            const u32 end = (u32)index == lastColor ? numBakedSrc : (u32)index + 1;
            for(u32 srcIdx = index; srcIdx < end; srcIdx++) addSlots(srcIdx);
        }
    }
    this->partialUpdateVertexIndices.clear();
    this->partialUpdateColorIndices.clear();

    Mc::ranges::sort(dirty);
    dirty.erase(Mc::ranges::unique(dirty), dirty.end());
}

void VertexArrayObject::setDrawRange(int fromIndex, int toIndex) noexcept {
    this->iDrawRangeFromIndex = fromIndex;
    this->iDrawRangeToIndex = toIndex;
}

std::span<const vec3> VertexArrayObject::getVertices() const noexcept { return this->vertices; }

std::span<const vec2> VertexArrayObject::getTexcoords() const noexcept { return this->texcoords; }

std::span<const vec3> VertexArrayObject::getNormals() const noexcept { return this->normals; }

std::span<const Color> VertexArrayObject::getColors() const noexcept { return this->colors; }

void VertexArrayObject::reserve(size_t vertexCount) noexcept {
    this->vertices.reserve(vertexCount);
    this->texcoords.reserve(vertexCount);
}

std::pair<int, int> VertexArrayObject::getDrawRange() const noexcept {
    const auto count = this->blockIndices.empty()
                           ? this->iNumVertices
                           : this->iNumVertices / this->blockSize * (unsigned int)this->blockIndices.size();

    const int start = this->iDrawRangeFromIndex < 0 ? 0 : this->iDrawRangeFromIndex;
    const int end = this->iDrawRangeToIndex < 0 ? (int)count : this->iDrawRangeToIndex;

    return {Mc::clamp<int>(start, 0, (int)count), Mc::clamp<int>(end, 0, (int)count)};
}
