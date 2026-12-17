//================ Copyright (c) 2026, WH, All rights reserved. =================//
//
// Purpose:		SDL_gpu baking support for vao
//
// $NoKeywords: $sdlgpuvao
//===============================================================================//
#include "config.h"

#ifdef MCENGINE_FEATURE_SDLGPU

#include <SDL3/SDL_gpu.h>

#include "SDLGPUVertexArrayObject.h"
#include "SDLGPUInterface.h"

#include "Algorithms.h"
#include "ContainerRanges.h"
#include "Logging.h"

#include <cstring>
#include <span>

SDLGPUVertexArrayObject::SDLGPUVertexArrayObject(SDLGPUInterface *gpu, SDL_GPUDevice *device, DrawPrimitive primitive,
                                                 DrawUsageType usage, bool keepInSystemMemory)
    : VertexArrayObject(primitive, usage, keepInSystemMemory),
      m_gpu(gpu),
      m_device(device),
      m_blockIndices(SDLGPUInterface::NO_BLOCK_INDICES),
      m_convertedPrimitive(primitive) {}
SDLGPUVertexArrayObject::~SDLGPUVertexArrayObject() { destroy(); }

void SDLGPUVertexArrayObject::init() {
    if(!m_gpu || !m_device || !this->isAsyncReady() || this->vertices.size() < 2) return;

    // if already ready, only push the modified regions back to the gpu
    if(this->isReady()) {
        uploadPartialUpdates();
        return;
    }

    if(m_vertexBuffer != nullptr && !this->bKeepInSystemMemory) return;

    // convert primitives (quads/fans → triangles) and set up source data spans.
    // for TRIANGLES, this avoids copying into intermediate vectors
    // entirely, and for !keepInSystemMemory, interleaves directly into the mapped transfer buffer.
    std::vector<vec3> convVertices;
    std::vector<vec2> convTexcoords;
    std::vector<Color> convColors;

    m_convertedPrimitive = VertexArrayObject::convertToTriangles(this->primitive, this->vertices, this->texcoords,
                                                                 this->colors, convVertices, convTexcoords, convColors);
    const bool converted = m_convertedPrimitive != this->primitive;

    // interleave() clamps the color index, so a short color array is fine as-is
    const std::span<const vec3> srcVerts = converted ? convVertices : std::span<const vec3>{this->vertices};
    const std::span<const vec2> srcTCs = converted ? convTexcoords : std::span<const vec2>{this->texcoords};
    const std::span<const Color> srcColors = converted ? convColors : std::span<const Color>{this->colors};

    const size_t numVerts = srcVerts.size();
    if(numVerts == 0) return;

    const u32 bufSize = static_cast<u32>(sizeof(SDLGPUSimpleVertex) * numVerts);

    // create GPU buffer (a previous bake may have left a smaller one behind)
    if(m_vertexBuffer && m_vertexBufferSize < bufSize) {
        SDL_ReleaseGPUBuffer(m_device, m_vertexBuffer);
        m_vertexBuffer = nullptr;
    }
    if(!m_vertexBuffer) {
        SDL_GPUBufferCreateInfo bufInfo{};
        bufInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bufInfo.size = bufSize;

        m_vertexBuffer = SDL_CreateGPUBuffer(m_device, &bufInfo);
        if(!m_vertexBuffer) {
            debugLog("SDLGPUVertexArrayObject Error: Couldn't CreateGPUBuffer({})", numVerts);
            return;
        }
        m_vertexBufferSize = bufSize;
    }
    if(!this->blockIndices.empty()) {
        m_blockIndices =
            m_gpu->reserveBlockIndices(this->blockIndices, this->blockSize, (u32)numVerts / this->blockSize);
        if(m_blockIndices == SDLGPUInterface::NO_BLOCK_INDICES) return;
    }

    // interleave source data into SDLGPUSimpleVertex layout
    const bool hasColors = !srcColors.empty();
    const bool hasTCs = (srcTCs.size() == numVerts);
    const size_t maxColorIdx = hasColors ? srcColors.size() - 1 : 0;

    auto interleave = [&](SDLGPUSimpleVertex *dst) {
        if(hasColors && hasTCs) {
            for(size_t i = 0; i < numVerts; i++) {
                dst[i].pos = srcVerts[i];
                dst[i].col = srcColors[Mc::min(i, maxColorIdx)];
                dst[i].tex = srcTCs[i];
            }
        } else if(hasColors) {
            for(size_t i = 0; i < numVerts; i++) {
                dst[i].pos = srcVerts[i];
                dst[i].col = srcColors[Mc::min(i, maxColorIdx)];
                dst[i].tex = vec2(0.f, 0.f);
            }
        } else if(hasTCs) {
            for(size_t i = 0; i < numVerts; i++) {
                dst[i].pos = srcVerts[i];
                dst[i].col = Colors::WHITE;
                dst[i].tex = srcTCs[i];
            }
        } else {
            for(size_t i = 0; i < numVerts; i++) {
                dst[i].pos = srcVerts[i];
                dst[i].col = Colors::WHITE;
                dst[i].tex = vec2(0.f, 0.f);
            }
        }
    };

    if(this->bKeepInSystemMemory) {
        m_convertedVertices.resize(numVerts);
        interleave(m_convertedVertices.data());
        m_gpu->uploadToBuffer(m_vertexBuffer, 0, bufSize, /*cycle=*/true,
                              [&](void *dst) { std::memcpy(dst, m_convertedVertices.data(), bufSize); });
    } else {
        m_gpu->uploadToBuffer(m_vertexBuffer, 0, bufSize, /*cycle=*/false,
                              [&](void *dst) { interleave(static_cast<SDLGPUSimpleVertex *>(dst)); });
    }

    // free system memory
    if(!this->bKeepInSystemMemory) {
        this->clear();
        m_convertedVertices.clear();
        m_convertedVertices.shrink_to_fit();
    } else {
        // anything set before the first bake is already part of the upload above
        this->partialUpdateVertexIndices.clear();
        this->partialUpdateColorIndices.clear();
    }

    this->setReady(true);
}

