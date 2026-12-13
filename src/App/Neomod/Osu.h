#pragma once
// Copyright (c) 2015, PG, All rights reserved.
#include "BaseEnvironment.h"

#include "App.h"
#include "Registration.h"
#include "MouseListener.h"
#include "Touch.h"
#include "Rect.h"
#include "SyncStoptoken.h"

#include <atomic>
#include <vector>
#include <array>

// TODO: refactor everything in src/App/Neomod to be under the neomod namespace
class ThumbnailManager;
class MusicTrack;
class PreviewTrackManager;
class BeatmapInstaller;
class ConVar;
class Image;
class McFont;
class RenderTarget;

struct Skin;
class BGImageHandler;
class ModFPoSu;
class BeatmapInterface;
class LiveScore;
class UpdateHandler;
class UserCard;
class Database;
struct FinishedScore;
#ifndef UTIL_MD5HASH_H
#if defined(__GNUC__) && !defined(__clang__) && (defined(__MINGW32__) || defined(__MINGW64__))
struct MD5String;
struct MD5Hash;
#else
struct alignas(sizeof(void *) * 2) MD5Hash;
struct alignas(sizeof(void *) * 2) MD5String;
#endif
#endif

namespace Replay {
enum KeyFlags : uint8_t;
}
namespace MapExporter {
class Queue;
}
using GameplayKeys = Replay::KeyFlags;

#ifndef CONVAR_H
enum class CvarEditor : uint8_t;
#endif

struct UI;
extern UI *ui;

class Osu final : public App, public MouseListener, public TouchListener {
    NOCOPY_NOMOVE(Osu)
   public:
    Osu();

   private:
    struct GlobalOsuCtorDtorThing {
        NOCOPY_NOMOVE(GlobalOsuCtorDtorThing)
       public:
        GlobalOsuCtorDtorThing() = delete;
        GlobalOsuCtorDtorThing(Osu *optr);
        ~GlobalOsuCtorDtorThing();
    };

    // make sure the global "osu" name is created first and destroyed last... funny way to do it, but it works
    // so we don't have to break the compile barrier and do "osu = nullptr" in Engine.cpp
    GlobalOsuCtorDtorThing global_osu_;

    // clang-format off
    enum ResolutionRequestFlags : uint8_t {
        R_NOT_PENDING =             1u << 0,
        R_ENGINE =                  1u << 1,
        R_CV_RESOLUTION =           1u << 2,
        R_CV_LETTERBOXED_RES =      1u << 3,
        R_CV_LETTERBOXING =         1u << 4,
        R_CV_WINDOWED_RESOLUTION =  1u << 5,
        R_MISC_MANUAL =             1u << 6
    };
    friend constexpr bool is_flag(Osu::ResolutionRequestFlags /**/);

    // clang-format on
   public:
    /////////////////////////////////////////////////
    // BASE CLASS OVERRIDES ACCESSIBLE FROM ENGINE //
    /////////////////////////////////////////////////

    ~Osu() override;

    void draw() override;
    void update() override;

    // playing, or in the present test (which paces frames like gameplay)
    [[nodiscard]] bool isInGameplay() const override;
    [[nodiscard]] forceinline bool isInUnpausedGameplay() const override { return isInPlayModeAndNotPaused(); }

    void onKeyDown(KeyboardEvent &e) override;
    void onKeyUp(KeyboardEvent &e) override;

    void onButtonChange(ButtonEvent &ev) override;

    void onFingerPressed(Finger finger) override;
    void onFingerReleased(Finger finger) override;
    void onFingerMoved(Finger finger) override;

    forceinline void onResolutionChanged(vec2 newResolution) override {
        doResolutionChange(newResolution, ResolutionRequestFlags::R_ENGINE);
    }
    void onDPIChanged() override;

    inline void onFocusGained() override { this->focusChangePending = 1; }
    inline void onFocusLost() override { this->focusChangePending = 0; }
    inline void onRestored() override {}
    void onMinimized() override;
    bool onShutdown() override;

    [[nodiscard]] Sound *getSound(ActionSound action) const override;
    void showNotification(const NotificationInfo &info) override;

    /////////////////////////////////////////////////////
    // CUSTOM METHODS/MEMBERS INACCESSIBLE FROM ENGINE //
    /////////////////////////////////////////////////////

    static inline const vec2 osuBaseResolution{640.0f, 480.0f};
    static inline float rawUIScale{1.f};

