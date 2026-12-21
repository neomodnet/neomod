#pragma once
#include "types.h"

class GameplayInterpolator {
   public:
    GameplayInterpolator() = default;
    virtual ~GameplayInterpolator() = default;

    GameplayInterpolator(const GameplayInterpolator &) = default;
    GameplayInterpolator &operator=(const GameplayInterpolator &) = default;
    GameplayInterpolator(GameplayInterpolator &&) noexcept = default;
    GameplayInterpolator &operator=(GameplayInterpolator &&) noexcept = default;

    virtual f64 update(f64 rawPositionMS, f64 currentTime, f64 playbackSpeed, bool isPlaying) = 0;
    // starts over from this position, for a jump the source made (a seek, a loop, a new voice)
    virtual void reset(f64 rawPositionMS, f64 currentTime) = 0;

    // types correspond to cv::interpolate_music_pos
    [[nodiscard]] virtual int getType() const = 0;
};

// Playback interpolator used by McOsu
class McOsuInterpolator : public GameplayInterpolator {
   public:
    f64 update(f64 rawPositionMS, f64 currentTime, f64 playbackSpeed, bool isPlaying) override;
    void reset(f64 rawPositionMS, f64 currentTime) override;

    [[nodiscard]] inline int getType() const override { return 2; }

   private:
    f64 fInterpolatedMusicPos{0.0};
    f64 fLastAudioTimeAccurateSet{0.0};
    f64 fLastRealTimeForInterpolationDelta{0.0};
};

// Playback interpolator used by osu-framework (LLM'd to C++)
class TachyonInterpolator : public GameplayInterpolator {
   public:
    f64 update(f64 rawPositionMS, f64 currentTime, f64 playbackSpeed, bool isPlaying) override;
    void reset(f64 rawPositionMS, f64 currentTime) override;

    [[nodiscard]] inline int getType() const override { return 3; }

   private:
    static constexpr f64 fAllowableErrorMilliseconds{1000.0 / 60 * 2};
    static constexpr f64 fDriftRecoveryHalfLife{50.0};
    bool fIsInterpolating{false};
    f64 fInterpolatedMusicPos{0.0};
    f64 fLastAudioTimeAccurateSet{0.0};
    f64 fLastRealTimeForInterpolationDelta{0.0};
};
