// Copyright (c) 2014, PG, All rights reserved.
#include "config.h"

#ifdef MCENGINE_FEATURE_BASS

#include "BassManager.h"
#include "BassBackend.h"
#include "BassSource.h"

#include "Algorithms.h"
#include "ConVar.h"
#include "Engine.h"
#include "Logging.h"
#include "App.h"

#include <array>
#include <cmath>

namespace {
#ifdef MCENGINE_PLATFORM_WINDOWS
constexpr std::array RESTART_CONVARS{
    &cv::win_snd_wasapi_exclusive,       &cv::win_snd_wasapi_buffer_size,   &cv::win_snd_wasapi_period_size,
    &cv::win_snd_wasapi_event_callbacks, &cv::snd_rate_transpose_algorithm,
};
#else
constexpr std::array RESTART_CONVARS{&cv::snd_rate_transpose_algorithm};
#endif
}  // namespace

std::span<ConVar *const> BassBackend::getRestartConVars() const { return RESTART_CONVARS; }

std::unique_ptr<SoundSource> BassBackend::load(Sound &snd) {
    auto source = std::make_unique<BassSource>(*this, snd);
    if(!source->load()) return nullptr;
    return source;
}

#ifdef _WIN32
static uint32_t ASIO_clamp(const BASS_ASIO_INFO &info, uint32_t buflen) {
    if(buflen == (uint32_t)-1) return info.bufpref;
    if(buflen < info.bufmin) return info.bufmin;
    if(buflen > info.bufmax) return info.bufmax;
    if(info.bufgran == 0) return buflen;

    if(info.bufgran == -1) {
        // Buffer lengths are only allowed in powers of 2
        for(int oksize = info.bufmin; oksize <= info.bufmax; oksize *= 2) {
            if(oksize == buflen) {
                return buflen;
            } else if(oksize > buflen) {
                oksize /= 2;
                return oksize;
            }
        }

        // Unreachable
        return info.bufpref;
    } else {
        // Buffer lengths are only allowed in multiples of info.bufgran
        buflen -= info.bufmin;
        buflen = (buflen / info.bufgran) * info.bufgran;
        buflen += info.bufmin;
        return buflen;
    }
}
#endif

BassBackend::BassBackend() {
    if(!BassManager::init())  // this checks the library versions as well
    {
        debugLog("Failed to load BASS feature: {:s}", BassManager::getFailedLoad());
        return;
    }

    BASS_SetConfig(BASS_CONFIG_BUFFER, 100);

    // all beatmaps timed to non-iTunesSMPB + 529 sample deletion offsets on old dlls pre 2015
    BASS_SetConfig(BASS_CONFIG_MP3_OLDGAPS, 1);

    // avoids lag/jitter in BASS_Mixer_ChannelGetPosition() shortly after a BASS_ChannelPlay() after loading/silence
    BASS_SetConfig(BASS_CONFIG_DEV_NONSTOP, 1);

    // if set to 1, increases sample playback latency by 10 ms
    BASS_SetConfig(BASS_CONFIG_VISTA_TRUEPOS, 0);

    this->currentOutputDevice = noDevice();

    this->bInitSuccess = true;
}

BassBackend::~BassBackend() {
    if(this->bInitSuccess) {
        this->close();
    }
    BassManager::cleanup();
}

