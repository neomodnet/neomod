// Copyright (c) 2025, WH, All rights reserved.
#include "config.h"
#include "UniquePtr.h"

#ifdef MCENGINE_FEATURE_SOLOUD

#include "SoLoudBackend.h"

#include "Algorithms.h"
#include "ContainerRanges.h"
#include "SString.h"
#include "SoLoudSource.h"
#include "MakeDelegateWrapper.h"

#include "App.h"
#include "ConVar.h"
#include "Logging.h"
#include "i18n.h"
#include "Parsing.h"

#include "Environment.h"

#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "soloud.h"
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_audio.h>

SoLoud::Soloud *soloud{nullptr};

namespace {
constexpr std::array RESTART_CONVARS{&cv::snd_soloud_num_periods, &cv::snd_sanity_simultaneous_limit};
}  // namespace

Mc::span<ConVar *const> SoLoudBackend::getRestartConVars() const { return RESTART_CONVARS; }

Mc::unique_ptr<SoundSource> SoLoudBackend::load(Sound &snd) {
    auto source = Mc::make_unique<SoLoudSource>(snd);
    if(!source->load()) return nullptr;
    return source;
}

unsigned int SoLoudBackend::getResamplerFromCV() {
    unsigned int resampler{SoLoud::Soloud::RESAMPLER_SINC};

    const auto &cvResampler = cv::snd_soloud_resampler.getString();
    if(SString::contains_ncase(cvResampler, "linear")) {
        resampler = SoLoud::Soloud::RESAMPLER_LINEAR;
    } else if(SString::contains_ncase(cvResampler, "catmull")) {
        resampler = SoLoud::Soloud::RESAMPLER_CATMULLROM;
    } else if(SString::contains_ncase(cvResampler, "point")) {
        resampler = SoLoud::Soloud::RESAMPLER_POINT;
    } else {
        cv::snd_soloud_resampler.setValue("sinc", false);
    }

    return resampler;
}

static void soloud_log_cb(const char *message, void * /*userdata*/) {
    const bool printLog = !Environment::getEnvVariable("SOLOUD_DEBUG").empty() || cv::debug_snd.getBool();
    if(printLog) {  // otherwise just throw the message away
        // avoid stray newlines
        size_t end_pos = message ? strlen(message) : 0;
        while(end_pos > 0 && (message[end_pos - 1] == '\r' || message[end_pos - 1] == '\n')) {
            --end_pos;
        }
        logRaw(std::string_view(message, end_pos));
    }
}

SoLoudBackend::SoLoudBackend() {
    // both the same for now
    SoLoud::setStdoutLogFunction(soloud_log_cb, nullptr);
    SoLoud::setStderrLogFunction(soloud_log_cb, nullptr);
    if(!soloud) {
        soloud = new SoLoud::Soloud();
    }

    // initialize num periods convar to == envvar if set
    if(const std::string numPeriodsEnvVar = Environment::getEnvVariable("SOLOUD_MINIAUDIO_PERIODS");
       !numPeriodsEnvVar.empty()) {
        int numPeriods = 0;
        if(Parsing::strto_s(numPeriodsEnvVar, numPeriods); numPeriods > 0 && numPeriods <= 64) {
            cv::snd_soloud_num_periods.setValue(numPeriods, false);
        }
    }

    this->iMaxActiveVoices =
        Mc::clamp<int>(cv::snd_sanity_simultaneous_limit.getInt(), 64,
                       255);  // TODO: lower this minimum (it will crash if more than this many sounds play at once...)

    this->currentOutputDevice = {.isDefault = true, .driver = this->activeBackend};
    this->outputDevices.push_back(this->currentOutputDevice);

    this->mSoloudDevices = {};
    this->bInitSuccess = true;

    cv::snd_soloud_resampler.setCallback(SA::MakeDelegate<&SoLoudBackend::onResamplerChange>(this));
}

bool SoLoudBackend::isDeviceLost() const { return this->bReady && soloud->isDeviceLost(); }