    static float getRectScaleToFitResolution(vec2 size, vec2 resolution);
    static float getRectScaleToFillResolution(vec2 size, vec2 resolution);
    static float getRectScale(vec2 size, float osuSize);
    static float getImageScaleToFitResolution(const Image *img, vec2 resolution);
    static float getImageScaleToFillResolution(const Image *img, vec2 resolution);
    static float getImageScale(const Image *img, float osuSize);
    static float getUIScale(float osuSize);
    static float getUIScale();                                  // NOTE: includes premultiplied dpi scale!
    static inline float getRawUIScale() { return rawUIScale; }  // equivalent to cv::ui_scale.getFloat()
    [[nodiscard]] inline bool UIReady() const { return !!this->ui_memb && this->bUILoaded; };

    void doResolutionChange(vec2 newResolution, ResolutionRequestFlags src);

    // just_played: it was a play of the player, not a replay or a spectated one
    void onPlayEnd(const FinishedScore &score, bool quit = true, bool just_played = false);

    void reloadMapInterface();
    void reloadSkin() { this->onSkinReload(); }
    // packs the current skin into an .osk in the exports folder (without blocking), and toasts about how it went.
    // an empty name gets one made up
    void exportSkin(std::string_view name = {});
    void saveEverything();

    // threading-related
    [[nodiscard]] bool isInPlayModeAndNotPaused() const;

    [[nodiscard]] inline bool shouldPauseBGThreads() const {
        return this->pause_bg_threads.load(std::memory_order_acquire);
    }
    inline void setShouldPauseBGThreads(bool pause) { this->pause_bg_threads.store(pause, std::memory_order_release); }

    [[nodiscard]] inline McRect getVirtScreenRect() const { return this->internalRect; }
    [[nodiscard]] inline vec2 getVirtScreenSize() const { return this->internalRect.getSize(); }
    [[nodiscard]] inline int getVirtScreenWidth() const { return (int)this->internalRect.getWidth(); }
    [[nodiscard]] inline int getVirtScreenHeight() const { return (int)this->internalRect.getHeight(); }
    // the window rect the internal resolution is drawn into (letterboxed, fitted or stretched), in whole pixels
    [[nodiscard]] McRect getVirtScreenViewport() const;

    [[nodiscard]] inline UserCard *getUserButton() const { return this->userButton.get(); }
    [[nodiscard]] inline BGImageHandler *getBackgroundImageHandler() const {
        return this->backgroundImageHandler.get();
    }

    [[nodiscard]] inline ModFPoSu *getFPoSu() const { return this->fposu.get(); }
    [[nodiscard]] inline LiveScore *getScore() const { return this->score.get(); }
    [[nodiscard]] inline UpdateHandler *getUpdateHandler() const { return this->updateHandler.get(); }
    [[nodiscard]] inline BeatmapInterface *getMapInterface() const { return this->map_iface.get(); }
    [[nodiscard]] inline MusicTrack *getMusicTrack() const { return this->musicTrack.get(); }
    [[nodiscard]] inline ThumbnailManager *getThumbnailManager() const { return this->thumbnailManager.get(); }
    [[nodiscard]] inline PreviewTrackManager *getPreviewTrackManager() const { return this->previewTrackManager.get(); }
    [[nodiscard]] inline MapExporter::Queue *getMapExports() const { return this->mapExports.get(); }
    [[nodiscard]] inline BeatmapInstaller *getBeatmapInstaller() const { return this->beatmapInstaller.get(); }
    [[nodiscard]] inline RenderTarget *getBackBuffer() const { return this->backBuffer; }
    [[nodiscard]] inline RenderTarget *getPlayfieldBuffer() const { return this->playfieldBuffer; }
    [[nodiscard]] inline RenderTarget *getSliderFrameBuffer() const { return this->sliderFrameBuffer; }
    [[nodiscard]] inline RenderTarget *getMainMenuFramebuffer() const {
        if constexpr(Env::cfg(OS::WASM))
            return this->sliderFrameBuffer;
        else
            return this->AAFrameBuffer;
    }
    [[nodiscard]] inline RenderTarget *getFrameBuffer() const { return this->frameBuffer; }
    [[nodiscard]] inline RenderTarget *getFrameBuffer2() const { return this->frameBuffer2; }
    [[nodiscard]] inline McFont *getTitleFont() const { return this->titleFont; }
    [[nodiscard]] inline McFont *getSubTitleFont() const { return this->subTitleFont; }
    [[nodiscard]] inline McFont *getSongBrowserFont() const { return this->songBrowserFont; }
    [[nodiscard]] inline McFont *getSongBrowserFontBold() const { return this->songBrowserFontBold; }
    [[nodiscard]] inline McFont *getFontIcons() const { return this->fontIcons; }
    [[nodiscard]] inline const Skin *getSkin() const { return this->skin.get(); }
    [[nodiscard]] inline Skin *getSkinMutable() { return this->skin.get(); }

    [[nodiscard]] static float getDifficultyMultiplier();
    [[nodiscard]] static float getCSDifficultyMultiplier();
    [[nodiscard]] float getScoreMultiplier() const;
    [[nodiscard]] float getAnimationSpeedMultiplier() const;