void BassBackend::enumerateDevices() {
    this->outputDevices.clear();

    BASS_DEVICEINFO deviceInfo;
    for(int d = 0; (BASS_GetDeviceInfo(d, &deviceInfo) == TRUE); d++) {
        const bool isEnabled = (deviceInfo.flags & BASS_DEVICE_ENABLED);
        const bool isDefault = (deviceInfo.flags & BASS_DEVICE_DEFAULT);

        OUTPUT_DEVICE soundDevice;
        soundDevice.id = d;
        soundDevice.name = this->uniqueDeviceName(deviceInfo.name);
        soundDevice.enabled = isEnabled;
        soundDevice.isDefault = isDefault;
        soundDevice.driver = OutputDriver::BASS;
        this->outputDevices.push_back(soundDevice);

        debugLog("DSOUND: Device {:d} = \"{:s}\", enabled = {:d}, default = {:d}", d, deviceInfo.name, (int)isEnabled,
                 (int)isDefault);
    }

#ifdef _WIN32
    BASS_ASIO_DEVICEINFO asioDeviceInfo;
    for(int d = 0; (BASS_ASIO_GetDeviceInfo(d, &asioDeviceInfo) == TRUE); d++) {
        OUTPUT_DEVICE soundDevice;
        soundDevice.id = d;
        soundDevice.name = asioDeviceInfo.name;
        soundDevice.enabled = true;
        soundDevice.isDefault = false;

        // avoid duplicate names
        int duplicateNameCounter = 2;
        while(true) {
            bool foundDuplicateName = false;
            for(size_t i = 0; i < this->outputDevices.size(); i++) {
                if(this->outputDevices[i].name == soundDevice.name) {
                    foundDuplicateName = true;

                    soundDevice.name = deviceInfo.name;
                    soundDevice.name.append(fmt::format(" ({})", duplicateNameCounter));

                    duplicateNameCounter++;

                    break;
                }
            }

            if(!foundDuplicateName) break;
        }

        soundDevice.driver = OutputDriver::BASS_ASIO;
        soundDevice.name.append(" [ASIO]");
        this->outputDevices.push_back(soundDevice);

        debugLog("ASIO: Device {:d} = \"{:s}\"", d, asioDeviceInfo.name);
    }

    BASS_WASAPI_DEVICEINFO wasapiDeviceInfo;
    for(int d = 0; (BASS_WASAPI_GetDeviceInfo(d, &wasapiDeviceInfo) == TRUE); d++) {
        const bool isEnabled = (wasapiDeviceInfo.flags & BASS_DEVICE_ENABLED);
        const bool isDefault = (wasapiDeviceInfo.flags & BASS_DEVICE_DEFAULT);
        const bool isInput = (wasapiDeviceInfo.flags & BASS_DEVICE_INPUT);
        if(isInput) continue;

        OUTPUT_DEVICE soundDevice;
        soundDevice.id = d;
        soundDevice.name = this->uniqueDeviceName(wasapiDeviceInfo.name);
        soundDevice.enabled = isEnabled;
        soundDevice.isDefault = isDefault;
        soundDevice.driver = OutputDriver::BASS_WASAPI;
        soundDevice.name.append(" [WASAPI]");
        this->outputDevices.push_back(soundDevice);

        debugLog("WASAPI: Device {:d} = \"{:s}\", enabled = {:d}, default = {:d}", d, wasapiDeviceInfo.name,
                 (int)isEnabled, (int)isDefault);
    }
#endif
}

// The BASS mixer is used for every sound driver, but it's useful to be able to
// initialize it later on some drivers where we know the best available frequency.
bool BassBackend::init_bass_mixer(const OUTPUT_DEVICE &device) {
    auto bass_flags = BASS_DEVICE_STEREO | BASS_DEVICE_FREQ | BASS_DEVICE_NOSPEAKER;
    const int freq = cv::snd_freq.getInt() > 0 ? cv::snd_freq.getInt() : 44100;

    // We initialize a "No sound" device for measuring loudness and mixing sounds,
    // regardless of the device we'll use for actual output.
    if(!BASS_Init(0, freq, bass_flags | BASS_DEVICE_SOFTWARE, nullptr, nullptr)) {
        auto code = BASS_ErrorGetCode();
        if(code != BASS_ERROR_ALREADY) {
            this->ready_since = -1.0;
            debugLog("BASS_Init(0) failed.");
            app->showNotification({BassManager::getErrorString(), NotificationPreset::ERROR});
            return false;
        }
    }

    if(device.driver == OutputDriver::BASS) {
        if(!BASS_Init(device.id, freq, bass_flags | BASS_DEVICE_SOFTWARE, nullptr, nullptr)) {
            this->ready_since = -1.0;
            debugLog("BASS_Init({:d}) errored out.", device.id);
            app->showNotification({BassManager::getErrorString(), NotificationPreset::ERROR});
            return false;
        }
    }

    auto mixer_flags = BASS_SAMPLE_FLOAT | BASS_MIXER_NONSTOP | BASS_MIXER_RESUME;
    if(device.driver != OutputDriver::BASS) mixer_flags |= BASS_STREAM_DECODE | BASS_MIXER_POSEX;
    this->g_bassOutputMixer = BASS_Mixer_StreamCreate(freq, 2, mixer_flags);
    if(this->g_bassOutputMixer == 0) {
        this->ready_since = -1.0;
        debugLog("BASS_Mixer_StreamCreate() failed.");
        app->showNotification({BassManager::getErrorString(), NotificationPreset::ERROR});
        return false;
    }

    // Disable buffering to lower latency on regular BASS output
    // This has no effect on ASIO/WASAPI since for those the mixer is a decode stream
    BASS_ChannelSetAttribute(this->g_bassOutputMixer, BASS_ATTRIB_BUFFER, 0.f);

    // Switch to "No sound" device for all future sound processing
    // Only this->g_bassOutputMixer will be output to the actual device!
    BASS_SetDevice(0);
    return true;
}

