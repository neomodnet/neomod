// Copyright (c) 2014, PG, All rights reserved.
#include "SoundBackend.h"

#include "ContainerRanges.h"
#include "ConVar.h"
#include "i18n.h"
#include "Logging.h"
#include "SString.h"

#include "fmt/format.h"

SoundBackend::OUTPUT_DEVICE SoundBackend::noDevice() {
    return {
        .id = 0,
        .enabled = true,
        .isDefault = true,
        .name = _("No sound"),
        .driver = OutputDriver::NONE,
    };
}

std::string SoundBackend::uniqueDeviceName(std::string_view name) const {
    std::string unique{name};
    for(int n = 2; Mc::ranges::contains(this->outputDevices, unique, &OUTPUT_DEVICE::name); n++) {
        unique = fmt::format("{} ({})", name, n);
    }
    return unique;
}

SoundBackend::OUTPUT_DEVICE SoundBackend::getWantedDevice() const {
    const auto &wanted_name = cv::snd_output_device.getString();

    OUTPUT_DEVICE partial_match_fallback;
    bool fallback_found = false;

    for(const auto &device : this->outputDevices) {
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

SoundBackend::OUTPUT_DEVICE SoundBackend::getDefaultDevice() const {
    for(const auto &device : this->outputDevices) {
        if(device.enabled && device.isDefault) {
            return device;
        }
    }

    debugLog("Could not find a working sound device!");
    return noDevice();
}

const std::unordered_map<SOUNDHANDLE, PlaybackParams> &SoundSource::getActiveHandles() {
    // update cache with actual validity from backend
    std::erase_if(this->activeHandleCache,
                  [this](const auto &handleInstance) { return !this->isHandleValid(handleInstance.first); });
    return this->activeHandleCache;
}

void SoundSource::addActiveInstance(SOUNDHANDLE handle, PlaybackParams instance) {
    this->activeHandleCache[handle] = instance;
}

void SoundSource::setBaseVolume(float volume) {
    // propagate the changed volume to the active voice handles
    for(const auto &[handle, instance] : this->getActiveHandles()) {
        this->setHandleVolume(handle, volume * instance.volume);
    }
}