    [[nodiscard]] bool getModAuto() const;
    [[nodiscard]] bool getModAutopilot() const;
    [[nodiscard]] bool getModRelax() const;
    [[nodiscard]] bool getModSpunout() const;
    [[nodiscard]] bool getModTarget() const;
    [[nodiscard]] bool getModScorev2() const;
    [[nodiscard]] bool getModFlashlight() const;
    [[nodiscard]] bool getModNF() const;
    [[nodiscard]] bool getModHD() const;
    [[nodiscard]] bool getModHR() const;
    [[nodiscard]] bool getModEZ() const;
    [[nodiscard]] bool getModSD() const;
    [[nodiscard]] bool getModSS() const;
    [[nodiscard]] bool getModTD() const;
    [[nodiscard]] bool getModDT() const;
    [[nodiscard]] bool getModNC() const;
    [[nodiscard]] bool getModHT() const;
    [[nodiscard]] bool getModTraceable() const;
    [[nodiscard]] bool getModFreezeFrame() const;
    [[nodiscard]] bool getModDKS() const;

    [[nodiscard]] static bool isDiscordActivity();
    [[nodiscard]] static bool isKioskMode();
    [[nodiscard]] static bool isBleedingEdge();
    [[nodiscard]] constexpr bool isInPlayMode() const { return this->bIsPlayingASelectedBeatmap; }
    [[nodiscard]] inline bool isSkinLoading() const {
        return this->bSkinLoadScheduled ||
               (this->skin && this->skinScheduledToLoad && this->skin.get() != this->skinScheduledToLoad);
    }

    [[nodiscard]] inline bool isSeeking() const { return this->bSeeking; }
    [[nodiscard]] inline bool isSeekKeyDown() const { return this->bSeekKey; }
    [[nodiscard]] inline u32 getQuickSaveTimeMS() const { return this->iQuickSaveMS; }

    // open the ranking screen for a score once its beatmap is in the db. used for command-line score
    // imports (e.g. the website's score-preview link), where the beatmap may still be installing from a
    // .osz passed alongside the replay, or the db may still be loading. polled in update().
    void openScoreScreenWhenReady(const FinishedScore &score);
    [[nodiscard]] inline bool isScoreOpenPending() const { return !!this->pendingScoreOpen; }

    // shows a place in a map in the editor: `timestamp` is an osu! one, mm:ss:mmm with the combo numbers for the
    // objects to select in parentheses or without any. the map is the one with `md5`, downloaded first if it isn't
    // installed (polled in update()); without an md5, the one open in the editor or else the selected one
    void openEditorLink(const MD5Hash &md5, std::string timestamp);

    [[nodiscard]] bool slidersRenderDynamically()
        const;  // certain mods or actions require Sliders to render dynamically
                // (e.g. wobble or the CS override slider)

    void updateMods();
    void updateCursorVisibility();
    void updateConfineCursor();
    void updateMouseViewport();
    void updateWindowsKeyDisable();

    // im not sure why this is a change callback but im too scared to change it at this point
    inline void updateModsForConVarTemplate(float /*oldValue*/, float /*newValue*/) { this->updateMods(); }

    void rebuildRenderTargets();
    void reloadFonts();
    // loads the CJK fallback font (downloading it first) when the language or cv::prefer_cjk needs one
    void loadCJKFont();

    void openURLWithNotification(std::string_view url) const;

    // callbacks
    void onWindowedResolutionChanged(std::string_view args);
    void onFSResChanged(std::string_view args);
    void onFSLetterboxedResChanged(std::string_view args);

    void onSkinReload();
    void onSkinChange(std::string_view newValue);
    void updateAnimationSpeed();

    void onSpeedChange(float speed);

    void onPlayfieldChange();

    void onUIScaleChange(float oldValue, float newValue);
    void onUIScaleToDPIChange(float oldValue, float newValue);
    void onLetterboxingChange(float oldValue, float newValue);

    void onGameplayKey(u8 keys, bool down, u64 timestamp);

    void onUserCardChange(std::string_view new_username);

    // whether the app lets an editor change the convar right now (what the convar policy goes by)
    [[nodiscard]] static bool isConVarEditable(const ConVar &cvar, CvarEditor editor);

   private:
    static float getUIScale(vec2 resolution);
    float prevUIScale{1.f};  // hack-ish dpi change reload check

    // (see ConVarHandler::Policy)
    static bool globalAllowConVarWrite(const ConVar &cvar, CvarEditor editor);
    static void globalOnConVarChange(const ConVar &cvar);

    // NOTE: unique_ptrs are destroyed in reverse order of declaration in header

    // database instance
    std::unique_ptr<Database> db_memb{nullptr};

    // user interface
    friend struct UI;
    std::unique_ptr<UI> ui_memb{nullptr};

