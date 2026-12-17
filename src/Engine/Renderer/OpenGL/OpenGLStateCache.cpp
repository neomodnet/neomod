// Copyright (c) 2025, WH, All rights reserved.
#include "OpenGLStateCache.h"

#if defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32)

#include "OpenGLHeaders.h"

namespace GLStateCache {
namespace detail {
// init static cache
std::array<int, 4> current_viewport{};
unsigned int current_framebuffer{INT_MAX};
}  // namespace detail
using namespace detail;

void initialize() {
    if(current_framebuffer != INT_MAX) return;

    // one-time initialization of cache from actual GL state
    refresh();
}

void refresh() {
    // only do the expensive query when necessary
    glGetIntegerv(GL_VIEWPORT, current_viewport.data());
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, reinterpret_cast<GLint *>(&current_framebuffer));
}

void bindFramebuffer(unsigned int GLFramebuffer) {
    if(current_framebuffer != GLFramebuffer) {
        current_framebuffer = GLFramebuffer;
        glBindFramebuffer(GL_FRAMEBUFFER, GLFramebuffer);
    }
}

void bindTexture(unsigned int unit, unsigned int texture) {
    if(unit != 0) glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
    if(unit != 0) glActiveTexture(GL_TEXTURE0);
}

void setViewport(const std::array<int, 4> &vp) {
    if(current_viewport != vp) {
        current_viewport = vp;
        glViewport(vp[0], vp[1], vp[2], vp[3]);
    }
}

}  // namespace GLStateCache

#endif
