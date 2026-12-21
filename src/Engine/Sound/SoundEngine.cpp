// Copyright (c) 2014, PG, All rights reserved.
#include "SoundEngine.h"

#include "BassBackend.h"
#include "SoLoudBackend.h"
#include "Sound.h"
#include "SoundBackend.h"

#include "App.h"
#include "ContainerRanges.h"
#include "ConVar.h"
#include "Engine.h"
#include "i18n.h"
#include "Logging.h"
#include "MakeDelegateWrapper.h"
#include "ResourceManager.h"
#include "SString.h"
#include "Startup.h"
#include "Thread.h"

#include <cassert>
#include <utility>

namespace {
#if !defined(MCENGINE_FEATURE_BASS) && !defined(MCENGINE_FEATURE_SOLOUD)
#error No sound backend available!
#endif

// null if the library isn't built in or can't be loaded
std::unique_ptr<SoundBackend> makeBackend(SoundEngine::Type type) {
    std::unique_ptr<SoundBackend> backend;
#ifdef MCENGINE_FEATURE_BASS
    if(type == SoundEngine::Type::BASS) backend = std::make_unique<BassBackend>();
#endif
#ifdef MCENGINE_FEATURE_SOLOUD
    if(type == SoundEngine::Type::SOLOUD) backend = std::make_unique<SoLoudBackend>();
#endif
    if(backend && !backend->succeeded()) backend.reset();
    return backend;
}

SoundEngine::Type typeOf(std::string_view engineValue) {
    return SString::strcase_equal(engineValue, "bass") ? SoundEngine::Type::BASS : SoundEngine::Type::SOLOUD;
}

// what the UI calls one of snd_engine's values
std::string engineName(std::string_view engineValue) {
    return Mc::Startup::choiceName(Mc::Startup::soundEngineChoices(), engineValue);
}
}  // namespace

SoundEngine::SoundEngine() {
    // built with both, bass only goes first if asked for
    const Type first =
        Env::cfg(AUD::BASS) && (!Env::cfg(AUD::SOLOUD) || Mc::Startup::get().preferBASS) ? Type::BASS : Type::SOLOUD;
    for(const Type type : {first, first == Type::BASS ? Type::SOLOUD : Type::BASS}) {
        if((this->backend = (this->backends[static_cast<size_t>(type)] = makeBackend(type)).get())) break;
        if(type == first) {
            engine->showMessageError(_("Sound Error"), tformat("Couldn't load {}, see the log for details.",
                                                               type == Type::BASS ? "BASS" : "neoloud"));
        }
    }
}

SoundEngine::SoundEngine(Type type) {
    this->backend = (this->backends[static_cast<size_t>(type)] = makeBackend(type)).get();
}

SoundEngine::~SoundEngine() {
    assert(this->sounds.empty() && "a Sound outlived the sound engine that made it");
    assert(Mc::ranges::all_of(this->deviceChangeListeners, &DeviceChangeListenerEntry::detached) &&
           "a device change listener's Registration outlived the sound engine");

    if(this->bStarted) {
        this->hookBackendConVars(*this->backend, false);
        cv::snd_engine.removeCallback();
        cv::cmd::snd_restart.removeCallback();
        cv::snd_output_device.removeCallback();
        cv::snd_freq.removeChangeCallback();
        cv::asio_buffer_size.removeChangeCallback();
    }
}

Sound *SoundEngine::createSound(std::string filepath, bool stream, bool overlayable, bool loop) {
    assert(McThread::is_main_thread() && "sounds are made on the main thread");
    auto *snd = new Sound(*this, std::move(filepath), stream, overlayable, loop);
    this->sounds.push_back(snd);
    return snd;
}

void SoundEngine::forget(Sound *snd) {
    assert(McThread::is_main_thread() && "sounds are destroyed on the main thread");
    std::erase(this->sounds, snd);
}

void SoundEngine::start() {
    if(!this->bStarted) {
        this->bStarted = true;
        cv::snd_engine.setCallback(SA::MakeDelegate<&SoundEngine::onEngineChange>(this));
        cv::cmd::snd_restart.setCallback(SA::MakeDelegate<&SoundEngine::restart>(this));
        cv::snd_output_device.setCallback(SA::MakeDelegate<&SoundEngine::onOutputDeviceChange>(this));
        cv::snd_freq.setCallback(SA::MakeDelegate<&SoundEngine::onRestartConVarChange>(this));
        cv::asio_buffer_size.setCallback(SA::MakeDelegate<&SoundEngine::onAsioBufferSizeChange>(this));
        this->hookBackendConVars(*this->backend, true);
    }
    this->restart();
}

void SoundEngine::restart() { this->reopen(this->getType(), false); }

void SoundEngine::hookBackendConVars(const SoundBackend &of, bool hook) {
    for(ConVar *cvar : of.getRestartConVars()) {
        if(hook) {
            cvar->setCallback(SA::MakeDelegate<&SoundEngine::onRestartConVarChange>(this));
        } else {
            cvar->removeChangeCallback();
        }
    }
}