bool BassBackend::open(const OUTPUT_DEVICE &device, bool /*keepDriverSettings*/) {
    const bool opened = this->initializeOutputDevice(device);
    if(!opened) this->currentOutputDevice = noDevice();
    return opened;
}

bool BassBackend::initializeOutputDevice(const OUTPUT_DEVICE &device) {
    debugLog("BassBackend: initializeOutputDevice( {:s} ) ...", device.name);

    this->close();
    BassSource::updateTransposerAlgorithm();

    if(device.driver == OutputDriver::NONE || (device.driver == OutputDriver::BASS && device.id == 0)) {
        this->ready_since = -1.0;
        this->currentOutputDevice = device;
        debugLog("BassBackend: Output Device = \"{:s}\"", this->currentOutputDevice.name);

        return true;
    }

    if(device.driver == OutputDriver::BASS) {
        // Normal output: render playback buffer every 5ms (buffer is 30ms large)
        BASS_SetConfig(BASS_CONFIG_UPDATEPERIOD, 5);
        BASS_SetConfig(BASS_CONFIG_UPDATETHREADS, 1);
    } else if(device.driver == OutputDriver::BASS_ASIO || device.driver == OutputDriver::BASS_WASAPI) {
        // ASIO/WASAPI: let driver decide when to render playback buffer
        BASS_SetConfig(BASS_CONFIG_UPDATEPERIOD, 0);
        BASS_SetConfig(BASS_CONFIG_UPDATETHREADS, 0);
    }

    // allow users to override some defaults (but which may cause beatmap desyncs)
    // we only want to set these if their values have been explicitly modified (to avoid sideeffects in the default
    // case, and for my sanity)
    {
        if(cv::snd_updateperiod.getFloat() != cv::snd_updateperiod.getDefaultFloat())
            BASS_SetConfig(BASS_CONFIG_UPDATEPERIOD, cv::snd_updateperiod.getInt());

        if(cv::snd_dev_buffer.getFloat() != cv::snd_dev_buffer.getDefaultFloat())
            BASS_SetConfig(BASS_CONFIG_DEV_BUFFER, cv::snd_dev_buffer.getInt());

        if(cv::snd_dev_period.getFloat() != cv::snd_dev_period.getDefaultFloat())
            BASS_SetConfig(BASS_CONFIG_DEV_PERIOD, cv::snd_dev_period.getInt());
    }

    // When the driver is BASS, we can init the mixer immediately
    // On other drivers, we'd rather get the sound card's frequency first
    if(device.driver == OutputDriver::BASS) {
        if(!this->init_bass_mixer(device)) {
            return false;
        }
    }

#ifdef _WIN32
    if(device.driver == OutputDriver::BASS_ASIO) {
        if(!BASS_ASIO_Init(device.id, 0)) {
            this->ready_since = -1.0;
            debugLog("BASS_ASIO_Init() failed.");
            app->showNotification({BassManager::getErrorString(BASS_ASIO_ErrorGetCode()), NotificationPreset::ERROR});
            return false;
        }

        double sample_rate = cv::asio_freq.getFloat();
        if(sample_rate > 0.0) {
            if(!BASS_ASIO_SetRate(sample_rate)) {
                debugLog("ASIO: Device refused to use {}Hz sample rate!", sample_rate);
            }
        }

        sample_rate = BASS_ASIO_GetRate();
        debugLog("ASIO: Using {}Hz sample rate.", sample_rate);
        cv::snd_freq.setValue(sample_rate, false);

        if(!init_bass_mixer(device)) {
            BASS_ASIO_Free();
            return false;
        }

        BASS_ASIO_INFO info{};
        BASS_ASIO_GetInfo(&info);
        auto bufsize = cv::asio_buffer_size.getVal<u32>();
        bufsize = ASIO_clamp(info, bufsize);

        if(!BASS_ASIO_ChannelEnableBASS(false, 0, this->g_bassOutputMixer, true)) {
            this->ready_since = -1.0;
            debugLog("BASS_ASIO_ChannelEnableBASS() failed.");
            app->showNotification({BassManager::getErrorString(BASS_ASIO_ErrorGetCode()), NotificationPreset::ERROR});
            BASS_ASIO_Free();
            return false;
        }

        if(!BASS_ASIO_Start(bufsize, 0)) {
            this->ready_since = -1.0;
            debugLog("BASS_ASIO_Start() failed.");
            app->showNotification({BassManager::getErrorString(BASS_ASIO_ErrorGetCode()), NotificationPreset::ERROR});
            BASS_ASIO_Free();
            return false;
        }

        double wanted_latency = 1000.0 * cv::asio_buffer_size.getFloat() / sample_rate;
        double actual_latency = 1000.0 * (double)BASS_ASIO_GetLatency(false) / sample_rate;
        BASS_ChannelSetAttribute(this->g_bassOutputMixer, BASS_ATTRIB_MIXER_LATENCY, actual_latency / 1000.0);
        debugLog("ASIO: wanted {:f} ms, got {:f} ms latency. Sample rate: {:f} Hz", wanted_latency, actual_latency,
                 sample_rate);
    }

    if(device.driver == OutputDriver::BASS_WASAPI) {
        const bool evcallback = cv::win_snd_wasapi_event_callbacks.getBool();
        const float bufferSize =
            evcallback ? 0.f : std::round(cv::win_snd_wasapi_buffer_size.getFloat() * 1000.0f) / 1000.0f;  // in seconds
        const float updatePeriod =
            evcallback ? 0.00000001f : /* see: https://github.com/ppy/osu-framework/pull/6651 */
                std::round(cv::win_snd_wasapi_period_size.getFloat() * 1000.0f) / 1000.0f;  // in seconds

        BASS_WASAPI_DEVICEINFO info;
        if(!BASS_WASAPI_GetDeviceInfo(device.id, &info)) {
            debugLog("WASAPI: Failed to get device info");
            return false;
        }
        cv::snd_freq.setValue(info.mixfreq, false);
        if(!init_bass_mixer(device)) {
            return false;
        }

        // BASS_MIXER_NONSTOP prevents some sound cards from going to sleep when there is no output
        auto flags = BASS_MIXER_NONSTOP |      //
                     BASS_WASAPI_AUTOFORMAT |  // attempt to initialize with the best driver-compatible sample format
                     BASS_WASAPI_RAW |  // ignores sound "enhancements" that some sound cards offer (adds latency)
                     (evcallback ? BASS_WASAPI_EVENT : 0);  // use event-driven (pull) mode instead of timer (push) mode

        if(cv::win_snd_wasapi_exclusive.getBool()) {
            // BASS_WASAPI_EXCLUSIVE makes us have exclusive output to the sound card
            flags |= BASS_WASAPI_EXCLUSIVE;
        }
        if(!BASS_WASAPI_Init(device.id, 0, 0, flags, bufferSize, updatePeriod, WASAPIPROC_BASS,
                             reinterpret_cast<void *>(static_cast<uintptr_t>(g_bassOutputMixer)))) {
            this->ready_since = -1.0;
            debugLog("BASS_WASAPI_Init() failed.");
            app->showNotification({BassManager::getErrorString(), NotificationPreset::ERROR});
            return false;
        }

        if(!BASS_WASAPI_Start()) {
            this->ready_since = -1.0;
            debugLog("BASS_WASAPI_Start() failed.");
            app->showNotification({BassManager::getErrorString(), NotificationPreset::ERROR});
            return false;
        }

        BASS_ChannelSetAttribute(this->g_bassOutputMixer, BASS_ATTRIB_MIXER_LATENCY,
                                 cv::win_snd_wasapi_buffer_size.getFloat());
    }
#endif

    this->ready_since = engine->getTime();
    this->currentOutputDevice = device;
    debugLog("BassBackend: Output Device = \"{:s}\"", this->currentOutputDevice.name);

    return true;
}

