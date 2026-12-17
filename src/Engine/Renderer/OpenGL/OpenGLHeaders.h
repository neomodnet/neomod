#pragma once
// Copyright (c) 2015, PG, All rights reserved.
#ifndef OPENGLHEADERS_H
#define OPENGLHEADERS_H
#include "config.h"
#include "Graphics_fwd.h"

#include <cassert>

#ifndef __EMSCRIPTEN__
#include "glad/glad_gl.h"
#else
#include <GLES3/gl3.h>
#include <GLES3/gl31.h>
#include <GLES3/gl32.h>
#include <GLES3/gl3platform.h>
#endif

#define GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX 0x9047
#define GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX 0x9048
#define GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX 0x9049

#define VBO_FREE_MEMORY_ATI 0x87FB
#define TEXTURE_FREE_MEMORY_ATI 0x87FC
#define RENDERBUFFER_FREE_MEMORY_ATI 0x87FD

[[nodiscard]] constexpr GLenum primitiveToGL(DrawPrimitive primitive) {
    switch(primitive) {
        case DrawPrimitive::LINES:
            return GL_LINES;
        case DrawPrimitive::LINE_STRIP:
            return GL_LINE_STRIP;
        case DrawPrimitive::LINE_LOOP:
            return GL_LINE_LOOP;
        case DrawPrimitive::TRIANGLES:
            return GL_TRIANGLES;
        case DrawPrimitive::TRIANGLE_FAN:
            return GL_TRIANGLE_FAN;
        case DrawPrimitive::TRIANGLE_STRIP:
            return GL_TRIANGLE_STRIP;
        case DrawPrimitive::QUADS:
#ifdef MCENGINE_FEATURE_GLES32
            assert(false && "es has no quads, convert them to triangles first");
            break;
#else
            return GL_QUADS;
#endif
    }
    return GL_TRIANGLES;
}

[[nodiscard]] constexpr GLenum usageToGL(DrawUsageType usage) {
    switch(usage) {
        case DrawUsageType::STATIC:
            return GL_STATIC_DRAW;
        case DrawUsageType::DYNAMIC:
            return GL_DYNAMIC_DRAW;
        case DrawUsageType::STREAM:
            return GL_STREAM_DRAW;
    }
    return GL_STATIC_DRAW;
}

[[nodiscard]] constexpr GLenum compareFuncToGL(DrawCompareFunc compareFunc) {
    switch(compareFunc) {
        case DrawCompareFunc::NEVER:
            return GL_NEVER;
        case DrawCompareFunc::LESS:
            return GL_LESS;
        case DrawCompareFunc::EQUAL:
            return GL_EQUAL;
        case DrawCompareFunc::LESSEQUAL:
            return GL_LEQUAL;
        case DrawCompareFunc::GREATER:
            return GL_GREATER;
        case DrawCompareFunc::NOTEQUAL:
            return GL_NOTEQUAL;
        case DrawCompareFunc::GREATEREQUAL:
            return GL_GEQUAL;
        case DrawCompareFunc::ALWAYS:
            return GL_ALWAYS;
    }
    return GL_ALWAYS;
}

#endif
