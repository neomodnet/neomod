#pragma once
// Copyright (c) 2014, PG, All rights reserved.
#include "types.h"
#include "noinclude.h"

#include "Delegate.h"
#include "Registration.h"
#include "UniquePtr.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class Resource;
class Sound;
class SoundBackend;

// plays Sounds through an audio library (BASS or neoloud, see SoundBackend) and the output device it opened. the
// library can be switched while the game runs (snd_engine): the Sounds it made stay valid across that and across output
// device changes, it reloads them itself. main thread only
class SoundEngine {
    NOCOPY_NOMOVE(SoundEngine)
    friend class Sound;

   public:
    enum class Type : u8 { BASS, SOLOUD };

    enum class OutputDriver : uint8_t {
        NONE,
        BASS,         // directsound/wasapi non-exclusive mode/alsa
        BASS_WASAPI,  // exclusive mode
        BASS_ASIO,    // exclusive move
        SOLOUD_MA,    // miniaudio (which has an assortment of output backends internally)
        SOLOUD_SDL,   // SDL3 (ditto, multiple output backends internally)
        SOLOUD_ASIO   // exclusive mode (windows only)
    };

    struct OUTPUT_DEVICE {
        int id{-1};
        bool isInit{false};
        bool enabled{true};
        bool isDefault{false};
        std::string name{"Default"};
        OutputDriver driver{OutputDriver::NONE};
    };

    // buffer sizes (in sample frames) the current output device accepts, for drivers that expose them (ASIO)
    // granularity > 0 means steps of that many frames counted from the minimum, -1 means powers of two counted from the
    // minimum, 0 means no fixed step
    struct OutputBufferLimits {
        unsigned int minSize{0};
        unsigned int maxSize{0};
        unsigned int preferredSize{0};
        int granularity{0};
    };

    // the library the startup settings pick, or the next one that loads; nothing is open until start()
    SoundEngine();
    // only this library (succeeded() says whether it loaded)
    explicit SoundEngine(Type type);
    ~SoundEngine();

    // checked on startup by engine
    [[nodiscard]] bool succeeded() const { return this->backend != nullptr; }

    Sound *createSound(std::string filepath, bool stream, bool overlayable, bool loop);

    // opens the output device the convars name and follows their changes from then on (snd_engine switches the
    // library). called once the app has read its config, so that loading it doesn't reopen anything
    void start();
    // reopens the output device
    void restart();
    // reopens a lost output device
    void update();
    void shutdown();
    void onFocusGained();
    void onFocusLost();

    // Here, 'volume' means the volume for this play() call, NOT for the sound itself
    // e.g. when calling setVolume(), you're applying a modifier to all currently playing samples of that sound
    // `pitch` is in octaves (0 plays it as it is)
    bool play(Sound *snd, f32 pan = 0.f, f32 pitch = 0.f, f32 playVolume = 1.f, bool startPaused = false);

    // Get a sound ready for playback, but don't start it yet.
    inline bool enqueue(Sound *snd, f32 pan = 0.f, f32 pitch = 0.f, f32 playVolume = 1.f) {
        return this->play(snd, pan, pitch, playVolume, true);
    }

    void pause(Sound *snd);
    void stop(Sound *snd);

    [[nodiscard]] bool isReady() const;

    [[nodiscard]] bool isASIO() const;
    // (main thread only: asio drivers refuse calls from any thread but the one that loaded them)
    [[nodiscard]] std::optional<OutputBufferLimits> getOutputBufferLimits() const;
    // output latency of the current device in sample frames, for drivers that report it (ASIO)
    [[nodiscard]] std::optional<unsigned int> getOutputLatency() const;
    void openDeviceControlPanel();

    void setOutputDevice(const OUTPUT_DEVICE &device);
    void setMasterVolume(float volume);

    [[nodiscard]] OUTPUT_DEVICE getDefaultDevice() const;
    [[nodiscard]] std::vector<OUTPUT_DEVICE> getOutputDevices() const;

    // around every change of the output device (restarts, device switches, a lost device reopened, a switch of the
    // library), `before` runs while the old one is still up and `after` once the change is done (either may be empty),
    // on the main thread, for as long as the returned Registration lives. Sounds can't play in between, and are still
    // loading again after it
    using AudioOutputChangedCallback = SA::delegate<void()>;
    Mc::Registration addDeviceChangeListener(AudioOutputChangedCallback before, AudioOutputChangedCallback after);

    [[nodiscard]] std::string_view getOutputDeviceName() const;
    [[nodiscard]] OutputDriver getOutputDriverType() const;
    [[nodiscard]] Type getType() const;
    // what snd_engine calls the audio engine that is running (e.g. "neoloud-miniaudio", "neoloud-sdl", "bass")
    [[nodiscard]] std::string_view getEngineValue() const;
    [[nodiscard]] constexpr float getVolume() const { return this->fMasterVolume; }

   private:
    // the one path every output change takes: unloads every Sound, opens the output again (with the library `type`,
    // the running one unless that's a switch) and reloads them
    void reopen(Type type, bool keepDriverSettings);
    // opens the output device snd_output_device names (or the previous one if that fails)
    bool openOutput(bool keepDriverSettings);
    // every Sound's load that is in flight is waited for and every source freed: what they were made from goes away.
    // returns the Sounds to load again
    std::vector<Resource *> unloadSounds();
    void hookBackendConVars(const SoundBackend &of, bool hook);

    // convar callbacks
    void onEngineChange(std::string_view value);
    void onOutputDeviceChange(std::string_view name);
    void onRestartConVarChange(std::string_view oldValue, std::string_view newValue);
    void onAsioBufferSizeChange(std::string_view oldValue, std::string_view newValue);

    // for Sound
    void forget(Sound *snd);

    // every library that ran so far, by Type: they stay (closed) until the engine goes, since the libraries expect to be
    // loaded once (neoloud unloads its FFmpeg decoders along with its instance, decoders outside the output use them too)
    std::array<Mc::unique_ptr<SoundBackend>, 2> backends;
    SoundBackend *backend{nullptr};  // the one that runs

    std::vector<Sound *> sounds;  // every Sound this made that still exists

    // the output device last used with each snd_engine value, for switching back to it
    std::vector<std::pair<std::string, std::string>> lastDevices;

    float fMasterVolume{1.0f};
    bool bStarted{false};

    // device loss recovery, see update()
    double fLastDeviceLostRestart{0.0};
    int iDeviceLostRestarts{0};

    enum class DeviceChange : uint8_t { BEFORE, AFTER };
    // runs the listeners' callbacks for `change`, in the order they were added
    void notifyDeviceChange(DeviceChange change);
    void endDeviceChangeListener(u64 id, Mc::Registration::End how);

    struct DeviceChangeListenerEntry {
        u64 id;
        AudioOutputChangedCallback before;
        AudioOutputChangedCallback after;
        bool detached{false};  // no Registration left that could end it
    };
    std::vector<DeviceChangeListenerEntry> deviceChangeListeners;
    u64 lastDeviceChangeListenerId{0};
};

// define/managed in Engine.cpp, declared here for convenience
extern SoundEngine *soundEngine;