void SDLGPUVertexArrayObject::uploadPartialUpdates() {
    const u32 numConv = static_cast<u32>(m_convertedVertices.size());
    if(numConv < 1 || !m_vertexBuffer) {
        this->partialUpdateVertexIndices.clear();
        this->partialUpdateColorIndices.clear();
        return;
    }

    this->takeConvertedUpdates(numConv, m_dirtyIndices);
    if(m_dirtyIndices.empty()) return;

    const size_t maxColorIdx = this->colors.empty() ? 0 : this->colors.size() - 1;
    for(const u32 convIdx : m_dirtyIndices) {
        const u32 srcIdx = VertexArrayObject::convertedSource(this->primitive, convIdx);
        if(srcIdx < this->vertices.size()) m_convertedVertices[convIdx].pos = this->vertices[srcIdx];
        if(!this->colors.empty()) m_convertedVertices[convIdx].col = this->colors[Mc::min<size_t>(srcIdx, maxColorIdx)];
    }

    // bridging a small gap drags a few untouched vertices along with the run, which is far cheaper
    // than the extra copy command it saves
    static constexpr u32 RUN_MERGE_GAP = 8;
    // past this many scattered runs a single full upload wins
    static constexpr size_t MAX_RUNS = 32;

    m_dirtyRuns.clear();
    u32 numDirtyVerts = 0;
    for(const u32 convIdx : m_dirtyIndices) {
        if(!m_dirtyRuns.empty() && convIdx <= m_dirtyRuns.back().end + RUN_MERGE_GAP) {
            numDirtyVerts += (convIdx + 1) - m_dirtyRuns.back().end;
            m_dirtyRuns.back().end = convIdx + 1;
        } else {
            m_dirtyRuns.push_back({.start = convIdx, .end = convIdx + 1});
            numDirtyVerts++;
        }
    }

    constexpr u32 stride = sizeof(SDLGPUSimpleVertex);
    if((m_dirtyRuns.size() > MAX_RUNS) || (numDirtyVerts * 2 >= numConv)) {
        m_gpu->uploadToBuffer(m_vertexBuffer, 0, numConv * stride, /*cycle=*/true,
                              [&](void *dst) { std::memcpy(dst, m_convertedVertices.data(), numConv * stride); });
        return;
    }
    for(const auto &run : m_dirtyRuns) {
        const u32 runBytes = (run.end - run.start) * stride;
        // NOTE: must not cycle here, that hands us a fresh allocation and discards everything outside of the run
        m_gpu->uploadToBuffer(m_vertexBuffer, run.start * stride, runBytes, /*cycle=*/false,
                              [&](void *dst) { std::memcpy(dst, &m_convertedVertices[run.start], runBytes); });
    }
}

void SDLGPUVertexArrayObject::initAsync() { this->setAsyncReady(true); }

void SDLGPUVertexArrayObject::destroy() {
    VertexArrayObject::destroy();

    if(m_vertexBuffer) {
        SDL_ReleaseGPUBuffer(m_device, m_vertexBuffer);
        m_vertexBuffer = nullptr;
    }
    m_vertexBufferSize = 0;
    m_blockIndices = SDLGPUInterface::NO_BLOCK_INDICES;

    m_convertedVertices.clear();
    m_dirtyIndices.clear();
    m_dirtyRuns.clear();
}

void SDLGPUVertexArrayObject::draw() {
    if(unlikely(!m_gpu || !m_device || !this->isReady())) return;

    const auto [start, end] = VertexArrayObject::convertedRange(this->primitive, this->getDrawRange());

    if(start >= end) return;

    m_gpu->recordBakedDraw(m_vertexBuffer, (u32)start, (u32)(end - start), m_convertedPrimitive, m_blockIndices,
                           this->hasTexcoords(), this->hasColors());
}

#endif
