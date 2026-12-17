// Copyright (c) 2017, PG, All rights reserved.
#include "OpenGLVertexArrayObject.h"

#if defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32)

#include "OpenGLHeaders.h"
#include "OpenGLInterface.h"

#include "Engine.h"
#include "Logging.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace {
// re-uploads the elements at these sorted indices, one call per run of consecutive ones
template <typename T>
void uploadPartial(unsigned int buffer, std::vector<int> &indices, const std::vector<T> &data) {
    if(indices.empty()) return;

    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    for(size_t i = 0; i < indices.size(); i++) {
        const int offsetIndex = indices[i];

        // group by continuous chunks to reduce calls
        int numContinuousIndices = 1;
        while((i + 1) < indices.size() && (indices[i + 1] - indices[i]) == 1) {
            numContinuousIndices++;
            i++;
        }

        glBufferSubData(GL_ARRAY_BUFFER, sizeof(T) * offsetIndex, sizeof(T) * numContinuousIndices,
                        &(data[offsetIndex]));
    }
    indices.clear();
}
}  // namespace

OpenGLVertexArrayObject::OpenGLVertexArrayObject(DrawPrimitive primitive, DrawUsageType usage, bool keepInSystemMemory)
    : VertexArrayObject(primitive, usage, keepInSystemMemory) {}

void OpenGLVertexArrayObject::init() {
    if(!(this->isAsyncReady()) || this->vertices.size() < 2) return;

    unsigned int &vertexBuffer = this->buffers[OpenGLInterface::POSITION];

    // handle partial reloads
    if(this->isReady()) {
        uploadPartial(vertexBuffer, this->partialUpdateVertexIndices, this->vertices);
        uploadPartial(this->buffers[OpenGLInterface::COLOR], this->partialUpdateColorIndices, this->colors);
    }

    if(vertexBuffer != 0 && (!this->bKeepInSystemMemory || this->isReady()))
        return;  // only fully load if we are not already loaded

    // handle full loads

    // es has no quads: each one is drawn as two triangles through the shared index buffer of this pattern, so the
    // vertices stay as they are (partial updates included)
    static constexpr std::array<u16, 6> QUAD_TRIANGLES{0, 1, 2, 0, 2, 3};
    const bool quadsAsTriangles = Env::cfg(REND::GLES32) && this->primitive == DrawPrimitive::QUADS;
    if(quadsAsTriangles || !this->blockIndices.empty()) {
        const auto pattern = quadsAsTriangles ? std::span<const u16>{QUAD_TRIANGLES} : this->blockIndices;
        const u16 blockSize = quadsAsTriangles ? 4 : this->blockSize;
        this->iBlockIndexBuffer = static_cast<OpenGLInterface *>(g)->reserveBlockIndices(
            pattern, blockSize, (u32)this->vertices.size() / blockSize);
        if(this->iBlockIndexBuffer == 0) return;
    }

    // the buffers are read for every vertex drawn, so data that doesn't cover them gets what the other backends draw:
    // the last color repeated, no texcoords
    if(!this->colors.empty() && this->colors.size() < this->vertices.size()) {
        const Color last = this->colors.back();
        this->colors.resize(this->vertices.size(), last);
    }
    if(this->texcoords.size() != this->vertices.size()) this->texcoords.clear();

    // build and fill the buffers of the inputs this vao has data for
    const auto createBuffer = [usage = usageToGL(this->usage)](unsigned int &buffer, const auto &data) {
        if(data.empty()) return;
        glGenBuffers(1, &buffer);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glBufferData(GL_ARRAY_BUFFER, sizeof(data[0]) * data.size(), data.data(), usage);
    };
    createBuffer(vertexBuffer, this->vertices);
    createBuffer(this->buffers[OpenGLInterface::COLOR], this->colors);
    createBuffer(this->buffers[OpenGLInterface::TEXCOORD], this->texcoords);

    // free memory
    if(!this->bKeepInSystemMemory) this->clear();

    this->setReady(true);
}

void OpenGLVertexArrayObject::initAsync() { this->setAsyncReady(true); }

void OpenGLVertexArrayObject::destroy() {
    VertexArrayObject::destroy();

    for(unsigned int &buffer : this->buffers) {
        if(buffer != 0) glDeleteBuffers(1, &buffer);
        buffer = 0;
    }
    this->iBlockIndexBuffer = 0;
}

void OpenGLVertexArrayObject::draw() {
    if(!this->isReady()) {
        debugLog("WARNING: called, but was not ready!");
        return;
    }

    // es draws quads through indices laid out like convertToTriangles() output (fans are native)
    const bool quadsAsTriangles = Env::cfg(REND::GLES32) && this->primitive == DrawPrimitive::QUADS;
    const auto [start, end] = quadsAsTriangles
                                  ? VertexArrayObject::convertedRange(this->primitive, this->getDrawRange())
                                  : this->getDrawRange();

    if(start >= end) return;

    if(this->iBlockIndexBuffer == 0) {
        glDrawArrays(primitiveToGL(this->primitive), start, end - start);
        return;
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, this->iBlockIndexBuffer);
    glDrawElements(GL_TRIANGLES, end - start, GL_UNSIGNED_INT, (const void *)((uintptr_t)start * sizeof(u32)));
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

#endif
