// Copyright (c) 2026, WH, All rights reserved.
// fmt's formatting functions, or the std ones in builds without fmt (BUILD_TOOLS_ONLY)
#pragma once

#ifdef BUILD_TOOLS_ONLY
#include <format>
#else
#include "fmt/format.h"
#endif

namespace Mc {

// for specializing Mc::formatting::formatter<T>
#ifdef BUILD_TOOLS_ONLY
namespace formatting = ::std;
#else
namespace formatting = ::fmt;
#endif

using formatting::format;
using formatting::format_string;
using formatting::format_to;
using formatting::make_format_args;
using formatting::vformat;

}  // namespace Mc
