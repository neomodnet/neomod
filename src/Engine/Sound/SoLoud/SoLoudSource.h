#pragma once
// Copyright (c) 2025, WH, All rights reserved.
#ifndef SOLOUD_SOURCE_H
#define SOLOUD_SOURCE_H
#include "config.h"

#ifdef MCENGINE_FEATURE_SOLOUD
#include "SoundBackend.h"
#include "UniquePtr.h"

// fwd decls to avoid include external soloud headers here
namespace SoLoud {
class AudioSource;
}  // namespace SoLoud

class SoLoudSource final : public SoundSource {
    NOCOPY_NOMOVE(SoLoudSource)
   public:
    explicit SoLoudSource(Sound &snd);
    ~SoLoudSource() override;

    // decodes the sound's file (or sets up its decoder, for streams); false if it can't be loaded
    bool load();

    bool play(f32 pan, f32 pitch, f32 playVolume, bool startPaused) override;
    void pause() override;
    void stop() override;

    void setPositionUS(u64 us) override;
    void setSpeed(float speed, bool preservePitch) override;
    void setPitch(float pitch) override;
    void setFrequency(float frequency) override;
    void setPan(float pan) override;
    void setLoop(bool loop) override;

    [[nodiscard]] u64 getPositionUS() const override;
    [[nodiscard]] u64 getLengthUS() const override;
    [[nodiscard]] float getFrequency() const override { return this->fFrequency; }

    [[nodiscard]] bool isPlaying() const override;
    [[nodiscard]] bool isFinished() const override;

   protected:
    void setHandleVolume(SOUNDHANDLE handle, float volume) override;
    [[nodiscard]] bool isHandleValid(SOUNDHANDLE queryHandle) const override;

   private:
    // play() with a voice of a non-overlayable sound that is still around
    bool updateExistingVoice(f32 pan, f32 rate, f32 playVolume, bool startPaused);
    bool playNewVoice(f32 pan, f32 rate, f32 playVolume, bool startPaused);

    // push the sound's speed/pitch/frequency onto the active voice (streams only)
    void applyVoiceRate();

    // helpers to access Wav/WavStream internals
    [[nodiscard]] double getSourceLengthInSeconds() const;

    // current playback parameters
    float fFrequency{44100.0f};  // sample rate in Hz
    bool bPreservePitch{true};

    // SoLoud-specific members
    Mc::unique_ptr<SoLoud::AudioSource> audioSource{nullptr};  // base class pointer, could be either WavStream or Wav
    SOUNDHANDLE handle{0};                                     // most recently played instance of this sound
};

#endif
#endif
