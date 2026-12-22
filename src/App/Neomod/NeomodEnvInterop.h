// Copyright (c) 2026, WH, All rights reserved.
#pragma once

#ifndef NEOMODENVINTEROP_H
#define NEOMODENVINTEROP_H

#include "Span.h"

#include <string>
#include <string_view>

// TODO: maybe these should be static members of Osu:: ?
namespace neomod {
// os integrations (global media hotkeys, file associations), set up by the app and undone on its teardown
void setup_system_integrations();
void cleanup_system_integrations();

bool handle_osk(std::string_view osk_path, bool auto_select = true);
// opens files and urls the user asked us to open: beatmaps, replays, skins, databases, links
void handle_open_requests(Mc::span<const std::string> requests);
}  // namespace neomod

#endif