std::optional<SoundEngine::OutputBufferLimits> SoLoudBackend::getOutputBufferLimits() const {
    OutputBufferLimits limits{};
    if(!this->bReady || soloud->getBufferSizeLimits(&limits.minSize, &limits.maxSize, &limits.preferredSize,
                                                    &limits.granularity) != SoLoud::SO_NO_ERROR)
        return std::nullopt;
    return limits;
}

std::optional<unsigned int> SoLoudBackend::getOutputLatency() const {
    unsigned int latency = 0;
    if(!this->bReady || soloud->getDeviceLatency(&latency) != SoLoud::SO_NO_ERROR) return std::nullopt;
    return latency;
}

std::optional<f64> SoLoudBackend::getPositionLeadMS() const {
    if(!this->bReady) return std::nullopt;

    unsigned int latency = 0, callback = 0;
    if(soloud->getDeviceLatency(&latency, &callback) != SoLoud::SO_NO_ERROR) {
        // assume two buffers if the backend doesn't report it
        callback = soloud->getBackendBufferSize();
        latency = callback * 2;
    }

    // the position jumps ahead by a full callback whenever one is mixed, which averages out to half of one
    return 1000.0 * (latency + callback / 2.0) / soloud->getBackendSamplerate();
}

void SoLoudBackend::openDeviceControlPanel() {
    if(!this->bReady) return;

    // (most drivers block in here until their panel is closed; changes that need the device reopened show up in update())
    if(const auto res = soloud->openDeviceControlPanel(); res != SoLoud::SO_NO_ERROR)
        debugLog("SoundEngine: couldn't open the output device's control panel ({})", soloud->getErrorString(res));
}

// this is a stupid amount of code to do something very simple (change from a device with (Exclusive)<->(Shared) suffix)
bool SoLoudBackend::switchShareModes(const std::optional<OUTPUT_DEVICE> &toKnownDevice) {
    if constexpr(!Env::cfg(OS::WINDOWS)) return false;
    if(this->currentOutputDevice.driver != OutputDriver::SOLOUD_MA) return false;
    if(this->outputDevices.size() < 2 || this->mSoloudDevices.size() < 2) return false;

    size_t currentSharedPos = std::string::npos, currentExclusivePos = std::string::npos;
    if((currentSharedPos = this->currentOutputDevice.name.find("(Shared)")) == std::string::npos &&
       (currentExclusivePos = this->currentOutputDevice.name.find("(Exclusive)")) == std::string::npos)
        return false;

    bool toShared = currentExclusivePos != std::string::npos;
    bool toExclusive = currentSharedPos != std::string::npos;

    SoLoud::DeviceInfo desiredSLDevice;
    OUTPUT_DEVICE desiredDevice;
    if(toKnownDevice.has_value()) {
        desiredDevice = toKnownDevice.value();
        if(desiredDevice.driver == OutputDriver::SOLOUD_MA && this->mSoloudDevices.contains(desiredDevice.id)) {
            desiredSLDevice = this->mSoloudDevices[desiredDevice.id];
        } else {
            // exit early, soloud device map doesn't contain our desired id or we're going to SDL
            return false;
        }
    } else {
        bool foundPair = false;

        std::string_view fromPfx = this->currentOutputDevice.name;
        fromPfx = fromPfx.substr(0, fromPfx.find(toShared ? "(Exclusive)" : "(Shared)"));
        if(fromPfx.empty()) {
            return false;  // wtf? impossible
        }

        // from current device
        for(const auto &dev : this->outputDevices) {
            if(dev.id == this->currentOutputDevice.id) continue;  // skip same device
            if(dev.id == -1) continue;                            // skip default device
            if(dev.driver != OutputDriver::SOLOUD_MA) continue;   // skip asio drivers

            const auto &slDevIt = this->mSoloudDevices.find(dev.id);
            if(slDevIt == this->mSoloudDevices.end()) continue;  // not in soloud devices map, somehow

            const auto &[slID, slDev] = *slDevIt;
            if(slDev.isExclusive && toShared) continue;  // skip exclusive->exclusive and shared->shared possibilities
            if(!slDev.isExclusive && toExclusive) continue;

            std::string_view toDevName{slDev.name.data(), strlen(slDev.name.data())};

            std::string_view toPfx = toDevName.substr(0, toDevName.find(toShared ? "(Shared)" : "(Exclusive)"));

            if(toPfx.empty()) {
                continue;
                // keep looking
            }

            if(fromPfx == toPfx) {
                desiredDevice = dev;
                desiredSLDevice = slDevIt->second;
                foundPair = true;
                break;
            }
        }
        if(!foundPair) return false;
    }

    if(soloud->setDevice(&desiredSLDevice.identifier[0]) == SoLoud::SO_NO_ERROR) {
        this->currentOutputDevice = desiredDevice;
        logIfCV(debug_snd, "switched share modes to {}", desiredDevice.id);
        return true;
    } else {
        debugLog("SoundEngine: Tried to switch to {} mode, but couldn't.", toShared ? "shared" : "exclusive");
    }

    return false;
}

