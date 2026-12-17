#pragma once
// Copyright (c) 2017, PG, All rights reserved.
#ifndef OPENGLVERTEXARRAYOBJECT_H
#define OPENGLVERTEXARRAYOBJECT_H

#include "BaseEnvironment.h"

#if defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32)

#include "VertexArrayObject.h"

#include <array>
#include <span>

class OpenGLVertexArrayObject final : public VertexArrayObject {
    NOCOPY_NOMOVE(OpenGLVertexArrayObject)
   public:
    OpenGLVertexArrayObject(DrawPrimitive primitive = DrawPrimitive{2} /* TRIANGLES */,
                            DrawUsageType usage = DrawUsageType{0} /* STATIC */, bool keepInSystemMemory = false);
    ~OpenGLVertexArrayObject() override { destroy(); }

    // draws from the buffers that OpenGLInterface::drawVAO() points the vertex inputs at
    void draw() override;

    // the buffer of each OpenGLInterface::VertexInput, 0 for the ones this vao has no data for
    [[nodiscard]] std::span<const unsigned int, 3> getBuffers() const { return this->buffers; }

   protected:
    void init() override;
    void initAsync() override;
    void destroy() override;

   private:
    std::array<unsigned int, 3> buffers{};
    unsigned int iBlockIndexBuffer{0};  // from OpenGLInterface::reserveBlockIndices(), with block indices or es quads
};

#endif

#endif
