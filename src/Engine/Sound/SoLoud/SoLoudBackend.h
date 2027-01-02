#pragma once
// Copyright (c) 2025, WH, All rights reserved.
#ifndef SOLOUD_BACKEND_H
#define SOLOUD_BACKEND_H

#include "config.h"
#ifdef MCENGINE_FEATURE_SOLOUD
#include "SoundBackend.h"
#include "UniquePtr.h"
#include "Span.h"

#include <map>
#include <optional>

// fwd decls to avoid include external soloud headers here
namespace SoLoud {
class Soloud;
struct DeviceInfo;
}  // namespace SoLoud

class SoLoudBackend final : public SoundBackend {
    NOCOPY_NOMOVE(SoLoudBackend)
   public:
    SoLoudBackend();
    ~SoLoudBackend() override;

    [[nodiscard]] SoundEngine::Type getType() const override { return SoundEngine::Type::SOLOUD; }
    [[nodiscard]] std::string_view getEngineValue() const override {
        return this->activeBackend == OutputDriver::SOLOUD_SDL ? "neoloud-sdl" : "neoloud-miniaudio";
    }
    [[nodiscard]] Mc::span<ConVar *const> getRestartConVars() const override;

    Mc::unique_ptr<SoundSource> load(Sound &snd) override;

    // for the MiniAudio or SDL3 backend snd_engine names
    void enumerateDevices() override;
    bool open(const OUTPUT_DEVICE &device, bool keepDriverSettings) override;
    void close() override;
    bool setDeviceInPlace(const OUTPUT_DEVICE &device) override;

    [[nodiscard]] bool isReady() const override { return this->bReady; }
    [[nodiscard]] bool isDeviceLost() const override;
    void onFocusGained() override;
    void onFocusLost() override;
    void setMasterVolume(f32 volume) override;

    // (main thread only: asio drivers refuse calls from any thread but the one that loaded them)
    [[nodiscard]] std::optional<OutputBufferLimits> getOutputBufferLimits() const override;
    [[nodiscard]] std::optional<unsigned int> getOutputLatency() const override;
    [[nodiscard]] std::optional<f64> getPositionLeadMS() const override;
    void openDeviceControlPanel() override;

   private:
    // the device list of activeBackend (the asio drivers after them)
    void updateOutputDevices(bool printInfo);

    bool switchShareModes(const std::optional<OUTPUT_DEVICE> &toKnownDevice = {});

    void onMaxActiveChange(f32 newMax);
    void onResamplerChange();

    // keyed by the position in the sorted MA/SDL device list (-1 for the default device), asio drivers start at
    // ASIO_ID_BASE
    static constexpr int ASIO_ID_BASE = 1000;
    std::map<int, SoLoud::DeviceInfo> mSoloudDevices;

    int iMaxActiveVoices;

    bool bReady{false};

    OutputDriver activeBackend{OutputDriver::SOLOUD_MA};
    // parse resampler string from cvar
    static unsigned int getResamplerFromCV();
};

// raw pointer access to the s_SLInstance singleton, for SoLoudSource to use
extern SoLoud::Soloud *soloud;

#endif
#endif