void BassBackend::close() {
    if(this->currentOutputDevice.driver == OutputDriver::BASS) {
        BASS_SetDevice(this->currentOutputDevice.id);
        BASS_Free();
        BASS_SetDevice(0);
    }

#ifdef _WIN32
    if(this->currentOutputDevice.driver == OutputDriver::BASS_ASIO) {
        BASS_ASIO_Free();
    } else if(this->currentOutputDevice.driver == OutputDriver::BASS_WASAPI) {
        BASS_WASAPI_Free();
    }
#endif

    this->ready_since = -1.0;
    this->g_bassOutputMixer = 0;
    BASS_Free();  // free "No sound" device
}

bool BassBackend::isReady() const {
    if(this->ready_since == -1.0) return false;
    return this->ready_since + (double)cv::snd_ready_delay.getFloat() < engine->getTime();
}

bool BassBackend::hasExclusiveOutput() const {
    return this->isASIO() || (this->isWASAPI() && cv::win_snd_wasapi_exclusive.getBool());
}

std::optional<SoundEngine::OutputBufferLimits> BassBackend::getOutputBufferLimits() const {
#ifdef _WIN32
    BASS_ASIO_INFO info{};
    if(this->isASIO() && BASS_ASIO_GetInfo(&info)) {
        return OutputBufferLimits{.minSize = static_cast<unsigned int>(info.bufmin),
                                  .maxSize = static_cast<unsigned int>(info.bufmax),
                                  .preferredSize = static_cast<unsigned int>(info.bufpref),
                                  .granularity = static_cast<int>(info.bufgran)};
    }
#endif
    return std::nullopt;
}