std::vector<Resource *> SoundEngine::unloadSounds() {
    std::vector<Resource *> toReload;
    for(Sound *snd : this->sounds) {
        const bool loading = resourceManager && resourceManager->isLoadingResource(snd);
        // (an interrupted load is one of a sound that is being destroyed)
        if(loading ? !snd->isInterrupted() : snd->isAsyncReady()) toReload.push_back(snd);
        if(loading) {
            snd->interruptLoad();
            resourceManager->waitForResource(snd);
        }
        snd->release();
    }
    return toReload;
}

bool SoundEngine::openOutput(bool keepDriverSettings) {
    this->backend->enumerateDevices();

    const OUTPUT_DEVICE previous = this->backend->getCurrentDevice();
    const OUTPUT_DEVICE wanted = this->backend->getWantedDevice();
    bool opened = this->backend->open(wanted, keepDriverSettings);
    if(!opened && previous.name != wanted.name) {
        // (the device list is new, the previous device is found again by its name)
        const auto &devices = this->backend->getOutputDevices();
        if(const auto it = Mc::ranges::find(devices, previous.name, &OUTPUT_DEVICE::name); it != devices.end()) {
            opened = this->backend->open(*it, false);
        }
    }

    if(opened) {
        cv::snd_output_device.setValue(this->backend->getCurrentDevice().name, false);
        this->backend->setMasterVolume(this->fMasterVolume);
    }
    return opened;
}

// TODO: This is blocking main thread, can freeze for a long time on some sound cards
void SoundEngine::reopen(Type type, bool keepDriverSettings) {
    assert(McThread::is_main_thread() && "the output changes on the main thread");
    this->notifyDeviceChange(DeviceChange::BEFORE);

    // the sources go before what they were made with: the output (BASS's streams are freed with it) or the library
    const std::vector<Resource *> toReload = this->unloadSounds();

    if(type == this->backend->getType()) {
        this->openOutput(keepDriverSettings);
    } else {
        // (the previous one takes over again if the next one can't open anything)
        SoundBackend *previous = std::exchange(this->backend, nullptr);
        previous->close();
        auto &next = this->backends[static_cast<size_t>(type)];
        if(!next) next = makeBackend(type);
        this->backend = next.get();
        if(this->backend && this->openOutput(false)) {
            if(this->bStarted) {
                this->hookBackendConVars(*previous, false);
                this->hookBackendConVars(*this->backend, true);
            }
            debugLog("SoundEngine: switched from {} to {}", previous->getEngineValue(), this->getEngineValue());
        } else {
            const std::string failed = cv::snd_engine.getString();
            debugLog("SoundEngine: couldn't switch to {}, staying with {}", failed, previous->getEngineValue());
            app->showNotification(
                {tformat("Couldn't switch the audio engine to {}.", engineName(failed)), NotificationPreset::ERROR});
            this->backend = previous;
            cv::snd_engine.setValue(this->backend->getEngineValue(), false);
            cv::snd_output_device.setValue(this->backend->getCurrentDevice().name, false);
            this->openOutput(false);
        }
    }

    if(!toReload.empty() && resourceManager) resourceManager->reloadResources(toReload, true);
    this->notifyDeviceChange(DeviceChange::AFTER);
}

void SoundEngine::onEngineChange(std::string_view value) {
    const std::string_view running = this->getEngineValue();
    if(SString::strcase_equal(value, running)) return;

    // the device last used with the engine that runs next, rather than one that happens to share a name with this one's
    const auto remembered = [this](std::string_view engineValue) {
        return Mc::ranges::find_if(this->lastDevices, [engineValue](const auto &entry) {
            return SString::strcase_equal(entry.first, engineValue);
        });
    };
    if(const auto it = remembered(running); it != this->lastDevices.end()) {
        it->second = cv::snd_output_device.getString();
    } else {
        this->lastDevices.emplace_back(running, cv::snd_output_device.getString());
    }
    if(const auto it = remembered(value); it != this->lastDevices.end()) {
        cv::snd_output_device.setValue(it->second, false);
    }

    this->reopen(typeOf(value), false);
}

void SoundEngine::onOutputDeviceChange(std::string_view name) {
    // (the name of the default device can change with the output, which lands here too)
    if(name == this->getOutputDeviceName()) return;
    const auto &devices = this->backend->getOutputDevices();
    if(const auto it = Mc::ranges::find(devices, name, &OUTPUT_DEVICE::name); it != devices.end()) {
        this->setOutputDevice(*it);
    } else {
        // (a partial match or the default one)
        this->restart();
    }
}

void SoundEngine::onRestartConVarChange(std::string_view oldValue, std::string_view newValue) {
    if(oldValue != newValue) this->restart();
}

void SoundEngine::onAsioBufferSizeChange(std::string_view oldValue, std::string_view newValue) {
    if(oldValue != newValue && this->isASIO()) this->restart();
}

