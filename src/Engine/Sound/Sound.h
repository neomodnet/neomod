#pragma once
// Copyright (c) 2014, PG, All rights reserved.

#include "noinclude.h"
#include "types.h"
#include "Resource.h"
#include "Algorithms.h"
#include "UniquePtr.h"

#include <cmath>

class SoundEngine;
class SoundSource;

// a sound file for a SoundEngine (which makes them, see SoundEngine::createSound()) to play: a stream (music, decoded
// while it plays) or a sample (decoded up front, overlayable ones play any number of voices at once). it stays valid
// while the output device or the audio library changes, the SoundEngine reloads it then
class Sound final : public Resource {
    NOCOPY_NOMOVE(Sound)
    friend class SoundEngine;

   public:
    ~Sound() override;

    // rebuild with a new path (or reload with the same path)
    void rebuild(std::string_view newFilePath = "", bool async = false);

    void setPositionUS(u64 us);
    inline void setPositionMS(u32 ms) { return this->setPositionUS(ms * 1000ULL); };
    inline void setPositionS(f64 secs) {
        return this->setPositionUS(static_cast<u64>(std::round(secs * (1000. * 1000.))));
    };

    // `preservePitch`: a time-stretch keeps the pitch while the speed changes the tempo, otherwise the pitch follows the
    // speed (streams only)
    void setSpeed(float speed, bool preservePitch);
    void setPitch(float pitch);
    // 0 is the file's own
    void setFrequency(float frequency);
    void setPan(float pan);
    void setLoop(bool loop);

    // NOTE: this will also update currently playing handle(s) for this sound
    void setBaseVolume(float volume);
    [[nodiscard]] constexpr float getBaseVolume() const { return this->fBaseVolume; }

    [[nodiscard]] f64 getPositionPct() const { return Mc::clamp<f64>(getPositionS() / getLengthS(), 0.0f, 1.0f); }

    // as the backend last reported it, which moves in steps of its output buffer (smoothing is up to the caller)
    [[nodiscard]] u64 getPositionUS() const;
    [[nodiscard]] inline u32 getPositionMS() const { return (this->getPositionUS() + 500) / 1000; }
    [[nodiscard]] inline f64 getPositionS() const { return static_cast<f64>(this->getPositionUS()) / (1000. * 1000.); }

    [[nodiscard]] u64 getLengthUS() const;
    [[nodiscard]] inline u32 getLengthMS() const { return (this->getLengthUS() + 500) / 1000; }
    [[nodiscard]] inline f64 getLengthS() const { return static_cast<f64>(this->getLengthUS()) / (1000. * 1000.); }

    [[nodiscard]] float getFrequency() const;
    [[nodiscard]] float getPan() const;
    [[nodiscard]] float getSpeed() const;
    [[nodiscard]] float getPitch() const;

    [[nodiscard]] bool isPlaying() const;
    [[nodiscard]] bool isFinished() const;

    [[nodiscard]] constexpr bool isStream() const { return this->bStream; }
    [[nodiscard]] constexpr bool isLooped() const { return this->bIsLooped; }
    [[nodiscard]] constexpr bool isOverlayable() const { return this->bIsOverlayable; }

    Sound *asSound() override { return this; }
    [[nodiscard]] const Sound *asSound() const override { return this; }

   protected:
    void init() override;
    void initAsync() override;
    void destroy() override;

   private:
    Sound(SoundEngine &owner, std::string filepath, bool stream, bool overlayable, bool loop);

    SoundEngine &owner;
    // what the library made of the file (null while it isn't loaded, which isReady() says)
    Mc::unique_ptr<SoundSource> source;

    f64 fLastPlayTime{0.0};  // when it last started playing (see SoundEngine::play())

    // persistent across all plays for the sound object, only modifiable by setBaseVolume
    float fBaseVolume{1.0f};

    bool bStream;
    bool bIsLooped;
    bool bIsOverlayable;

    bool bIgnored{false};  // early check for audio file validity

    // so that we don't change the filepath for a possibly currently-async-loading file when rebuilding, and only set it on the next load
    struct RebuildInfo;
    Mc::unique_ptr<RebuildInfo> rebuildInfo;

    std::string takeRebuildPath();
    static bool isValidAudioFile(std::string_view filePath, std::string_view fileExt);
};