std::optional<unsigned int> BassBackend::getOutputLatency() const {
#ifdef _WIN32
    if(this->isASIO()) {
        const DWORD latency = BASS_ASIO_GetLatency(false);
        if(latency != static_cast<DWORD>(-1)) return latency;
    }
#endif
    return std::nullopt;
}

void BassBackend::openDeviceControlPanel() {
#ifdef _WIN32
    if(this->isASIO()) BASS_ASIO_ControlPanel();
#endif
}

void BassBackend::setMasterVolume(float volume) {
    if(this->currentOutputDevice.driver == OutputDriver::BASS_ASIO) {
#ifdef _WIN32
        BASS_ASIO_ChannelSetVolume(false, 0, volume);
        BASS_ASIO_ChannelSetVolume(false, 1, volume);
#endif
    } else if(this->currentOutputDevice.driver == OutputDriver::BASS_WASAPI) {
#ifdef _WIN32
        if(hasExclusiveOutput()) {
            // Device volume doesn't seem to work, so we'll use DSP instead
            BASS_ChannelSetAttribute(this->g_bassOutputMixer, BASS_ATTRIB_VOLDSP, volume);
        } else {
            BASS_WASAPI_SetVolume(BASS_WASAPI_CURVE_WINDOWS | BASS_WASAPI_VOL_SESSION, volume);
        }
#endif
    } else {
        // 0 (silent) - 10000 (full).
        BASS_SetConfig(BASS_CONFIG_GVOL_SAMPLE, (DWORD)(volume * 10000));
        BASS_SetConfig(BASS_CONFIG_GVOL_STREAM, (DWORD)(volume * 10000));
        BASS_SetConfig(BASS_CONFIG_GVOL_MUSIC, (DWORD)(volume * 10000));
    }
}

#endif
