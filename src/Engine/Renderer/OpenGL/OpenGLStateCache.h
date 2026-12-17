#pragma once
// Copyright (c) 2025, WH, All rights reserved.
#ifndef OPENGLSTATECACHE_H
#define OPENGLSTATECACHE_H

#include "BaseEnvironment.h"

#if defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32)
#include <array>
#include <climits>

namespace GLStateCache {
namespace detail {
// cache
extern std::array<int, 4> current_viewport;
extern unsigned int current_framebuffer;
}  // namespace detail

// framebuffer state
void bindFramebuffer(unsigned int framebuffer);

// binds a 2d texture to the unit. unit 0 stays the active one in between, so everything else binds and uploads on it
void bindTexture(unsigned int unit, unsigned int texture);
[[nodiscard]] inline unsigned int getCurrentFramebuffer() { return detail::current_framebuffer; }

// viewport state
void setViewport(const std::array<int, 4> &vp);
[[nodiscard]] inline const std::array<int, 4> &getCurrentViewport() { return detail::current_viewport; }

inline void setViewport(int x, int y, int width, int height) { return setViewport({x, y, width, height}); };

// initialize cache with actual GL states (once at startup)
void initialize();

// force a refresh of cached states from actual GL state (expensive, avoid)
void refresh();
};  // namespace GLStateCache

#endif

#endif
