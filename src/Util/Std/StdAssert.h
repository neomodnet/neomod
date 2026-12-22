// Copyright (c) 2026, WH, All rights reserved.
// an assert that stays on in hardened release builds, like the ones in the standard library
#pragma once

#include <cassert>

#if defined(NDEBUG) && defined(_GLIBCXX_ASSERTIONS)
#include <cstdlib>
#define MC_STD_ASSERT(cond__) ((cond__) ? void(0) : std::abort())
#else
#define MC_STD_ASSERT(cond__) assert(cond__)
#endif