    bool bUILoaded{false};

    void doDeferredInitTasks();
    // defer some things to post-construction on the first update tick so that we're fully initialized
    bool bFirstUpdateTasksDone{false};

    void doChangeFocus(bool focused);
    int focusChangePending{-1};  // 0 == lose focus, 1 == gain focus

    // interfaces (other)
    std::unique_ptr<Skin> skin{nullptr};
    std::unique_ptr<MusicTrack> musicTrack{nullptr};  // (before the map interface, which plays on it)
    std::unique_ptr<BeatmapInterface> map_iface{nullptr};
    std::unique_ptr<UpdateHandler> updateHandler{nullptr};
    std::unique_ptr<ThumbnailManager> thumbnailManager{nullptr};
    std::unique_ptr<PreviewTrackManager> previewTrackManager{nullptr};
    std::unique_ptr<MapExporter::Queue> mapExports{nullptr};
    std::unique_ptr<BeatmapInstaller> beatmapInstaller{nullptr};
    std::unique_ptr<UserCard> userButton{nullptr};
    std::unique_ptr<BGImageHandler> backgroundImageHandler{nullptr};
    std::unique_ptr<LiveScore> score{nullptr};
    std::unique_ptr<ModFPoSu> fposu{nullptr};

    // imports .osk files dropped into skins/
    Mc::Registration skinsWatch;
    // reloads the skin on file change
    Mc::Registration skinFilesWatch;

    // rendering
    RenderTarget *backBuffer{nullptr};
    RenderTarget *playfieldBuffer{nullptr};
    RenderTarget *sliderFrameBuffer{nullptr};
    RenderTarget *AAFrameBuffer{nullptr};  // not created on WASM to save memory
    RenderTarget *frameBuffer{nullptr};
    RenderTarget *frameBuffer2{nullptr};

    McRect internalRect{0.f};

    // i don't like how these have to be public, but it's too annoying to change for now.
    // public members just mean their values can get rugpulled from under your feet at any moment,
    // and make it more annoying to find everywhere its actually changed

    // mods
    // public because of many external access
   public:
    bool bModAutoTemp{false};  // when ctrl+clicking a map, the auto mod should disable itself after the map finishes

    // XXX: dirty
    float fQuickRetryTime{0.f};
    bool bQuickRetryDown{false};
    bool bSkinLoadScheduled{false};
    Skin *skinScheduledToLoad{nullptr};

   private:
    u64 mainFingerID{0};
    std::array<u64, 4> fingerMappings{};

    bool bF1{false};
    bool bUIToggleCheck{false};
    bool bScoreboardToggleCheck{false};
    bool bSeekKey{false};
    bool bSeeking{false};

   public:  // public due to BeatmapInterface access
    u32 iQuickSaveMS{0};

   private:
    // global resources
    std::vector<McFont *> fonts;
    McFont *titleFont{nullptr};
    McFont *subTitleFont{nullptr};
    McFont *fontIcons{nullptr};
    McFont *songBrowserFont{nullptr};
    McFont *songBrowserFontBold{nullptr};

    // replay

    // a score awaiting its beatmap to land in the db before its ranking screen is shown (see
    // openScoreScreenWhenReady + the poll in update()); null when nothing is pending
    std::unique_ptr<FinishedScore> pendingScoreOpen{nullptr};

    // an editor link awaiting its map (see openEditorLink()); null when nothing is pending
    struct PendingEditorLink;
    std::unique_ptr<PendingEditorLink> pendingEditorLink;

   public:
    std::string watched_user_name;
    i32 watched_user_id{0};

    // custom
   private:
    ResolutionRequestFlags last_res_change_req_src{ResolutionRequestFlags::R_NOT_PENDING};
    std::atomic<bool> pause_bg_threads{false};
    bool bScheduleEndlessModNextBeatmap{false};
    bool bWasBossKeyPaused{false};
    // the cv::skin value the scheduled skin loads for (a random skin is named after the one it picked)
    std::string skinScheduledFor;
    bool bSkinLoadWasReload{false};
    bool bSkinFilesChanged{false};
    bool bFontReloadScheduled{false};
    u32 cjkFontTransfer{0};  // TransferOverlay row while the CJK font downloads, 0 otherwise
    Sync::stop_source cjkFontCancel;

    friend class BeatmapInterface;
    bool bIsPlayingASelectedBeatmap{false};

    [[nodiscard]] static std::string getDefaultFallbackOsuFolder();

    // internal audio setup
    void setupAudio();
    void audioRestartCallbackBefore();
    void audioRestartCallbackAfter();

    // for audio restart callbacks
    Mc::Registration audioDeviceListener;
};

MAKE_FLAG_ENUM(Osu::ResolutionRequestFlags)

extern Osu *osu;