void SoLoudBackend::onFocusGained() {
    if(cv::snd_disable_exclusive_unfocused.getBool() && cv::snd_soloud_prefer_exclusive.getBool() &&
       this->currentOutputDevice.name.find("(Shared)") != std::string::npos) {
        this->switchShareModes();
    }
}

void SoLoudBackend::onFocusLost() {
    if(cv::snd_disable_exclusive_unfocused.getBool() && cv::snd_soloud_prefer_exclusive.getBool() &&
       this->currentOutputDevice.name.find("(Exclusive)") != std::string::npos) {
        this->switchShareModes();
    }
}

bool SoLoudBackend::setDeviceInPlace(const OUTPUT_DEVICE &device) {
    // (only the share mode of a miniaudio device changes)
    if(!this->switchShareModes(device)) return false;
    if(const auto &it = this->mSoloudDevices.find(device.id); it != this->mSoloudDevices.end()) {
        // since this was a manual change, update the preference convar to reflect the choice
        cv::snd_soloud_prefer_exclusive.setValue(it->second.isExclusive);
    }
    return true;
}

SoLoudBackend::~SoLoudBackend() {
    cv::snd_soloud_resampler.removeAllCallbacks();

    this->close();
    SAFE_DELETE(soloud);
}

void SoLoudBackend::close() {
    if(soloud && this->bReady) {
        soloud->deinit();
        this->bReady = false;
    }
}

void SoLoudBackend::setMasterVolume(f32 volume) {
    if(!this->bReady) return;
    soloud->setGlobalVolume(volume);
}

void SoLoudBackend::enumerateDevices() {
    this->activeBackend =
        SString::contains_ncase(cv::snd_engine.getString(), "sdl") ? OutputDriver::SOLOUD_SDL : OutputDriver::SOLOUD_MA;
    this->updateOutputDevices(false);
}

