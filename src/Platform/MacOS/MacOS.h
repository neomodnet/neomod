// Copyright (c) 2026, WH, All rights reserved.
// macOS-only process setup
#pragma once

namespace Mc::MacOS {
// makes the process a UI element (no dock icon, no menu bar) from its start. call it before anything checks in with
// LaunchServices (SDL's video init); a regular app afterwards still needs setActivationPolicy (SDL does that)
void startAsUIElement();
}  // namespace Mc::MacOS
