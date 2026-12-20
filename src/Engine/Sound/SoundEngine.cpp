// Copyright (c) 2014, PG, All rights reserved.
#include "BassSoundEngine.h"
#include "SString.h"
#include "SoLoudSoundEngine.h"
#include "SoundEngine.h"

#include "ContainerRanges.h"
#include "Engine.h"
#include "Environment.h"
#include "ConVar.h"
#include "i18n.h"
#include "Logging.h"
#include "Startup.h"
#include "Thread.h"

#include "fmt/format.h"

#include <cassert>

SoundEngine::~SoundEngine() {
    assert(Mc::ranges::all_of(this->deviceChangeListeners, &DeviceChangeListenerEntry::detached) &&
           "a device change listener's Registration outlived the sound engine");
}

Mc::Registration SoundEngine::addDeviceChangeListener(AudioOutputChangedCallback before,
                                                      AudioOutputChangedCallback after) {
    assert(McThread::is_main_thread() && "device change listeners belong to the main thread");
    this->deviceChangeListeners.push_back({.id = ++this->lastDeviceChangeListenerId, .before = before, .after = after});
    return {[](void *self, u64 id, Mc::Registration::End how) {
                static_cast<SoundEngine *>(self)->endDeviceChangeListener(id, how);
            },
            this, this->lastDeviceChangeListenerId};
}

void SoundEngine::endDeviceChangeListener(u64 id, Mc::Registration::End how) {
    assert(McThread::is_main_thread() && "device change listeners belong to the main thread");
    const auto it = Mc::ranges::find(this->deviceChangeListeners, id, &DeviceChangeListenerEntry::id);
    if(it == this->deviceChangeListeners.end()) return;
    if(how == Mc::Registration::End::DETACH) {
        it->detached = true;
    } else {
        this->deviceChangeListeners.erase(it);
    }
}

void SoundEngine::notifyDeviceChange(DeviceChange change) {
    // looked up one at a time and run from a copy, since a listener may end its own registration or another's (the
    // ones added meanwhile wait for the next change)
    const u64 newest = this->lastDeviceChangeListenerId;
    for(u64 after = 0;;) {
        const auto it = Mc::ranges::find_if(this->deviceChangeListeners, [after, newest](const auto &entry) {
            return entry.id > after && entry.id <= newest;
        });
        if(it == this->deviceChangeListeners.end()) break;
        after = it->id;
        if(const AudioOutputChangedCallback callback = change == DeviceChange::BEFORE ? it->before : it->after) {
            callback();
        }
    }
}

SoundEngine *SoundEngine::initialize() {
#if !defined(MCENGINE_FEATURE_BASS) && !defined(MCENGINE_FEATURE_SOLOUD)
#error No sound backend available!
#endif
    SoundEngine *retBackend = nullptr;

    std::vector<SndEngineType> initOrderList;
    if constexpr(Env::cfg(AUD::SOLOUD) && Env::cfg(AUD::BASS)) {
        // built with both backends supported, bass only goes first if asked for
        if(Mc::Startup::get().preferBASS) {
            initOrderList = {SndEngineType::BASS, SndEngineType::SOLOUD};
        } else {
            initOrderList = {SndEngineType::SOLOUD, SndEngineType::BASS};
        }
    } else {
        // just try the one we actually support
        if constexpr(Env::cfg(AUD::SOLOUD)) {
            initOrderList = {SndEngineType::SOLOUD};
        } else {  // must be bass
            initOrderList = {SndEngineType::BASS};
        }
    }

    for(const auto type : initOrderList) {
#ifdef MCENGINE_FEATURE_BASS
        if(type == SndEngineType::BASS) retBackend = new BassSoundEngine();
#endif
#ifdef MCENGINE_FEATURE_SOLOUD
        if(type == SndEngineType::SOLOUD) retBackend = new SoLoudSoundEngine();
#endif
        if(!retBackend || !retBackend->succeeded()) {
            SAFE_DELETE(retBackend);
        } else {  // succeeded
            break;
        }
    }

    return retBackend;
}

std::string SoundEngine::uniqueDeviceName(std::string_view name) const {
    std::string unique{name};
    for(int n = 2; Mc::ranges::contains(this->outputDevices, unique, &OUTPUT_DEVICE::name); n++) {
        unique = fmt::format("{} ({})", name, n);
    }
    return unique;
}

std::vector<SoundEngine::OUTPUT_DEVICE> SoundEngine::getOutputDevices() {
    std::vector<SoundEngine::OUTPUT_DEVICE> outputDevices;

    for(auto &outputDevice : this->outputDevices) {
        if(outputDevice.enabled) {
            outputDevices.push_back(outputDevice);
        }
    }

    return outputDevices;
}

SoundEngine::OUTPUT_DEVICE SoundEngine::getWantedDevice() {
    auto wanted_name = cv::snd_output_device.getString();

    OUTPUT_DEVICE partial_match_fallback;
    bool fallback_found = false;

    for(auto device : this->outputDevices) {
        if(device.enabled && (device.name == wanted_name)) {
            return device;
        } else if(!fallback_found && wanted_name.length() > 2 &&
                  (SString::contains_ncase(wanted_name, device.name) ||
                   SString::contains_ncase(device.name, wanted_name))) {
            // accept the first partial match (both ways) (if any) as a fallback
            fallback_found = true;
            partial_match_fallback = device;
        }
    }

    if(fallback_found) {
        return partial_match_fallback;
    }

    debugLog("Could not find sound device '{:s}', initializing default one instead.", wanted_name);
    return this->getDefaultDevice();
}

SoundEngine::OUTPUT_DEVICE SoundEngine::getDefaultDevice() {
    for(auto device : this->outputDevices) {
        if(device.enabled && device.isDefault) {
            return device;
        }
    }

    debugLog("Could not find a working sound device!");
    return {
        .id = 0,
        .enabled = true,
        .isDefault = true,
        .name = _("No sound"),
        .driver = OutputDriver::NONE,
    };
}