void SoLoudBackend::updateOutputDevices(bool printInfo) {
    using namespace SoLoud;

    const auto currentDriver = this->activeBackend;
    const unsigned int MAorSDL = (currentDriver == OutputDriver::SOLOUD_MA) ? Soloud::MINIAUDIO : Soloud::SDL3;

    // reset these, because if the backend changed, it might enumerate devices differently
    this->mSoloudDevices.clear();
    this->outputDevices.clear();
    this->outputDevices.push_back(
        OUTPUT_DEVICE{.isDefault = true, .driver = currentDriver});  // re-add dummy default device

    debugLog("SoundEngine: Using SoLoud backend: {:s}",
             currentDriver == OutputDriver::SOLOUD_MA ? "MiniAudio" : "SDL3");

    // in case we can't go through devices to find the real default, use the current one as the default (or a
    // placeholder while nothing is open yet)
    DeviceInfo currentDevice{};
    if(this->isReady() && soloud->getCurrentDevice(&currentDevice) == SO_NO_ERROR) {
        debugLog("SoundEngine: Current device: {} (Default: {:s})", &currentDevice.name[0],
                 currentDevice.isDefault ? "Yes" : "No");
        this->mSoloudDevices[-1] = currentDevice;
    } else {
        this->mSoloudDevices[-1] = {.name = {"Unavailable"},
                                    .identifier = {""},
                                    .backend = MAorSDL,
                                    .isDefault = true,
                                    .isExclusive = false,
                                    .nativeDeviceInfo = nullptr};
    }

    // the MA/SDL devices are always those of the backend the cvar picks (enumerated through a temporary context while
    // another backend, i.e. asio, is active), with the asio drivers listed after them
    // (each enumerateDevices() call frees the previous array, hence the copies)
    std::vector<DeviceInfo> devices;
    DeviceInfo *devicearray{};
    unsigned int deviceCount = 0;
    if(soloud->enumerateDevices(&devicearray, &deviceCount, MAorSDL) == SO_NO_ERROR) {
        devices.assign(devicearray, devicearray + deviceCount);
    }
    if constexpr(Env::cfg(OS::WINDOWS)) {
        if(soloud->enumerateDevices(&devicearray, &deviceCount, Soloud::ASIO) == SO_NO_ERROR) {
            devices.insert(devices.end(), devicearray, devicearray + deviceCount);
        }
    }

    // sort to keep them in the same order for each query (MA/SDL devices first, their id is their position in the list)
    Mc::ranges::stable_sort(devices, [](const DeviceInfo &a, const DeviceInfo &b) -> bool {
        if(a.backend != b.backend) return a.backend < b.backend;
        return SString::strcase_comp(a.name.data(), b.name.data());
    });

    int nextAsioId = ASIO_ID_BASE;
    for(int d = 0; d < static_cast<int>(devices.size()); d++) {
        const auto &slDevice = devices[d];
        const bool asio = (slDevice.backend == Soloud::ASIO);

        if(printInfo) {
            debugLog("SoundEngine: Device {}: {}{} (Default: {:s})", d, &slDevice.name[0], asio ? " (ASIO)" : "",
                     slDevice.isDefault ? "Yes" : "No");
        }

        std::string originalDeviceName{&slDevice.name[0]};
        if(asio) originalDeviceName.append(" (ASIO)");  // (also keeps it apart from the same device's WASAPI entries)

        OUTPUT_DEVICE soundDevice;
        soundDevice.id = asio ? nextAsioId++ : d;
        soundDevice.name = this->uniqueDeviceName(originalDeviceName);
        soundDevice.enabled = true;
        soundDevice.isDefault = slDevice.isDefault;
        soundDevice.driver = asio                               ? OutputDriver::SOLOUD_ASIO
                             : slDevice.backend == Soloud::SDL3 ? OutputDriver::SOLOUD_SDL
                                                                : OutputDriver::SOLOUD_MA;
        logIfCV(debug_snd, "added device id {} name {} iteration (d) {}", soundDevice.id, soundDevice.name, d);

        // SDL3 backend has a special "default device", replace the engine default with that one and don't add it
        if(soundDevice.isDefault && soundDevice.name.find("Default Playback Device") != std::string::npos) {
            soundDevice.id = -1;
            this->outputDevices[0] = soundDevice;
            this->mSoloudDevices[-1] = slDevice;
        } else {
            // otherwise add it as a new device with a real id
            this->outputDevices.push_back(soundDevice);
            if(soundDevice.isDefault) {
                this->mSoloudDevices[-1] = slDevice;
            }
            this->mSoloudDevices[soundDevice.id] = slDevice;
        }
    }
}

