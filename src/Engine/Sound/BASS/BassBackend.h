#pragma once
#include "config.h"
#include "UniquePtr.h"

#ifdef MCENGINE_FEATURE_BASS
#include "SoundBackend.h"
#include "Span.h"

class BassBackend final : public SoundBackend {
    NOCOPY_NOMOVE(BassBackend)
   public:
    BassBackend();
    ~BassBackend() override;

    [[nodiscard]] SoundEngine::Type getType() const override { return SoundEngine::Type::BASS; }
    [[nodiscard]] std::string_view getEngineValue() const override { return "bass"; }
    [[nodiscard]] Mc::span<ConVar *const> getRestartConVars() const override;

    Mc::unique_ptr<SoundSource> load(Sound &snd) override;

    void enumerateDevices() override;
    bool open(const OUTPUT_DEVICE &device, bool keepDriverSettings) override;
    void close() override;

    [[nodiscard]] bool isReady() const override;
    void setMasterVolume(float volume) override;

    [[nodiscard]] std::optional<OutputBufferLimits> getOutputBufferLimits() const override;
    [[nodiscard]] std::optional<unsigned int> getOutputLatency() const override;
    void openDeviceControlPanel() override;

    // what every source plays into
    [[nodiscard]] constexpr SOUNDHANDLE getMixer() const { return this->g_bassOutputMixer; }

   private:
    [[nodiscard]] bool isASIO() const { return this->currentOutputDevice.driver == OutputDriver::BASS_ASIO; }
    [[nodiscard]] bool isWASAPI() const { return this->currentOutputDevice.driver == OutputDriver::BASS_WASAPI; }
    bool init_bass_mixer(const OUTPUT_DEVICE &device);
    bool initializeOutputDevice(const OUTPUT_DEVICE &device);

    [[nodiscard]] bool hasExclusiveOutput() const;

    double ready_since{-1.0};
    SOUNDHANDLE g_bassOutputMixer = 0;
};

#endif
