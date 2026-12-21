#pragma once

#include "config.h"
#ifdef MCENGINE_FEATURE_BASS
#include "SoundBackend.h"

class BassBackend;

class BassSource final : public SoundSource {
    NOCOPY_NOMOVE(BassSource)
   public:
    BassSource(BassBackend &backend, Sound &snd) : SoundSource(snd), backend(backend) {}
    ~BassSource() override;

    // makes the BASS stream/sample of the sound's file (false if it can't be loaded)
    bool load();

    // makes streams follow snd_rate_transpose_algorithm (string convars are the main thread's, load() isn't)
    static void updateTransposerAlgorithm();

    bool play(f32 pan, f32 pitch, f32 playVolume, bool startPaused) override;
    void pause() override;
    void stop() override;

    void setPositionUS(u64 us) override;
    void setSpeed(f32 speed, bool preservePitch) override;
    void setPitch(f32 pitch) override;
    void setFrequency(float frequency) override;
    void setPan(float pan) override;
    void setLoop(bool loop) override;

    [[nodiscard]] u64 getPositionUS() const override;
    [[nodiscard]] u64 getLengthUS() const override { return this->lengthUS; }
    [[nodiscard]] float getFrequency() const override;

    [[nodiscard]] bool isPlaying() const override;
    [[nodiscard]] bool isFinished() const override;

   protected:
    void setHandleVolume(SOUNDHANDLE handle, float volume) override;
    [[nodiscard]] bool isHandleValid(SOUNDHANDLE queryHandle) const override;

   private:
    // gets the existing handle for streams, creates a new one for samples
    SOUNDHANDLE getNewHandle();
    bool actuallyPlay(SOUNDHANDLE playHandle, u64 positionUS);

    BassBackend &backend;

    u64 paused_position_us{0};
    u64 lengthUS{0};

    SOUNDHANDLE srchandle{0};

    bool bStarted{false};
    bool bPaused{false};
};

#endif