void SoundEngine::update() {
    if(!this->bStarted || !this->backend->isDeviceLost()) return;

    // the driver asked to be reopened (buffer size/sample rate changed in its control panel) or the device went away
    // (unplugged, disabled); reopen it at most once a second, and give up on it if that keeps happening
    const double now = engine->getTime();
    if(now - this->fLastDeviceLostRestart < 1.0) return;
    if(now - this->fLastDeviceLostRestart > 10.0) this->iDeviceLostRestarts = 0;
    this->fLastDeviceLostRestart = now;

    if(++this->iDeviceLostRestarts > 3) {
        debugLog("SoundEngine: output device \"{}\" keeps getting lost, falling back to the default device",
                 this->getOutputDeviceName());
        this->iDeviceLostRestarts = 0;
        cv::snd_output_device.setValue(this->backend->getDefaultDevice().name, false);
        this->restart();
    } else {
        debugLog("SoundEngine: output device \"{}\" was lost, reopening it", this->getOutputDeviceName());
        // an asio driver that changed its own settings is reopened with those, not with what the cvars asked for
        this->reopen(this->getType(), true);
    }
}

void SoundEngine::shutdown() { this->backend->close(); }

void SoundEngine::onFocusGained() { this->backend->onFocusGained(); }

void SoundEngine::onFocusLost() { this->backend->onFocusLost(); }

bool SoundEngine::play(Sound *snd, f32 pan, f32 pitch, f32 playVolume, bool startPaused) {
    if(!this->isReady() || snd == nullptr || !snd->isReady()) return false;
    assert(&snd->owner == this && "a Sound plays through the sound engine that made it");

    // overlayable sounds start one voice per frame at most
    const f64 now = engine->getTime();
    if(!startPaused && snd->isOverlayable() && cv::snd_restrict_play_frame.getBool() && snd->fLastPlayTime == now) {
        logIfCV(debug_snd, "{} was already played this frame", snd->getName());
        return false;
    }

    if(!snd->source->play(Mc::clamp<f32>(pan, -1.0f, 1.0f), pitch, playVolume, startPaused)) return false;
    if(!startPaused) snd->fLastPlayTime = now;
    return true;
}

void SoundEngine::pause(Sound *snd) {
    if(!this->isReady() || snd == nullptr || !snd->isReady()) return;
    snd->source->pause();
    snd->fLastPlayTime = 0.0;
}

void SoundEngine::stop(Sound *snd) {
    if(!this->isReady() || snd == nullptr || !snd->isReady()) return;
    snd->source->stop();
    snd->fLastPlayTime = 0.0;
}

bool SoundEngine::isReady() const { return this->backend->isReady(); }

bool SoundEngine::isASIO() const {
    const OutputDriver driver = this->getOutputDriverType();
    return driver == OutputDriver::BASS_ASIO || driver == OutputDriver::SOLOUD_ASIO;
}

std::optional<SoundEngine::OutputBufferLimits> SoundEngine::getOutputBufferLimits() const {
    return this->backend->getOutputBufferLimits();
}

std::optional<unsigned int> SoundEngine::getOutputLatency() const { return this->backend->getOutputLatency(); }

void SoundEngine::openDeviceControlPanel() { this->backend->openDeviceControlPanel(); }

void SoundEngine::setOutputDevice(const OUTPUT_DEVICE &device) {
    // (by name: several ids can be the same device, e.g. the default one)
    if(this->isReady() && device.name == this->getOutputDeviceName()) {
        debugLog("\"{:s}\" already is the current device.", device.name);
        return;
    }

    if(this->isReady() && this->backend->setDeviceInPlace(device)) {
        cv::snd_output_device.setValue(this->backend->getCurrentDevice().name, false);
        return;
    }

    // (the last use of `device`, which can be an entry of the device list the reopen replaces)
    cv::snd_output_device.setValue(device.name, false);
    this->restart();
}

void SoundEngine::setMasterVolume(float volume) {
    this->fMasterVolume = Mc::clamp<float>(volume, 0.0f, 1.0f);
    this->backend->setMasterVolume(this->fMasterVolume);
}

SoundEngine::OUTPUT_DEVICE SoundEngine::getDefaultDevice() const { return this->backend->getDefaultDevice(); }

std::vector<SoundEngine::OUTPUT_DEVICE> SoundEngine::getOutputDevices() const {
    std::vector<OUTPUT_DEVICE> outputDevices;
    for(const auto &outputDevice : this->backend->getOutputDevices()) {
        if(outputDevice.enabled) outputDevices.push_back(outputDevice);
    }
    return outputDevices;
}

std::string_view SoundEngine::getOutputDeviceName() const { return this->backend->getCurrentDevice().name; }

SoundEngine::OutputDriver SoundEngine::getOutputDriverType() const { return this->backend->getCurrentDevice().driver; }

SoundEngine::Type SoundEngine::getType() const { return this->backend->getType(); }

std::string_view SoundEngine::getEngineValue() const { return this->backend->getEngineValue(); }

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
