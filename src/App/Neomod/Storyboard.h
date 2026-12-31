#pragma once
// Copyright (c) 2025, kiwec, All rights reserved.
#include "types.h"
#include "AsyncCancellable.h"
#include "AsyncTypes.h"
#include "MD5Hash.h"
#include "Rect.h"
#include "StaticPImpl.h"
#include "Vectors_fwd.h"
#include "UniquePtr.h"
#include "Span.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class DatabaseBeatmap;
namespace neomod {
class BeatmapFile;
namespace HitSoundUtils {
struct ResolvedHitSound;
}
}  // namespace neomod

// see https://osu.ppy.sh/wiki/en/Storyboard/Scripting
class Storyboard {
    NOCOPY_NOMOVE(Storyboard)
   public:
    // in drawing order
    // everything up to FOREGROUND goes below the hitobjects
    enum class Layer : u8 { BACKGROUND, FAIL, PASS, FOREGROUND, OVERLAY, COUNT };

    struct SpriteState {
        vec2 pos;
        vec2 scale;
        f32 rotation;  // radians, clockwise
        vec3 colour;   // 0 to 1
        f32 alpha;
        bool flipH;
        bool flipV;
        bool additive;
        u32 frame;
    };

    struct HitSound {
        u8 normalSet;
        u8 additionSet;
        u8 additions;
        u16 index;
    };

    // skinDirs: where the skin looks for its elements, first match first (for UseSkinSprites)
    Storyboard(std::string folder, std::string_view osuFile, std::string_view osbFile, std::string backgroundFile,
               Mc::span<const std::string> skinDirs);
    ~Storyboard();

    // "Artist - Title (Creator).osb" as named by the .osu file, or else the first .osb in the folder
    [[nodiscard]] static std::string findOsbFile(std::string_view folder, const neomod::BeatmapFile &osu);
    // a .osu file with only what its storyboard depends on: while this stays the same, so does the storyboard
    [[nodiscard]] static std::shared_ptr<const std::vector<u8>> extractFrom(const neomod::BeatmapFile &osu);

    [[nodiscard]] bool isEmpty() const;

    [[nodiscard]] bool replacesBackground() const;
    [[nodiscard]] vec2 getBackgroundOffset() const;

    [[nodiscard]] uSz getNumSprites() const;
    [[nodiscard]] uSz getNumSamples() const;
    [[nodiscard]] std::optional<SpriteState> getSpriteState(uSz sprite, f64 time) const;
    // when a sprite is shown, from its first visible command to the end of its last
    [[nodiscard]] std::pair<f64, f64> getSpriteSpan(uSz sprite) const;
    // when the storyboard's commands and samples start and end as written (loops not repeated), if it has any
    [[nodiscard]] std::optional<std::pair<f64, f64>> getTimeSpan() const;
    // the files load() loads for a sprite's frame and for a sample ("" if there's none)
    [[nodiscard]] std::string_view getImageFile(uSz sprite, u32 frame = 0) const;
    [[nodiscard]] std::string_view getSampleFile(uSz sample) const;

    // each one includes the ones before it. only scores need the hash, which reads every file again
    enum class Load : u8 { IMAGES, SAMPLES, HASH };
    void load(Load what);
    [[nodiscard]] bool isReady() const;

    [[nodiscard]] MD5Hash getHash();

    void update(f64 time, bool passing, bool seeked);
    void onHitSound(HitSound sound, f64 time);
    // an object was hit, which played these sounds
    void onHit(Mc::span<const neomod::HitSoundUtils::ResolvedHitSound> sounds, f64 time);

    struct View {
        // where the 640x480 storyboard area goes: scaled to its height, centered across its width
        McRect screen;
        vec2 pivot{0.f};
        bool flipX{false};
        bool flipY{false};
        f32 rotation{0.f};
        f32 alpha{1.f};
        f32 brightness{1.f};

        void transform() const;
    };
    // the View::screen that lines up with a playfield drawn at osu!px * scale + offset
    [[nodiscard]] static McRect screenAround(vec2 playfieldOffset, f32 scale);

    void draw(Layer first, Layer last, const View &view) const;

    struct Impl;

   private:
    StaticPImpl<Impl, 1000> impl;
};

// reads the storyboard of a map and loads its files in the background
class StoryboardLoader {
    NOCOPY_NOMOVE(StoryboardLoader)
   public:
    StoryboardLoader();
    ~StoryboardLoader();

    // drops what it was loading and starts on this map. pass osuFile to use that instead of the .osu file on disk
    void start(const DatabaseBeatmap &map, std::shared_ptr<const std::vector<u8>> osuFile, Storyboard::Load what,
               Lane lane);
    void cancel();
    [[nodiscard]] bool isLoading() const;
    // call this every frame. returns the storyboard once it's ready to draw (null if the map has none), else nullopt
    [[nodiscard]] std::optional<Mc::unique_ptr<Storyboard>> finish();

   private:
    Async::CancellableHandle<Mc::unique_ptr<Storyboard>> reading;
    Mc::unique_ptr<Storyboard> loading;
    Storyboard::Load what{Storyboard::Load::IMAGES};
};
