// Copyright (c) 2026, WH, All rights reserved.
#include "config.h"

#ifdef MCENGINE_PLATFORM_MACOS
#include "MacOS.h"

#include <CoreFoundation/CoreFoundation.h>

namespace Mc::MacOS {

void startAsUIElement() {
    // the kind of process is read from the bundle's Info.plist once, when the process checks in with LaunchServices.
    // changed afterwards (setActivationPolicy, TransformProcessType), it's a regular app with a dock icon until then.
    // the bundle hands its Info.plist out as an immutable dictionary, but it's mutable (CFBundle adds its own keys to
    // it), and this is the only way to be a UI element from the start without one in the Info.plist on disk
    const CFDictionaryRef info = CFBundleGetInfoDictionary(CFBundleGetMainBundle());
    if(info) CFDictionarySetValue(const_cast<CFMutableDictionaryRef>(info), CFSTR("LSUIElement"), kCFBooleanTrue);
}

}  // namespace Mc::MacOS
#endif