bool SoLoudBackend::open(const OUTPUT_DEVICE &device, bool keepDriverSettings) {
    // (copy, the reference may point into outputDevices which gets rebuilt below)
    OUTPUT_DEVICE desiredDev = device;

    debugLog("id {} name {}", desiredDev.id, desiredDev.name);

    // cleanup potential previous device
    this->close();

    // update miniaudio periods env var to cvar value
    if((!cv::snd_soloud_num_periods.isDefault() && !cv::snd_soloud_num_periods.getString().empty()) ||
       !Environment::getEnvVariable("SOLOUD_MINIAUDIO_PERIODS").empty()) {
        Environment::setEnvVariable("SOLOUD_MINIAUDIO_PERIODS", cv::snd_soloud_num_periods.getString());
    }

    const unsigned int MAorSDL =
        (this->activeBackend == OutputDriver::SOLOUD_MA) ? SoLoud::Soloud::MINIAUDIO : SoLoud::Soloud::SDL3;
    const bool asio = (desiredDev.driver == OutputDriver::SOLOUD_ASIO);

    // roundoff clipping alters/"damages" the waveform, but it sounds weird without it
    unsigned int flags = SoLoud::Soloud::CLIP_ROUNDOFF; /* | SoLoud::Soloud::NO_FPU_REGISTER_CHANGE; */
    // (miniaudio only; asio output is always exclusive, the flag means nothing to it)
    const bool wantExclusive =
        (desiredDev.name.find("(Exclusive)") != std::string::npos) || cv::snd_soloud_prefer_exclusive.getBool();

    // auto-negotiated unless asked for (snd_freq is 0 by default)
    unsigned int sampleRate = cv::snd_freq.getVal<unsigned int>();
    if(sampleRate < 22500 || sampleRate > 192000) sampleRate = SoLoud::Soloud::AUTO;

    unsigned int automaticBufferSize = (unsigned int)SoLoud::Soloud::AUTO;
    switch(Env::getOS()) {
            // WASM: browser complains if buffer size isn't explicitly a power of 2, so just set it to a power of 2 here
            // TODO: maybe it could be lower? users can adjust with ingame convar if they want, for now
        case Env::OS::WASM:
            automaticBufferSize = 512;
            break;
        case Env::OS::MAC:
            automaticBufferSize = 128;  // the default seems to be 512 (~11ms)
            break;
        // linux and windows already auto-negotiates a low buffer size on AUTO (0)
        case Env::OS::WINDOWS:
        case Env::OS::LINUX:
        default:
            break;
    }
    unsigned int bufferSize =
        cv::snd_soloud_buffer.isDefault() ? automaticBufferSize : cv::snd_soloud_buffer.getVal<unsigned int>();
    if(bufferSize > 2048) bufferSize = SoLoud::Soloud::AUTO;
    if constexpr(Env::cfg(OS::WASM)) bufferSize = Mc::clamp(std::bit_floor(bufferSize), 16U, 2048U);

    // asio: the driver's current rate and preferred buffer size unless the asio cvars ask for something specific
    // (soloud clamps the size to what the driver allows); after the driver changed those itself (control panel,
    // external clock) it's reopened with what it has now, otherwise the reopen would just change it back
    const unsigned int asioSampleRate = (!keepDriverSettings && cv::asio_freq.getInt() > 0)
                                            ? cv::asio_freq.getVal<unsigned int>()
                                            : (unsigned int)SoLoud::Soloud::AUTO;
    const unsigned int asioBufferSize = (!keepDriverSettings && cv::asio_buffer_size.getInt() > 0)
                                            ? cv::asio_buffer_size.getVal<unsigned int>()
                                            : (unsigned int)SoLoud::Soloud::AUTO;

    // use stereo output
    constexpr unsigned int channels = 2;

    // setup some SDL hints in case the SDL backend is used
    SDL_SetHintWithPriority(SDL_HINT_AUDIO_DEVICE_STREAM_NAME, PACKAGE_NAME, SDL_HINT_OVERRIDE);
    SDL_SetHintWithPriority(SDL_HINT_AUDIO_DEVICE_STREAM_ROLE, "game", SDL_HINT_OVERRIDE);

    // the device to open, NULL is the backend's default (which is what the dummy default entry, or anything that isn't
    // in the current list, maps to)
    const char *identifier = nullptr;
    if(const auto &it = this->mSoloudDevices.find(desiredDev.id);
       desiredDev.id >= 0 && desiredDev.driver != OutputDriver::NONE && it != this->mSoloudDevices.end()) {
        identifier = it->second.identifier.data();
    }

    // initialize a new soloud instance
    // try the requested device first, then the default device of the MA/SDL backend, then the other one of those two if
    // that failed as well (this is also where an asio driver that can't be opened, e.g. because another host owns it,
    // falls back to the default device instead of leaving the game silent)
    std::vector<std::pair<unsigned int, const char *>> attempts;  // backend, device identifier
    if(identifier) attempts.emplace_back(asio ? static_cast<unsigned int>(SoLoud::Soloud::ASIO) : MAorSDL, identifier);
    attempts.emplace_back(MAorSDL, nullptr);
    attempts.emplace_back(MAorSDL == SoLoud::Soloud::SDL3 ? SoLoud::Soloud::MINIAUDIO : SoLoud::Soloud::SDL3, nullptr);

    SoLoud::result result = SoLoud::UNKNOWN_ERROR;
    SoLoud::result requestedResult = SoLoud::SO_NO_ERROR;  // of the first attempt
    unsigned int backend = MAorSDL;
    size_t attempt = 0;
    for(; attempt < attempts.size(); attempt++) {
        const auto &[tryBackend, tryIdentifier] = attempts[attempt];
        const bool tryAsio = (tryBackend == SoLoud::Soloud::ASIO);
        unsigned int tryFlags = flags;
        if(tryBackend == SoLoud::Soloud::MINIAUDIO && wantExclusive) tryFlags |= SoLoud::Soloud::INIT_EXCLUSIVE;

        result = soloud->init(tryFlags, tryBackend, tryAsio ? asioSampleRate : sampleRate,
                              tryAsio ? asioBufferSize : bufferSize, channels, tryIdentifier);
        if(result == SoLoud::SO_NO_ERROR) {
            backend = tryBackend;
            flags = tryFlags;
            break;
        }

        if(attempt == 0) requestedResult = result;
        debugLog("SoundEngine: {} failed to initialize{} ({}), trying the next option...",
                 tryAsio                                   ? "ASIO"
                 : tryBackend == SoLoud::Soloud::MINIAUDIO ? "MiniAudio"
                                                           : "SDL3",
                 tryIdentifier ? fmt::format(" on \"{}\"", desiredDev.name) : "", soloud->getErrorString(result));
    }

    if(result != SoLoud::SO_NO_ERROR) {
        app->showNotification({tformat("Couldn't open any audio output ({}).", soloud->getErrorString(result)),
                               NotificationPreset::ERROR});
        this->currentOutputDevice = noDevice();
        return false;
    }

    this->bReady = true;

    if(backend != SoLoud::Soloud::ASIO) {
        // match the backend that's actually up (in case of fallback), the device list below is built for it
        this->activeBackend = (backend == SoLoud::Soloud::SDL3) ? OutputDriver::SOLOUD_SDL : OutputDriver::SOLOUD_MA;
    }

    if(attempt > 0 && identifier) {
        app->showNotification({tformat("Couldn't open output device \"{}\" ({}), using the default device instead.",
                                       desiredDev.name, soloud->getErrorString(requestedResult)),
                               NotificationPreset::ERROR});
    }

    {
        // populate devices array (from the backend that's up now) and figure out which entry we ended up on
        this->updateOutputDevices(true);

        if(attempt > 0) desiredDev = this->getDefaultDevice();

        SoLoud::DeviceInfo currentDevice{};
        if(soloud->getCurrentDevice(&currentDevice) == SoLoud::SO_NO_ERROR) {
            if(Env::cfg(OS::WINDOWS) && backend == SoLoud::Soloud::MINIAUDIO) {
                // remember this setting, for switching between SDL/non-WASAPI output backends (which don't support exclusive mode)
                cv::snd_soloud_prefer_exclusive.setValue(currentDevice.isExclusive);
            }

            // the list was just rebuilt, so look the open device up by its identifier
            // the dummy default entry is kept for the plain default device (so the cvar stays "Default"), but not when
            // that opened in exclusive mode, since share mode switching needs the full name (sigh...)
            if(desiredDev.id != -1 || currentDevice.isExclusive) {
                for(const auto &[id, slDevice] : this->mSoloudDevices) {
                    if(id < 0 || strcmp(slDevice.identifier.data(), currentDevice.identifier.data()) != 0) continue;
                    if(const auto &it = Mc::ranges::find(this->outputDevices, id, &OUTPUT_DEVICE::id);
                       it != this->outputDevices.end()) {
                        desiredDev = *it;
                    }
                    break;
                }
            }
        }

        // update actual current device now, after all that BS
        this->currentOutputDevice = desiredDev;
        if(const auto &it = this->mSoloudDevices.find(desiredDev.id); it != this->mSoloudDevices.end()) {
            if(std::string_view curSoloudName{it->second.name.data()};
               curSoloudName.find("Default Playback Device") != std::string_view::npos) {
                // replace engine default device name (e.g. Default Playback Device, for SDL)
                this->currentOutputDevice.name = curSoloudName;
            }
        }

        if(this->currentOutputDevice.isDefault && this->currentOutputDevice.id == -1) {
            // update "fake" default convar string (avoid saving to configs)
            cv::snd_output_device.setDefaultString(this->currentOutputDevice.name);
        }
    }

    // it's 0.95 by default, for some reason
    soloud->setPostClipScaler(0.99f);

    // it's SINC by default
    soloud->setMainResampler(getResamplerFromCV());

    cv::snd_freq.setValue(soloud->getBackendSamplerate(),
                          false);  // set the cvar to match the actual output sample rate (without running callbacks)
    if(backend == SoLoud::Soloud::ASIO) {
        // ditto, the size the driver actually negotiated (asio_buffer_size <= 0 asks for its preferred one)
        cv::asio_buffer_size.setValue(soloud->getBackendBufferSize(), false);
    } else if(cv::snd_soloud_buffer.getFloat() != cv::snd_soloud_buffer.getDefaultFloat()) {
        cv::snd_soloud_buffer.setValue(soloud->getBackendBufferSize(),
                                       false);  // ditto (but only if explicitly non-default was requested already)
    }

    this->onMaxActiveChange(cv::snd_sanity_simultaneous_limit.getFloat());

    debugLog(
        "SoundEngine: Initialized SoLoud with output device = \"{:s}\" flags: 0x{:x}, backend: {:s}, sampleRate: "
        "{}, "
        "bufferSize: {}, channels: {}, resampler: {}",
        this->currentOutputDevice.name, static_cast<unsigned int>(flags), soloud->getBackendString(),
        soloud->getBackendSamplerate(), soloud->getBackendBufferSize(), soloud->getBackendChannels(),
        cv::snd_soloud_resampler.getString());

    {
        SoLoud::DeviceInfo inf{};
        soloud->getCurrentDevice(&inf);
        // sanity...
        logIfCV(debug_snd, "ACTUAL current soloud device: {}",
                std::string_view{inf.name.data(), strlen(inf.name.data())});
    }

    return true;
}

void SoLoudBackend::onResamplerChange() {
    const auto newResampler = getResamplerFromCV();
    if(!soloud || !this->isReady()) return;
    if(soloud->getMainResampler() == getResamplerFromCV()) return;
    soloud->setMainResampler(newResampler);
}

void SoLoudBackend::onMaxActiveChange(f32 newMax) {
    if(!soloud || !this->isReady()) return;
    const auto desired = Mc::clamp<unsigned int>(static_cast<unsigned int>(newMax), 64, 255);
    if(std::cmp_not_equal(soloud->getMaxActiveVoiceCount(), desired)) {
        SoLoud::result res = soloud->setMaxActiveVoiceCount(desired);
        if(res != SoLoud::SO_NO_ERROR) debugLog("SoundEngine WARNING: failed to setMaxActiveVoiceCount ({})", res);
    }
    this->iMaxActiveVoices = static_cast<int>(soloud->getMaxActiveVoiceCount());
    cv::snd_sanity_simultaneous_limit.setValue(this->iMaxActiveVoices, false);  // no infinite callback loop
}

#endif  // MCENGINE_FEATURE_SOLOUD
