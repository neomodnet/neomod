#pragma once
// Copyright (c) 2026, WH, All rights reserved.
#include "types.h"

#include <string>

// where set folders live: the maps/ drop-zone, or the osu!stable songs folder (loaded raw when osu!.db isn't its source)
enum class MapRoot : u8 { Neomod, Peppy };

// a difficulty by its place on disk, which names it across database loads (unlike a pointer) and changes of its content
// (unlike its md5)
struct MapLocation {
    MapRoot root{MapRoot::Neomod};
    std::string folder{};  // relative to the root, without a trailing separator
    std::string file{};    // the .osu's name
    bool operator==(const MapLocation &) const = default;
};
