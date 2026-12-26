#pragma once
// Copyright (c) 2014, PG, All rights reserved.
#include "SoundEngine.h"
#include "UniquePtr.h"
#include "Span.h"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class ConVar;
class Sound;
class SoundSource;

using SOUNDHANDLE = uint32_t;

// one audio library behind the SoundEngine: its output devices, and the SoundSources it makes of sound files. the
// SoundEngine decides when the output opens and when it gets switched to another library, and frees every source of a
// backend before the backend goes
class SoundBackend {
    NOCOPY_NOMOVE(SoundBackend)
   public:
    using OUTPUT_DEVICE = SoundEngine::OUTPUT_DEVICE;
    using OutputDriver = SoundEngine::OutputDriver;
    using OutputBufferLimits = SoundEngine::OutputBufferLimits;

    SoundBackend() = default;
    virtual ~SoundBackend() = default;

    // false if the library couldn't be loaded
    [[nodiscard]] bool succeeded() const { return this->bInitSuccess; }
    [[nodiscard]] virtual SoundEngine::Type getType() const = 0;
    // see SoundEngine::getEngineValue()
    [[nodiscard]] virtual std::string_view getEngineValue() const = 0;
    // the convars only this library reads, which apply by reopening the output
    [[nodiscard]] virtual Mc::span<ConVar *const> getRestartConVars() const { return {}; }

    // what plays `snd`, made from its file, or null if that can't be loaded. runs on resource loader threads (never
    // while the output changes) and gives up early once the sound's load is interrupted
    virtual Mc::unique_ptr<SoundSource> load(Sound &snd) = 0;

    // fills the device list
    virtual void enumerateDevices() = 0;
    // closes what is open and opens `device` from the device list, or the best the library can do instead; the current
    // device says which. `keepDriverSettings`: a lost device reopens with the rate and buffer size its driver changed to
    // by itself (ASIO)
    virtual bool open(const OUTPUT_DEVICE &device, bool keepDriverSettings) = 0;
    virtual void close() = 0;
    // switches to `device` without reopening the output, where the library can (true if it did)
    virtual bool setDeviceInPlace(const OUTPUT_DEVICE & /*device*/) { return false; }

    [[nodiscard]] virtual bool isReady() const = 0;
    // the output device went away or asked to be reopened
    [[nodiscard]] virtual bool isDeviceLost() const { return false; }
    virtual void onFocusGained() {}
    virtual void onFocusLost() {}
    virtual void setMasterVolume(float volume) = 0;

    // see SoundEngine. nullopt for libraries that already correct their positions for latency
    [[nodiscard]] virtual std::optional<f64> getPositionLeadMS() const { return std::nullopt; }

    // for drivers that expose them, see SoundEngine
    [[nodiscard]] virtual std::optional<OutputBufferLimits> getOutputBufferLimits() const { return std::nullopt; }
    [[nodiscard]] virtual std::optional<unsigned int> getOutputLatency() const { return std::nullopt; }
    virtual void openDeviceControlPanel() {}

    [[nodiscard]] const std::vector<OUTPUT_DEVICE> &getOutputDevices() const { return this->outputDevices; }
    [[nodiscard]] const OUTPUT_DEVICE &getCurrentDevice() const { return this->currentOutputDevice; }
    // the one snd_output_device names (exactly, then partly), or the default one
    [[nodiscard]] OUTPUT_DEVICE getWantedDevice() const;
    [[nodiscard]] OUTPUT_DEVICE getDefaultDevice() const;

   protected:
    // what the current device is while nothing could be opened
    [[nodiscard]] static OUTPUT_DEVICE noDevice();
    [[nodiscard]] std::string uniqueDeviceName(std::string_view name) const;

    std::vector<OUTPUT_DEVICE> outputDevices;
    OUTPUT_DEVICE currentOutputDevice;

    bool bInitSuccess{false};
};

struct PlaybackParams {
    float pan{0.f};
    float pitch{0.f};
    float volume{1.f};
};

// what a SoundBackend made of a Sound's file, and the voices playing it. it lasts until the sound's next reload (the
// SoundEngine reloads every sound when the output changes), so everything a reload resets lives here
class SoundSource {
    NOCOPY_NOMOVE(SoundSource)
   public:
    explicit SoundSource(Sound &snd) : snd(snd) {}
    virtual ~SoundSource() = default;

    // `playVolume` is this voice's, on top of the sound's base volume. `pitch` in octaves
    virtual bool play(f32 pan, f32 pitch, f32 playVolume, bool startPaused) = 0;
    virtual void pause() = 0;
    virtual void stop() = 0;

    // the values are in range (see Sound)
    virtual void setPositionUS(u64 us) = 0;
    virtual void setSpeed(float speed, bool preservePitch) = 0;
    virtual void setPitch(float pitch) = 0;
    // 0 is the file's own
    virtual void setFrequency(float frequency) = 0;
    virtual void setPan(float pan) = 0;
    virtual void setLoop(bool loop) = 0;
    // applies a new base volume of the sound to its voices
    void setBaseVolume(float volume);

    [[nodiscard]] virtual u64 getPositionUS() const = 0;
    [[nodiscard]] virtual u64 getLengthUS() const = 0;
    [[nodiscard]] virtual float getFrequency() const = 0;
    [[nodiscard]] virtual bool isPlaying() const = 0;
    [[nodiscard]] virtual bool isFinished() const = 0;

    [[nodiscard]] constexpr float getSpeed() const { return this->fSpeed; }
    [[nodiscard]] constexpr float getPitch() const { return this->fPitch; }
    [[nodiscard]] constexpr float getPan() const { return this->fPan; }

   protected:
    [[nodiscard]] virtual bool isHandleValid(SOUNDHANDLE queryHandle) const = 0;
    virtual void setHandleVolume(SOUNDHANDLE handle, float volume) = 0;

    // currently playing sound instances (updates cache)
    const std::unordered_map<SOUNDHANDLE, PlaybackParams> &getActiveHandles();
    void addActiveInstance(SOUNDHANDLE handle, PlaybackParams instance);

    Sound &snd;
    std::unordered_map<SOUNDHANDLE, PlaybackParams> activeHandleCache;

    float fSpeed{1.0f};
    float fPitch{1.0f};
    float fPan{0.0f};
};
