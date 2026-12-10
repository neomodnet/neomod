// Copyright (c) 2015, PG, All rights reserved.
#include "Osu.h"

#include "Accounts.h"
#include "ContainerRanges.h"
#include "BeatmapInstaller.h"
#include "Migrations.h"
#include "MusicTrack.h"
#include "PreviewTrackManager.h"
#include "ThumbnailManager.h"
#include "BackgroundImageHandler.h"
#include "Bancho.h"
#include "BanchoNetworking.h"
#include "BeatmapInterface.h"
#include "GameplayJudge.h"
#include "CBaseUIScrollView.h"
#include "CBaseUISlider.h"
#include "CBaseUITextbox.h"
#include "Chat.h"
#include "OsuConVars.h"
#include "ConVarHandler.h"
#include "MakeDelegateWrapper.h"
#include "Console.h"
#include "Database.h"
#include "DatabaseBeatmap.h"
#include "DirectoryWatcher.h"
#include "DiscordInterface.h"
#include "Downloader.h"
#include "EditorScreen.h"
#include "Engine.h"
#include "File.h"
#include "Font.h"
#include "RuntimePlatform.h"
#include "Sound.h"
#include "Environment.h"
#include "Paths.h"
#include "GameRules.h"
#include "HUD.h"
#include "HitObjects.h"
#include "Icons.h"
#include "OsuKeyBinds.h"
#include "KeyBindings.h"
#include "Keyboard.h"
#include "KeyboardEvent.h"
#include "ReplayFile.h"
#include "Lobby.h"
#include "MainMenu.h"
#include "MapFetcher.h"
#include "ModFPoSu.h"
#include "ModSelector.h"
#include "Mouse.h"
#include "NotificationOverlay.h"
#include "OptionsOverlay.h"
#include "OsuDirectScreen.h"
#include "Overrides.h"
#include "Parsing.h"
#include "PauseOverlay.h"
#include "SettingsImporter.h"
#include "Profiler.h"
#include "PromptOverlay.h"
#include "RankingScreen.h"
#include "RenderTarget.h"
#include "ResourceManager.h"
#include "RichPresence.h"
#include "RoomScreen.h"
#include "Shader.h"
#include "Skin.h"
#include "SkinArchive.h"
#include "MapExporter.h"
#include "AsyncPPCalculator.h"
#include "AsyncPool.h"
#include "AsyncIOHandler.h"
#include "SongBrowser/VolNormalization.h"
#include "DiffCalc/BatchDiffCalc.h"
#include "SongBrowser/SongBrowser.h"
#include "SoundEngine.h"
#include "SpectatorScreen.h"
#include "TooltipOverlay.h"
#include "TransferOverlay.h"
#include "Touch.h"
#include "UI.h"
#include "UIContextMenu.h"
#include "UIModSelectorModButton.h"
#include "UIStyle.h"
#include "UIUserContextMenu.h"
#include "UpdateHandler.h"
#include "UserCard.h"
#include "UserStatsScreen.h"
#include "VolumeOverlay.h"
#include "Logging.h"
#include "NetworkHandler.h"
#include "SString.h"
#include "SyncStoptoken.h"
#include "Graphics.h"
#include "i18n.h"

#include "score.h"
#include "NeomodEnvInterop.h"
#include "Algorithms.h"

#include <atomic>
#include <bit>
#include <cmath>
#include <limits>
#include <memory>

using namespace flags::operators;

Osu *osu{nullptr};

// prevents changing gameplay convars while playing multi
bool Osu::isConVarEditable(const ConVar &cvar, CvarEditor editor) {
    // Only SERVER can edit GAMEPLAY cvars during multiplayer matches
    return !cvar.isFlagSet(cv::GAMEPLAY) || !BanchoState::is_playing_a_multi_map() || editor == CvarEditor::SERVER;
}

bool Osu::globalAllowConVarWrite(const ConVar &cvar, CvarEditor editor) {
    if(isConVarEditable(cvar, editor)) return true;

    debugLog("Can't edit {:s} while in a multiplayer match.", cvar.getName());
    return false;
}

// disables score submission when a convar that scores depend on has changed, no matter what changed it
void Osu::globalOnConVarChange(const ConVar &cvar) {
    // prevents score submission when/if a protected convar is changed during gameplay
    if(cvar.isProtected() && likely(osu->map_iface)) {
        osu->map_iface->is_submittable = false;
    }

    if(cvar.isFlagSet(cv::GAMEPLAY)) {
        // Regardless of the editor, changing GAMEPLAY cvars in the middle of a map
        // will result in an invalid replay. Set it as cheated so the score isn't saved.
        if(osu->isInPlayMode()) {
            debugLog("{:s} affects gameplay: won't submit score.", cvar.getName());
        }
        // maybe an impossible scenario for this to be NULL here but just checking anyways
        if(auto *liveScore = osu->getScore(); !!liveScore) {
            liveScore->setCheated();
        }
    }
}

Osu::GlobalOsuCtorDtorThing::GlobalOsuCtorDtorThing(Osu *optr) { osu = optr; }
Osu::GlobalOsuCtorDtorThing::~GlobalOsuCtorDtorThing() { osu = nullptr; }

struct Osu::PendingEditorLink {
    MapFetcher fetcher;
    std::string timestamp;
};

// whether an editor link can open now, telling the user if not: not from a play, a room or anywhere else the editor
// taking over the music would get in the way
static bool canOpenEditorLink() {
    // the song browser also picks a room's map
    if(!BanchoState::is_in_a_multi_room() &&
       (ui->getEditorScreen()->isVisible() || ui->getSongBrowser()->isVisible() || ui->getMainMenu()->isVisible())) {
        return true;
    }
    ui->getNotificationOverlay()->addToast(_("Editor links open from the main menu, the song browser and the editor."),
                                           INFO_TOAST);
    return false;
}

Osu::Osu()
    : App(),
      MouseListener(),
      global_osu_(this),
      musicTrack(std::make_unique<MusicTrack>()),
      map_iface(std::make_unique<BeatmapInterface>(*this->musicTrack)),
      score(std::make_unique<LiveScore>(false)) {
    // global cvar callbacks will be removed in destructor
    cvars().setPolicy({.allowWrite = Osu::globalAllowConVarWrite, .onValueChanged = Osu::globalOnConVarChange});

    // create cache dir, with migration for old versions
    {
        const std::string &cacheDir = Mc::Paths::cache();
        Environment::createDirectory(cacheDir);
        if(Environment::directoryExists(Mc::Paths::data() + "/avatars")) {
            Environment::renameFile(Mc::Paths::data() + "/avatars", cacheDir + "/avatars");
        }
        Environment::createDirectory(cacheDir + "/avatars");
        Environment::createDirectory(cacheDir + "/thumbs");
    }

    // create directories we will assume already exist later on
    Environment::createDirectory(Mc::Paths::cfg());
    Environment::createDirectory(Mc::Paths::maps());
    Environment::createDirectory(Mc::Paths::replays());
    Environment::createDirectory(Mc::Paths::screenshots());
    Environment::createDirectory(Mc::Paths::skins());

    // added first so that a press taken as a new key binding is consumed before reaching the ui
    mouse->addListener(this, true);
    touch->addListener(this);

    // set default fullscreen/letterboxed/windowed resolutions to match reality
    {
        const auto def_res = env->getNativeScreenSize();
        std::string def_res_str = fmt::format("{:.0f}x{:.0f}", def_res.x, def_res.y);
        cv::resolution.setDefaultString(def_res_str);
        cv::letterboxed_resolution.setDefaultString(def_res_str);

        const auto def_windowed_res = env->getWindowSize();
        std::string def_windowed_res_str = fmt::format("{:.0f}x{:.0f}", def_windowed_res.x, def_windowed_res.y);
        cv::windowed_resolution.setDefaultString(def_windowed_res_str);
    }

    // convar callbacks
    cv::resolution.setCallback(SA::MakeDelegate<&Osu::onFSResChanged>(this));
    cv::letterboxed_resolution.setCallback(SA::MakeDelegate<&Osu::onFSLetterboxedResChanged>(this));
    cv::windowed_resolution.setCallback(SA::MakeDelegate<&Osu::onWindowedResolutionChanged>(this));
    cv::animation_speed_override.setCallback(SA::MakeDelegate<&Osu::updateAnimationSpeed>(this));
    cv::ui_scale.setCallback(SA::MakeDelegate<&Osu::onUIScaleChange>(this));
    cv::ui_scale_to_dpi.setCallback(SA::MakeDelegate<&Osu::onUIScaleToDPIChange>(this));
    cv::letterboxing.setCallback(SA::MakeDelegate<&Osu::onLetterboxingChange>(this));
    cv::letterboxing_offset_x.setCallback(SA::MakeDelegate<&Osu::updateMouseViewport>(this));
    cv::letterboxing_offset_y.setCallback(SA::MakeDelegate<&Osu::updateMouseViewport>(this));
    cv::resolution_keep_aspect_ratio.setCallback(SA::MakeDelegate<&Osu::updateMouseViewport>(this));
    cv::confine_cursor.setCallback(SA::MakeDelegate<&Osu::updateConfineCursor>(this));
    cv::osu_folder.setCallback([](std::string_view oldString, std::string_view newString) -> void {
        std::string normalized = Environment::normalizeDirectory(std::string{newString});
        if(SString::is_wspace_only(normalized)) {
            if(!SString::is_wspace_only(oldString)) {
                // don't allow making it empty if it wasn't already empty
                normalized = oldString;
            } else {
                // if it was empty, reset it to some sane default
                normalized = Osu::getDefaultFallbackOsuFolder();
            }
        }
        cv::osu_folder.setValue(normalized, false);
        if(osu && osu->UIReady()) ui->getOptionsOverlay()->updateOsuFolderTextbox(normalized);
    });

    // renderer
    this->internalRect = engine->getScreenRect();

    this->backBuffer =
        resourceManager->createRenderTarget(0, 0, this->getVirtScreenWidth(), this->getVirtScreenHeight());
    this->playfieldBuffer = resourceManager->createRenderTarget(0, 0, 64, 64);
    this->sliderFrameBuffer =
        resourceManager->createRenderTarget(0, 0, this->getVirtScreenWidth(), this->getVirtScreenHeight());
    if constexpr(!Env::cfg(OS::WASM))
        this->AAFrameBuffer = resourceManager->createRenderTarget(0, 0, this->getVirtScreenWidth(),
                                                                  this->getVirtScreenHeight(), MultisampleType::X4);
    this->frameBuffer = resourceManager->createRenderTarget(0, 0, 64, 64);
    this->frameBuffer2 = resourceManager->createRenderTarget(0, 0, 64, 64);

    // load a few select subsystems very early
    this->db_memb = std::make_unique<Database>();  // global database instance (sets global "db" pointer in ctor)
    // (before the ui, whose volume overlay passes music volume changes on to it)
    this->previewTrackManager = std::make_unique<PreviewTrackManager>();
    this->mapExports = std::make_unique<MapExporter::Queue>();
    this->ui_memb = std::make_unique<UI>();  // sets global "ui" pointer in ctor
    this->updateHandler = std::make_unique<UpdateHandler>();
    this->thumbnailManager = std::make_unique<ThumbnailManager>();
    this->beatmapInstaller = std::make_unique<BeatmapInstaller>();
    this->backgroundImageHandler = std::make_unique<BGImageHandler>();
    this->fposu = std::make_unique<ModFPoSu>();

    // load main menu icon before skin
    resourceManager->requestNextLoadAsync();
    resourceManager->loadImage(PACKAGE_NAME ".png", "NEOMOD_LOGO", true /* mipmapped */);

    // exec the main config file (this must be right here!)
    Console::execConfigFile("underride");  // same as override, but for defaults
    Console::execConfigFile("osu");
    Console::execConfigFile("override");  // used for quickfixing live builds without redeploying/recompiling

    Accounts::load();

    // if we don't have an osu.cfg, import
    {
        const std::string osu_cfg = Mc::Paths::cfg() + "/osu.cfg";
        if(!Environment::fileExists(osu_cfg)) {
            {
                // make an empty temp file to avoid a boot loop if we crash during import
                // (TODO: fix the crash...)
                File cfg_tmp(osu_cfg, File::MODE::WRITE);
                cfg_tmp.writeLine("\n");
            }
            bool imported_something = false;
            imported_something |= SettingsImporter::import_from_mcosu();
            imported_something |= SettingsImporter::import_from_osu_stable();
            if(!imported_something) {
                // we imported nothing, so delete the temp cfg
                Environment::deleteFile(osu_cfg);
            }
        }
    }

    // don't allow empty osu_folder if it's still empty at this point
    if(SString::is_wspace_only(cv::osu_folder.getString())) {
        const std::string fallback = this->getDefaultFallbackOsuFolder();
        debugLog("using fallback/default osu! folder: {}", fallback);
        cv::osu_folder.setValue(fallback, false);
    }

    // Initialize sound here so we can load the preferred device from config
    // Avoids initializing the sound device twice, which can take a while depending on the driver
    this->setupAudio();

    cv::skin.setCallback(SA::MakeDelegate<&Osu::onSkinChange>(this));
    // no callback for skin_fallback: it's read on-demand by onSkinChange.
    // to apply a new fallback, change skin or use skin_reload.
    cv::skin_reload.setCallback(SA::MakeDelegate<&Osu::onSkinReload>(this));
    cv::skin_export.setCallback(SA::MakeDelegate<&Osu::exportSkin>(this));

    const auto reloadBeatmapSkin = []() -> void {
        if(BeatmapInterface *map_iface = osu->getMapInterface()) map_iface->loadBeatmapSkin();
    };
    cv::ignore_beatmap_skins.setCallback(reloadBeatmapSkin);
    cv::ignore_beatmap_samples.setCallback(reloadBeatmapSkin);
    cv::draw_storyboard.setCallback([]() -> void {
        if(BeatmapInterface *map_iface = osu->getMapInterface()) {
            map_iface->loadBeatmapSkin();
            if(osu->isInPlayMode()) map_iface->loadStoryboard();
        }
    });

    cv::skin_allow_convars.setCallback([](float oldValue, float newValue) -> void {
        if(oldValue == newValue) return;

        // what the skin has set goes away right here: a reload may not happen (another skin could still be loading),
        // and settings staying out of reach after this got turned off is the one thing that must not happen.
        // the reload is for everything else: a skin's convars get applied while it loads, some are about how it does
        if(newValue == 0.f) cvars().clearLayer(CvarEditor::SKIN);
        osu->reloadSkin();
    });
    // Initialize skin after sound engine has started, or else sounds won't load properly
    this->onSkinChange(cv::skin.getString());

    // Init neomod_version after loading config for correct bleedingedge detection
    if(Env::cfg(BUILD::DEBUG)) {
        BanchoState::neomod_version = fmt::format("dev-{}-" OS_NAME, cv::build_timestamp.getVal<u64>());
    } else if(Osu::isBleedingEdge()) {
        BanchoState::neomod_version = fmt::format("bleedingedge-{}-" OS_NAME, cv::build_timestamp.getVal<u64>());
    } else {
        BanchoState::neomod_version = fmt::format("release-{:.2f}-" OS_NAME, cv::version.getFloat());
    }

    BanchoState::user_agent = "Mozilla/5.0 (compatible; " PACKAGE_NAME "/";
    BanchoState::user_agent.append(BanchoState::neomod_version);
    BanchoState::user_agent.append("; +https://" NEOMOD_DOMAIN "/)");

    // Convar callbacks that should be set after loading the config
    cv::mod_mafham.setCallback(SA::MakeDelegate<&Osu::rebuildRenderTargets>(this));
    cv::mod_fposu.setCallback(SA::MakeDelegate<&Osu::rebuildRenderTargets>(this));
    cv::playfield_mirror_horizontal.setCallback(SA::MakeDelegate<&Osu::updateModsForConVarTemplate>(this));
    cv::playfield_mirror_vertical.setCallback(SA::MakeDelegate<&Osu::updateModsForConVarTemplate>(this));
    cv::playfield_rotation.setCallback(SA::MakeDelegate<&Osu::onPlayfieldChange>(this));
    cv::speed_override.setCallback(SA::MakeDelegate<&Osu::onSpeedChange>(this));
    cv::mod_doubletime_dummy.setCallback(
        [] { cv::speed_override.setValue(cv::mod_doubletime_dummy.getBool() ? "1.5" : "-1.0"); });
    cv::mod_halftime_dummy.setCallback(
        [] { cv::speed_override.setValue(cv::mod_halftime_dummy.getBool() ? "0.75" : "-1.0"); });
    cv::prefer_cjk.setCallback(SA::MakeDelegate<&Osu::loadCJKFont>(this));
    cv::bleedingedge.setCallback(SA::MakeDelegate<&UpdateHandler::onBleedingEdgeChanged>(this->updateHandler.get()));

    // These mods conflict with each other, prevent them from being enabled at the same time
    // TODO: allow fullalternate, needs extra logic to detect whether player is using 2K/3K/4K
    cv::mod_fullalternate.setCallback([] {
        if(!cv::mod_fullalternate.getBool()) return;
        cv::mod_no_keylock.setValue(false);
        cv::mod_singletap.setValue(false);
        osu && osu->UIReady() ? ui->getModSelector()->updateExperimentalButtons() : (void)0;
    });
    cv::mod_singletap.setCallback([] {
        if(!cv::mod_singletap.getBool()) return;
        cv::mod_fullalternate.setValue(false);
        cv::mod_no_keylock.setValue(false);
        osu && osu->UIReady() ? ui->getModSelector()->updateExperimentalButtons() : (void)0;
    });
    cv::mod_no_keylock.setCallback([] {
        if(!cv::mod_no_keylock.getBool()) return;
        cv::mod_fullalternate.setValue(false);
        cv::mod_singletap.setValue(false);
        osu && osu->UIReady() ? ui->getModSelector()->updateExperimentalButtons() : (void)0;
    });

    this->prevUIScale = Osu::getUIScale();
    uiStyle().setScale(this->prevUIScale);

    // load global resources
    const int baseDPI = 96;
    const int newDPI = Osu::getUIScale() * baseDPI;

    McFont *defaultFont = resourceManager->loadFont("weblysleekuisb", "FONT_DEFAULT", 15, true, newDPI);
    this->titleFont = resourceManager->loadFont("SourceSansPro-Semibold", "FONT_OSU_TITLE", 60, true, newDPI);
    this->subTitleFont = resourceManager->loadFont("SourceSansPro-Semibold", "FONT_OSU_SUBTITLE", 21, true, newDPI);
    this->songBrowserFont =
        resourceManager->loadFont("SourceSansPro-Regular", "FONT_OSU_SONGBROWSER", 35, true, newDPI);
    this->songBrowserFontBold =
        resourceManager->loadFont("SourceSansPro-Bold", "FONT_OSU_SONGBROWSER_BOLD", 30, true, newDPI);

    this->fontIcons = resourceManager->loadFont("forkawesome", "FONT_OSU_ICONS", Icons::icons, 26, true, newDPI);

    this->fonts.push_back(defaultFont);
    this->fonts.push_back(this->titleFont);
    this->fonts.push_back(this->subTitleFont);
    this->fonts.push_back(this->songBrowserFont);
    this->fonts.push_back(this->songBrowserFontBold);
    this->fonts.push_back(this->fontIcons);

    float averageIconHeight = 0.0f;
    for(char32_t icon : Icons::icons) {
        const float height = this->fontIcons->getGlyphHeight(icon);
        if(height > averageIconHeight) averageIconHeight = height;
    }
    this->fontIcons->setHeight(averageIconHeight);

    if(defaultFont->getDPI() != newDPI) {
        this->bFontReloadScheduled = true;
        this->last_res_change_req_src |= R_MISC_MANUAL;
    }

    // (finish) loading ui
    this->userButton = std::make_unique<UserCard>(BanchoState::get_uid());
    // the songbrowser bottom bar draws this over the full-height carousel, so it must win clicks there
    this->userButton->setDrawsOnTop(true);
    this->bUILoaded = ui->init();
    Migrations::run();
}

void Osu::doDeferredInitTasks() {
    // first reconcile focused state
    if(this->focusChangePending != -1) {
        const bool focused = this->focusChangePending > 0;
        this->focusChangePending = -1;
        this->doChangeFocus(focused);
    }

    // do this after reading configs if we wanted to set a windowed resolution
    if(this->last_res_change_req_src & R_CV_WINDOWED_RESOLUTION) {
        this->onWindowedResolutionChanged(cv::windowed_resolution.getString());
    }

    // show screen
    ui->show();

    // update mod settings
    this->updateMods();

    this->loadCJKFont();

    // Init online functionality (multiplayer/leaderboards/etc)
    if(cv::mp_autologin.getBool() || Osu::isDiscordActivity()) {
        BanchoState::reconnect();
    }

    if constexpr(!Env::cfg(BUILD::DEBUG) && !Env::cfg(OS::WASM)) {  // don't auto-update debug/web builds
        // don't auto update if this env var is set to anything other than 0 or empty (if it is set)
        std::string extUpdater = Environment::getEnvVariable("NEOMOD_EXTERNAL_UPDATE_PROVIDER");
        if(extUpdater.empty()) {
            extUpdater = Environment::getEnvVariable("NEOSU_EXTERNAL_UPDATE_PROVIDER");
        }
        if(cv::auto_update.getBool() &&
           (extUpdater.empty() || extUpdater == "0" || SString::to_lower(extUpdater) == "false")) {
            bool force_update = cv::bleedingedge.getBool() != cv::is_bleedingedge.getBool();
            this->updateHandler->checkForUpdates(force_update);
        }
    }

    // extract osks & watch for osks to extract
    {
        const auto osks = env->getFilesInFolder(Mc::Paths::skins() + "/");
        for(const auto &file : osks) {
            if(env->getFileExtensionFromFilePath(file) != "osk") continue;
            auto path = Mc::Paths::skins() + "/" + file;
            const bool extracted = neomod::handle_osk(path, /*auto_select=*/false);
            if(extracted) env->deleteFile(path);
        }

        this->skinsWatch =
            directoryWatcher->watch_directory(Mc::Paths::skins() + "/", [](const FileChangeEvent &ev) -> void {
                if(ev.type != FileChangeType::CREATED) return;
                logRaw("[DirectoryWatcher] Importing new skin {}: type {}", ev.path, static_cast<u32>(ev.type));
                if(env->getFileExtensionFromFilePath(ev.path) != "osk") return;
                const bool extracted = neomod::handle_osk(ev.path);
                if(extracted) env->deleteFile(ev.path);
            });
    }
}

Osu::~Osu() {
    // remove mouse listener status (TODO: don't register ourselves explicitly, let apprunner do that)
    {
        mouse->removeListener(this);
        // another piece of global state, don't forget!
        mouse->setAppViewport({});
        mouse->setAppCursorHidden(false);
        env->setNormalCursorImage({});
        mouse->setAppCursorConfined(false);
        mouse->setRawInputOverride(false);
    }
    uiStyle().setScale(1.f);

    touch->removeListener(this);

    // (so the sound engine doesn't call into what's being destroyed below)
    this->audioDeviceListener.reset();

    BatchDiffCalc::abort_calc();
    AsyncPPC::set_map(nullptr);
    VolNormalization::shutdown();
    BANCHO::Net::cleanup_networking();

    cv::prefer_cjk.removeCallback();
    this->cjkFontCancel.request_stop();

    // destroy playing music
    this->map_iface.reset();

    // clear main menu maps early, just in case
    if(this->UIReady()) {
        this->ui_memb->getMainMenu()->clearPreloadedMaps();
    }

    this->bUILoaded = false;
    this->ui_memb.reset();  // destroy ui layers
    ui = nullptr;
    // (after the ui, whose screens hold the selection)
    this->musicTrack.reset();
    // shutdown db
    this->db_memb.reset();  // shutdown db
    db = nullptr;

    // remove the global cvar callbacks
    cvars().setPolicy({});

    // destroy all skin sounds (and potentially loading skin), then skin
    if(this->skinScheduledToLoad && this->skinScheduledToLoad != this->skin.get()) {
        this->skinScheduledToLoad->destroy(true);
        SAFE_DELETE(this->skinScheduledToLoad);
    }
    if(this->skin) {
        this->skin->destroy(true);
        this->skin.reset();
    }

    // destroy rendertargets
    resourceManager->destroyResource(this->backBuffer, ResourceDestroyFlags::RDF_FORCE_BLOCKING);
    this->backBuffer = nullptr;
    resourceManager->destroyResource(this->playfieldBuffer, ResourceDestroyFlags::RDF_FORCE_BLOCKING);
    this->playfieldBuffer = nullptr;
    resourceManager->destroyResource(this->sliderFrameBuffer, ResourceDestroyFlags::RDF_FORCE_BLOCKING);
    this->sliderFrameBuffer = nullptr;
    if constexpr(!Env::cfg(OS::WASM)) {
        resourceManager->destroyResource(this->AAFrameBuffer, ResourceDestroyFlags::RDF_FORCE_BLOCKING);
        this->AAFrameBuffer = nullptr;
    }
    resourceManager->destroyResource(this->frameBuffer, ResourceDestroyFlags::RDF_FORCE_BLOCKING);
    this->frameBuffer = nullptr;
    resourceManager->destroyResource(this->frameBuffer2, ResourceDestroyFlags::RDF_FORCE_BLOCKING);
    this->frameBuffer2 = nullptr;

    // remove any convar callbacks we set here (to allow some degree of re-entrancy)
    {
        cv::resolution.removeAllCallbacks();
        cv::letterboxed_resolution.removeAllCallbacks();
        cv::windowed_resolution.removeAllCallbacks();
        cv::animation_speed_override.removeAllCallbacks();
        cv::ui_scale.removeAllCallbacks();
        cv::ui_scale_to_dpi.removeAllCallbacks();
        cv::letterboxing.removeAllCallbacks();
        cv::letterboxing_offset_x.removeAllCallbacks();
        cv::letterboxing_offset_y.removeAllCallbacks();
        cv::resolution_keep_aspect_ratio.removeAllCallbacks();
        cv::confine_cursor.removeAllCallbacks();
        cv::osu_folder.removeAllCallbacks();
        cv::skin.removeAllCallbacks();
        cv::skin_reload.removeAllCallbacks();
        cv::skin_export.removeAllCallbacks();
        cv::ignore_beatmap_skins.removeAllCallbacks();
        cv::ignore_beatmap_samples.removeAllCallbacks();
        cv::draw_storyboard.removeAllCallbacks();
        cv::skin_allow_convars.removeAllCallbacks();
        cv::mod_mafham.removeAllCallbacks();
        cv::mod_fposu.removeAllCallbacks();
        cv::playfield_mirror_horizontal.removeAllCallbacks();
        cv::playfield_mirror_vertical.removeAllCallbacks();
        cv::playfield_rotation.removeAllCallbacks();
        cv::speed_override.removeAllCallbacks();
        cv::mod_doubletime_dummy.removeAllCallbacks();
        cv::mod_halftime_dummy.removeAllCallbacks();
        cv::bleedingedge.removeAllCallbacks();
        cv::mod_fullalternate.removeAllCallbacks();
        cv::mod_singletap.removeAllCallbacks();
        cv::mod_no_keylock.removeAllCallbacks();
        cv::win_snd_wasapi_exclusive.removeAllCallbacks();
        cv::win_snd_wasapi_buffer_size.removeAllCallbacks();
        cv::win_snd_wasapi_period_size.removeAllCallbacks();
        cv::win_snd_wasapi_event_callbacks.removeAllCallbacks();
        cv::asio_buffer_size.removeAllCallbacks();
        cv::snd_freq.removeAllCallbacks();
        cv::snd_output_device.removeAllCallbacks();
    }
    // "osu" will be set to null when global_osu_ is deleted (at the end of all automatically deleted members)
}

void Osu::draw() {
    if(!this->skin.get())  // sanity check
    {
        g->setColor(Colors::BLACK);
        g->fillRect(0, 0, this->getVirtScreenWidth(), this->getVirtScreenHeight());
        if(ui && ui->getMainMenu() && this->backgroundImageHandler && this->map_iface->getBeatmap()) {
            // try at least drawing background image during early loading
            ui->getMainMenu()->draw();
        }
        return;
    }

    ui->draw();
}

void Osu::update() {
    if(unlikely(!this->bFirstUpdateTasksDone)) {
        this->bFirstUpdateTasksDone = true;
        this->doDeferredInitTasks();
    }

    if(const auto requests = env->takeOpenRequests(); !requests.empty()) {
        neomod::handle_open_requests(requests);
    }

    // reconcile focus
    if(unlikely(this->focusChangePending != -1)) {
        const bool focused = this->focusChangePending > 0;
        this->focusChangePending = -1;
        this->doChangeFocus(focused);
    }

    Downloader::update();

    // beatmap imports: local .osz files (drag-drop, file association, maps/ watcher) can arrive while
    // offline, so the installer must tick regardless of online status. download entries are only ever
    // enqueued from online UI (osu!direct/multiplayer/spectator), so ticking offline is harmless.
    // gated out of play mode so we don't auto-select a map mid-gameplay.
    if(!this->isInPlayMode()) {
        this->beatmapInstaller->update();

        // a score opened from the command line (e.g. the website's score-preview link) can't show its
        // ranking screen until its beatmap is in the db: the map may still be installing from a .osz
        // passed alongside it, or the db may still be (re)loading, both of which finish asynchronously
        // after handle_open_requests returns. poll until the map lands, or until nothing is left that
        // could produce it (db settled and the installer idle).
        if(this->pendingScoreOpen && db->isFinished() && !db->isCancelled()) {
            if(BeatmapDifficulty *map = db->getBeatmapDifficulty(this->pendingScoreOpen->beatmap_hash)) {
                this->pendingScoreOpen->map = map;
                ui->getSongBrowser()->onDifficultySelected(map, false);
                ui->getRankingScreen()->setScore(*this->pendingScoreOpen);
                ui->setScreen(ui->getRankingScreen());
                this->pendingScoreOpen.reset();
            } else if(!this->beatmapInstaller->has_pending()) {
                // TODO: auto-download
                ui->getNotificationOverlay()->addToast(_("This replay's beatmap is not installed."), ERROR_TOAST);
                this->pendingScoreOpen.reset();
            }
        }

        if(this->pendingEditorLink && db->isFinished() && !db->isCancelled()) {
            MapFetcher &fetcher = this->pendingEditorLink->fetcher;
            if(const MapFetcher::State &fetch = fetcher.tick(); fetch.status == MapFetcher::Status::Found) {
                const auto link = std::move(this->pendingEditorLink);
                // the screen may be another one since
                if(Database::MapLocation location = db->locate(*link->fetcher.result());
                   !location.file.empty() && canOpenEditorLink()) {
                    ui->getEditorScreen()->enter(std::move(location), std::move(link->timestamp));
                }
            } else if(fetch.status == MapFetcher::Status::NotFound) {
                // the installer said so itself if a download failed
                if(fetch.why != MapFetcher::Why::Install) {
                    ui->getNotificationOverlay()->addToast(BanchoState::is_online()
                                                               ? _("The map isn't installed and wasn't found online.")
                                                               : _("The map isn't installed. Log in to download it."),
                                                           ERROR_TOAST);
                }
                this->pendingEditorLink.reset();
            }
        }
    }

    // thumbnails (avatars/beatmap thumbnails) are currently only relevant when online
    if(BanchoState::is_online()) {
        // XXX: there are too many flags/states to individually check whether or not we're in a "low-latency session" or not
        // TODO: offline/local avatars?
        if(!this->isInPlayModeAndNotPaused() || this->map_iface->isInBreak() ||
           this->map_iface->isInSkippableSection()) {
            this->thumbnailManager->update();
        }
    }

    this->previewTrackManager->update();
    this->mapExports->update();

    // (a finished load may have started the music)
    if(this->musicTrack->update()) RichPresence::refreshStatus();

    if(this->skin.get()) {
        this->skin->update(this->isInPlayMode(), this->map_iface->isPlaying(), this->map_iface->getJudgeMusicPos());
    }

    this->fposu->update();

    // scrubbing/seeking (the hud seek area takes the clicks while this is set)
    this->bSeeking = this->isInPlayMode() &&
                     (this->bSeekKey ||
                      // only auto-seek if not paused (or we immediately seek when unpausing)
                      (this->map_iface->isWatching() && !this->map_iface->isActuallyPausedAndNotSpectating()))  //
                     && (!ui->getVolumeOverlay()->isBusy())                                                     //
                     && (!BanchoState::is_playing_a_multi_map() && !this->map_iface->isSkipButtonHeld())        //
                     && (this->map_iface->getKind() != BeatmapInterface::PlayKind::SPECTATE);                   //

    ui->update();

    // main playfield update
    if(this->isInPlayMode()) {
        this->map_iface->update();

        // NOTE: force keep loaded background images while playing
        this->backgroundImageHandler->scheduleFreezeCache();

        // quick retry timer
        if(this->bQuickRetryDown && this->fQuickRetryTime != 0.0f && engine->getTime() > this->fQuickRetryTime) {
            this->fQuickRetryTime = 0.0f;

            if(!BanchoState::is_playing_a_multi_map()) {
                this->map_iface->restart(true);
                this->map_iface->update();
                ui->getPauseOverlay()->setVisible(false);
                ui->getModSelector()->setVisible(false);
            }
        }
    }

    // background image cache tick
    // NOTE: must be before the asynchronous ui toggles due to potential 1-frame unloads after invisible songbrowser
    {
        const bool allowCacheEviction = !this->isInPlayMode();
        this->backgroundImageHandler->update(allowCacheEviction);
    }

    this->updateCursorVisibility();

    // endless mod
    if(this->bScheduleEndlessModNextBeatmap) {
        this->bScheduleEndlessModNextBeatmap = false;
        ui->getSongBrowser()->playNextRandomBeatmap();
    }

    // multiplayer/networking update
    {
        VPROF_BUDGET_DBG("Bancho::update", VPROF_BUDGETGROUP_UPDATE);
        BANCHO::Net::update_networking();
    }

    // skin async loading
    if(this->bSkinLoadScheduled) {
        if((!this->skin.get() || this->skin->isReady()) && this->skinScheduledToLoad != nullptr &&
           this->skinScheduledToLoad->isReady()) {
            this->bSkinLoadScheduled = false;

            if(this->skin.get() != this->skinScheduledToLoad) {
                if(this->skin) {
                    this->skinScheduledToLoad->copyBeatmapOverride(*this->skin);
                    // stop old sounds, because stop() will only apply to the new sounds
                    // so old sounds cannot be stopped later on, and they could play/loop forever
                    for(Sound *sound : this->skin->sounds) {
                        if(!Mc::ranges::contains(this->skinScheduledToLoad->sounds, sound)) soundEngine->stop(sound);
                    }
                }
                this->skin.reset(this->skinScheduledToLoad);
            }

            this->skinScheduledToLoad = nullptr;

            this->skinFilesWatch =
                directoryWatcher->watch_directory(this->skin->skin_dir, [this](const FileChangeEvent &ev) -> void {
                    if(ev.is_dir || Skin::isElementFile(ev.path)) this->bSkinFilesChanged = true;
                });

            // force effect volume update now that the new skin's sounds are loaded
            ui->getVolumeOverlay()->updateEffectVolume(this->skin.get());

            // force layout update after all skin elements have been loaded
            this->last_res_change_req_src |= R_MISC_MANUAL;

            // notify if done after reload
            if(this->bSkinLoadWasReload) {
                this->bSkinLoadWasReload = false;

                ui->getNotificationOverlay()->addNotification(
                    tformat("Skin reloaded!{:s}",
                            !this->skin->name.empty() ? fmt::format(" ({:s})", this->skin->name) : ""),
                    Colors::WHITE, false, 0.75f);
            }

            // cv::skin may have changed while this one was loading (e.g. an .osk opened at launch)
            if(const auto &wanted = cv::skin.getString(); !wanted.empty() && wanted != this->skinScheduledFor) {
                this->onSkinChange(wanted);
            }
        }
    }

    // changes during a load may have been read too early, so they wait for it to finish
    if(this->bSkinFilesChanged && !this->isSkinLoading()) {
        this->bSkinFilesChanged = false;
        this->onSkinReload();
    }

    // delayed font reloads (must be before layout updates!)
    if(this->bFontReloadScheduled) {
        // doResolutionChange reloads fonts if DPI changed
        this->last_res_change_req_src |= R_MISC_MANUAL;
    }

    // delayed layout updates
    // ignore CV_WINDOWED_RESOLUTION since that will come from the window resize
    if(this->last_res_change_req_src & ~(R_ENGINE | R_NOT_PENDING | R_CV_WINDOWED_RESOLUTION)) {
        this->doResolutionChange(this->getVirtScreenSize(), this->last_res_change_req_src);
    }
}

bool Osu::isInPlayModeAndNotPaused() const {
    // very elegant
    return this->isInPlayMode() && !(this->map_iface->isPaused() ||   //
                                     this->map_iface->isLoading() ||  //
                                     this->ui_memb->getPauseOverlay()->isVisible());
}

void Osu::updateMods() {
    this->score->mods = Replay::Mods::from_cvars();
    this->score->setCheated();

    // this is called 3 times in succession with the same mods
    // when enabling a mod selector button and 2 times when disabling them
    // debugLog("updating mods: {}", this->score->getModsStringForRichPresence());
    // MC_DO_BACKTRACE;

    {
        auto idx = StarPrecalc::index_of(this->score->mods.flags, this->score->mods.speed);
        StarPrecalc::active_idx = (idx != StarPrecalc::INVALID_MODCOMBO) ? (u8)idx : StarPrecalc::NOMOD_1X_INDEX;
    }

    if(this->isInPlayMode()) {
        // notify the possibly running playfield of mod changes
        // e.g. recalculating stacks dynamically if HR is toggled
        this->map_iface->onModUpdate();
    } else {
        // onModUpdate already updates speed
        // do this to update nightcore/dt things outside gameplay
        this->map_iface->setMusicSpeed(this->map_iface->getSpeedMultiplier());
        this->map_iface->invalidateWholeMapPPInfo();
    }

    // handle windows key disable/enable
    this->updateWindowsKeyDisable();
}

namespace {
u8 gameplayKeysOf(const KeyboardEvent &key) {
    u8 keys{0};
    if(key == binds::LEFT_CLICK) keys |= GameplayKeys::K1;
    if(key == binds::LEFT_CLICK_2) keys |= GameplayKeys::M1;
    if(key == binds::RIGHT_CLICK) keys |= GameplayKeys::K2;
    if(key == binds::RIGHT_CLICK_2) keys |= GameplayKeys::M2;
    if(key == binds::SMOKE) keys |= GameplayKeys::Smoke;
    return keys;
}
}  // namespace

void Osu::onKeyDown(KeyboardEvent &key) {
    // global hotkeys

    // global hotkey
    if(key == KEY_O && keyboard->isControlDown()) {
        ui->getOptionsOverlay()->setVisible(!ui->getOptionsOverlay()->isVisible());
        key.consume();
        return;
    }

    // special hotkeys
    // reload & recompile shaders
    if(keyboard->isAltDown() && keyboard->isControlDown() && key == KEY_R) {
        // only non-repeat keypresses
        if(!key.isRepeat()) {
            Shader *sliderShader = resourceManager->getShader("slider");
            Shader *cursorTrailShader = resourceManager->getShader("cursortrail");

            if(sliderShader != nullptr) sliderShader->reload();
            if(cursorTrailShader != nullptr) cursorTrailShader->reload();
        }
        key.consume();
    }

    // reload skin (alt)
    if(keyboard->isAltDown() && keyboard->isControlDown() && key == KEY_S) {
        // only non-repeat keypresses
        if(!key.isRepeat()) {
            this->onSkinReload();
        }
        key.consume();
    }

    if(key == binds::OPEN_SKIN_SELECT_MENU) {
        ui->getOptionsOverlay()->onSkinSelect();
        key.consume();
        return;
    }

    // disable mouse buttons hotkey
    if(key == binds::DISABLE_MOUSE_BUTTONS) {
        const bool postToggledState = !cv::disable_mousebuttons.getBool();
        cv::disable_mousebuttons.setValue(postToggledState);
        ui->getNotificationOverlay()->addNotification(postToggledState ? _("Mouse buttons are disabled.")
                                                                       : _("Mouse buttons are enabled."));
    }

    if(key == binds::TOGGLE_MAP_BACKGROUND) {
        auto *diff = this->map_iface->getBeatmapMutable();
        if(!diff) {
            ui->getNotificationOverlay()->addNotification(_("No beatmap is currently selected."));
        } else {
            MapSettings settings = diff->getSettings();
            settings.draw_background = !settings.draw_background;
            db->setSettings(diff, std::move(settings));
            RichPresence::refreshStatus();
        }
        key.consume();
        return;
    }

    // F8 toggle chat
    if(key == binds::TOGGLE_CHAT) {
        auto *chat = ui->getChat();
        if(!BanchoState::is_online()) {
            ui->getNotificationOverlay()->addNotification(_("You must log in to chat!"));
            ui->getOptionsOverlay()->askForLoginDetails();
        } else if(ui->getOptionsOverlay()->isVisible()) {
            // When options menu is open, instead of toggling chat, always open chat
            ui->getOptionsOverlay()->setVisible(false);
            chat->user_wants_chat = true;
            chat->updateVisibility();
        } else {
            chat->user_wants_chat = !chat->user_wants_chat;
            chat->updateVisibility();
        }
    }

    // F9 toggle extended chat
    if(key == binds::TOGGLE_EXTENDED_CHAT) {
        auto *chat = ui->getChat();
        if(!BanchoState::is_online()) {
            ui->getNotificationOverlay()->addNotification(_("You must log in to chat!"));
            ui->getOptionsOverlay()->askForLoginDetails();
        } else if(ui->getOptionsOverlay()->isVisible()) {
            // When options menu is open, instead of toggling extended chat, always enable it
            ui->getOptionsOverlay()->setVisible(false);
            chat->user_wants_chat = true;
            chat->user_list->setVisible(true);
            chat->updateVisibility();
        } else {
            if(chat->user_wants_chat) {
                chat->user_list->setVisible(!chat->user_list->isVisible());
                chat->updateVisibility();
            } else {
                chat->user_wants_chat = true;
                chat->user_list->setVisible(true);
                chat->updateVisibility();
            }
        }
    }

    // screenshots
    if(key == binds::SAVE_SCREENSHOT) {
        if(!key.isRepeat()) {
            this->saveScreenshot(keyboard->isShiftDown());
        }
        key.consume();
    }

    // boss key (minimize + mute)
    if(key == binds::BOSS_KEY) {
        if(env->minimizeWindow()) {
            // (this resumes the music a preview paused, which gets paused again below and comes back with the window)
            this->previewTrackManager->stop();
            this->bWasBossKeyPaused = this->musicTrack->isPlaying();
            this->musicTrack->pause();
        }
    }

    // gameplay keys + smoke
    if(const u8 gameplayKeys = gameplayKeysOf(key); gameplayKeys > 0) {
        const bool inGameplay = this->isInPlayMode() && !this->map_iface->isPaused();
        const bool playing = inGameplay && !ui->getOptionsOverlay()->isVisible() && !ui->getChat()->isVisible();

        bool pressed = playing;
        if(key.getScanCode() >= KEY_MOUSE_LEFT && key.getScanCode() <= KEY_MOUSE_X2) {
            // mouse buttons also press outside gameplay. this drives the cursor animation and the pause menu
            const bool disabled = inGameplay && cv::disable_mousebuttons.getBool();
            pressed = !disabled;
        }
        if(pressed) this->onGameplayKey(gameplayKeys, true, key.getTimestamp());

        // the key stays unconsumed during a failed play
        if(pressed && playing && !this->map_iface->hasFailed()) key.consume();
    }

    // local hotkeys

    // while playing (and not in options)
    if(this->isInPlayMode() && !ui->getOptionsOverlay()->isVisible() && !ui->getChat()->isVisible()) {
        // a test's own keys (see BeatmapInterface::test()): autoplay, and back at the play's time
        if(this->map_iface->getKind() == BeatmapInterface::PlayKind::TEST && !key.isConsumed() && !key.isRepeat() &&
           !(key.getModifiers() & (KEYMOD_CONTROL | KEYMOD_ALT | KEYMOD_SUPER))) {
            if(key == KEY_TAB) {
                ui->getModSelector()->toggleAuto();
                key.consume();
            } else if(key == KEY_F2) {
                this->map_iface->quitTestHere();
                key.consume();
                return;
            }
        }

        // instant replay
        if((this->map_iface->isPaused() || this->map_iface->hasFailed()) &&  //
           (!key.isConsumed() && key == binds::INSTANT_REPLAY) &&            //
           this->map_iface->getKind() == BeatmapInterface::PlayKind::PLAY) {
            FinishedScore score;
            score.replay = this->map_iface->getJudge()->replay;
            score.beatmap_hash = this->map_iface->getJudge()->getMapData()->md5;
            score.mods = this->score->mods;

            score.playerName = BanchoState::get_username();
            score.player_id = Mc::max(0, BanchoState::get_uid());

            f64 pos_seconds = this->map_iface->getJudgeMusicPos() / 1000.0 - cv::instant_replay_duration.getFloat();
            u32 pos_ms = (u32)std::round(Mc::max(0.0, pos_seconds) * 1000.0);
            this->map_iface->cancelFailing();
            this->map_iface->watch(score, pos_ms);
            return;
        }

        // while playing and not paused
        if(!this->map_iface->isPaused()) {
            // handle skipping
            if(!key.isRepeat() && (key == KEY_ENTER || key == KEY_NUMPAD_ENTER || key == binds::SKIP_CUTSCENE))
                this->map_iface->scheduleSkip();

            // allow live mod changing while playing
            if(!key.isConsumed() && (key == KEY_F1 || key == binds::TOGGLE_MODSELECT) &&
               ((KEY_F1 != binds::LEFT_CLICK && KEY_F1 != binds::LEFT_CLICK_2) ||
                !(this->map_iface->getKeys() & (GameplayKeys::K1 | GameplayKeys::M1))) &&
               ((KEY_F1 != binds::RIGHT_CLICK && KEY_F1 != binds::RIGHT_CLICK_2) ||
                !(this->map_iface->getKeys() & (GameplayKeys::K2 | GameplayKeys::M2))) &&
               !this->bF1 && !this->map_iface->hasFailed() &&
               !BanchoState::is_playing_a_multi_map())  // only if not failed though
            {
                this->bF1 = true;
                ui->getModSelector()->setVisible(!ui->getModSelector()->isVisible());
            }

            if(!BanchoState::is_playing_a_multi_map()) {
                // quick save/load
                if(key == binds::QUICK_SAVE) {
                    this->iQuickSaveMS = (u32)Mc::max(0, this->map_iface->getJudgeMusicPos());
                } else if(key == binds::QUICK_LOAD) {
                    // special case: allow cancelling the failing animation here
                    if(this->map_iface->hasFailed()) this->map_iface->cancelFailing();
                    this->map_iface->seekMS(this->iQuickSaveMS);
                } else {
                    // quick seek
                    const bool backward = (key == binds::SEEK_TIME_BACKWARD);
                    const bool forward = (key == binds::SEEK_TIME_FORWARD);
                    if(backward || forward) {
                        if(const i32 diffMS = (cv::seek_delta.getInt() * (backward ? -1 : 1)) * 1000; diffMS != 0) {
                            // special case: allow cancelling the failing animation here
                            if(this->map_iface->hasFailed()) this->map_iface->cancelFailing();

                            const i32 destMS = Mc::max(this->map_iface->getJudgeMusicPos() + diffMS, 0);
                            this->map_iface->seekMS(destMS);
                        }
                    }
                }
            }
        }

        // while paused or maybe not paused

        // toggle ui
        // not with ctrl/alt/super held, so alt+tab doesn't toggle it
        if(!key.isConsumed() && key == binds::TOGGLE_SCOREBOARD && !this->bScoreboardToggleCheck &&
           !(key.getModifiers() & (KEYMOD_CONTROL | KEYMOD_ALT | KEYMOD_SUPER))) {
            this->bScoreboardToggleCheck = true;

            if(keyboard->isShiftDown()) {
                if(!this->bUIToggleCheck) {
                    this->bUIToggleCheck = true;
                    const bool postToggledState = !cv::draw_hud.getBool();
                    cv::draw_hud.setValue(postToggledState);
                    ui->getNotificationOverlay()->addNotification(postToggledState
                                                                      ? _("In-game interface has been enabled.")
                                                                      : _("In-game interface has been disabled."),
                                                                  Colors::WHITE, false, 0.1f);

                    key.consume();
                }
            } else {
                auto *scoreboardCvar =
                    BanchoState::is_playing_a_multi_map() ? &cv::draw_scoreboard_mp : &cv::draw_scoreboard;
                const bool postToggledState = !scoreboardCvar->getBool();
                scoreboardCvar->setValue(postToggledState);
                ui->getNotificationOverlay()->addNotification(
                    postToggledState ? _("Scoreboard is shown.") : _("Scoreboard is hidden."), Colors::WHITE, false,
                    0.1f);

                key.consume();
            }
        }

        // handle quick restart
        if(((key == binds::QUICK_RETRY || (keyboard->isControlDown() && !keyboard->isAltDown() && key == KEY_R)) &&
            !this->bQuickRetryDown)) {
            this->bQuickRetryDown = true;
            this->fQuickRetryTime = engine->getTime() + cv::quick_retry_delay.getFloat();
        }

        // handle seeking
        if(key == binds::SEEK_TIME) this->bSeekKey = true;

        // handle fposu key handling
        this->fposu->onKeyDown(key);
    }

    ui->onKeyDown(key);

    // special handling, after subsystems, if still not consumed, if playing
    bool handle = !key.isConsumed() && this->isInPlayMode();
    while(handle) {  // this is only to avoid some levels of nesting
        handle = false;
        // toggle pause menu
        // ignore repeat events when key is held down
        const bool pressed_pause = ((key == binds::GAME_PAUSE) || (key == KEY_ESCAPE)) && !key.isRepeat();
        if(pressed_pause) {
            key.consume();

            // bit of a misnomer, this pauses OR unpauses the music OR stops if it was still loading/waiting
            this->map_iface->pause();
            if(!this->isInPlayMode()) break;  // if we exit due to the "pause", don't do anything else

            if(ui->getPauseOverlay()->isVisible() && this->map_iface->hasFailed()) {
                // quit if we try to 'escape' the pause menu when dead (satisfying ragequit mechanic)
                this->map_iface->stop(true);
            } else {
                // else just toggle the pause menu (closing a mod selector left open mid-play)
                ui->getPauseOverlay()->setVisible(!ui->getPauseOverlay()->isVisible());
                if(ui->getPauseOverlay()->isVisible()) ui->getModSelector()->setVisible(false);
            }
        }

        // local offset
        if(key == binds::INCREASE_LOCAL_OFFSET || key == binds::DECREASE_LOCAL_OFFSET) {
            auto *curMap = this->map_iface->getBeatmapMutable();

            i32 offsetAdd = keyboard->isAltDown() ? 1 : 5;
            if(key == binds::DECREASE_LOCAL_OFFSET) {
                offsetAdd = -offsetAdd;
            }
            MapSettings settings = curMap->getSettings();
            settings.local_offset = (i16)(settings.local_offset + offsetAdd);
            ui->getNotificationOverlay()->addNotification(
                tformat("Local beatmap offset set to {:d} ms", settings.local_offset));
            db->setSettings(curMap, std::move(settings));
        }
    }
}

void Osu::onKeyUp(KeyboardEvent &key) {
    // clicks + smoke
    // held keys are updated even when not playing. key up events are never consumed
    if(const u8 gameplayKeys = gameplayKeysOf(key); gameplayKeys > 0) {
        this->onGameplayKey(gameplayKeys, false, key.getTimestamp());
    }

    ui->onKeyUp(key);

    // misc hotkeys release
    // XXX: handle keypresses in the engine, instead of doing this hacky mess
    if(key == KEY_F1 || key == binds::TOGGLE_MODSELECT) this->bF1 = false;
    if(key == KEY_LSHIFT || key == KEY_RSHIFT) this->bUIToggleCheck = false;
    if(key == binds::TOGGLE_SCOREBOARD) {
        this->bScoreboardToggleCheck = false;
        this->bUIToggleCheck = false;
    }
    if(key == binds::QUICK_RETRY || key == KEY_R) this->bQuickRetryDown = false;
    if(key == binds::SEEK_TIME) this->bSeekKey = false;

    // handle fposu key handling
    this->fposu->onKeyUp(key);
}

void Osu::onButtonChange(ButtonEvent &ev) {
    // mouse buttons go through the key handlers. this way they are bound like keys
    const bool binding = ui->getNotificationOverlay()->isWaitingForKey();
    KeyboardEvent key{(SCANCODE)(KEY_MOUSE_LEFT + std::countr_zero((u8)ev.btn)), 0, ev.timestamp, KEYMOD_NONE};
    if(ev.down) {
        this->onKeyDown(key);
    } else {
        this->onKeyUp(key);
    }
    // a press taken as the new binding doesn't click the ui as well
    if(binding && key.isConsumed()) ev.consumed = true;
}

void Osu::onFingerPressed(Finger finger) {
    if(touch->getFingers().size() == 1) {
        this->mainFingerID = finger.id;
        this->onFingerMoved(finger);
        mouse->onButtonChange({finger.last_event_ns, MouseButtonFlags::MF_LEFT, true, false});
    }

    const bool inGameplay = this->isInPlayMode() && !this->map_iface->isPaused();
    if(cv::disable_mousebuttons.getBool() || !inGameplay) {
        this->fingerMappings.fill(0);
        return;
    }

    // To allow "true" TD gameplay, we switch the main finger when tapping a hitcircle,
    // even when the previous main finger hasn't been released yet.
    if(this->mainFingerID != finger.id && this->map_iface->clickableHitobjectAt(finger.pos)) {
        this->mainFingerID = finger.id;
        this->onFingerMoved(finger);
        mouse->onButtonChange({finger.last_event_ns, MouseButtonFlags::MF_LEFT, true, false});
    }

    static constexpr GameplayKeys keys[4]{GameplayKeys::M1, GameplayKeys::M2, GameplayKeys::K1, GameplayKeys::K2};
    for(int i = 0; i < 4; i++) {
        if(this->fingerMappings[i] == 0) {
            this->fingerMappings[i] = finger.id;
            this->onGameplayKey(keys[i], true, finger.last_event_ns);
            break;
        }
    }

    this->score->setTouchDevice();
}

void Osu::onFingerReleased(Finger finger) {
    const auto &fingers = touch->getFingers();

    if(finger.id == this->mainFingerID) {
        this->mainFingerID = 0;
        if(fingers.empty()) {
            mouse->onButtonChange({finger.last_event_ns, MouseButtonFlags::MF_LEFT, false, false});
        } else {
            this->mainFingerID = fingers[0].id;
        }
    }

    const bool inGameplay = this->isInPlayMode() && !this->map_iface->isPaused();
    if(cv::disable_mousebuttons.getBool() || !inGameplay) {
        this->fingerMappings.fill(0);
        return;
    }

    static constexpr GameplayKeys keys[4]{GameplayKeys::M1, GameplayKeys::M2, GameplayKeys::K1, GameplayKeys::K2};
    for(int i = 0; i < 4; i++) {
        if(this->fingerMappings[i] == finger.id) {
            this->fingerMappings[i] = 0;
            this->onGameplayKey(keys[i], false, finger.last_event_ns);
            break;
        }
    }
}

void Osu::onFingerMoved(Finger finger) {
    if(finger.id != this->mainFingerID) return;
    mouse->onPosChange(finger.pos);
}

Sound *Osu::getSound(ActionSound action) const {
    const Skin *curSkin = this->skin.get();
    if(!curSkin) return nullptr;
    switch(action) {
        case ActionSound::DELETING_TEXT:
            return curSkin->s_deleting_text;
        case ActionSound::MOVE_TEXT_CURSOR:
            return curSkin->s_moving_text_cursor;
        case ActionSound::ADJUST_SLIDER:
            return curSkin->s_sliderbar;
        case ActionSound::TYPING1:
            return curSkin->s_typing1;
        case ActionSound::TYPING2:
            return curSkin->s_typing2;
        case ActionSound::TYPING3:
            return curSkin->s_typing3;
        case ActionSound::TYPING4:
            return curSkin->s_typing4;
    }
    std::unreachable();
}

void Osu::showNotification(const NotificationInfo &info) {
    NotificationOverlay *noverlay = ui ? ui->getNotificationOverlay() : nullptr;
    if(!noverlay) {
        debugLog(info.text);
        return;
    }

    if(info.nclass == NotificationClass::TOAST) {
        const auto toast = [&](Color color) {
            if(info.callback) {
                noverlay->addToast(info.text, color, info.callback).detach();
            } else {
                noverlay->addToast(info.text, color);
            }
        };
        using enum NotificationPreset;
        switch(info.preset) {
            case CUSTOM:
                return toast(info.custom_color);
            case INFO:
                return toast(INFO_TOAST);
            case ERROR:
                return toast(ERROR_TOAST);
            case SUCCESS:
                return toast(SUCCESS_TOAST);
            case STATUS:
                return toast(STATUS_TOAST);
        }
        std::unreachable();
    } else if(info.nclass == NotificationClass::BANNER) {
        using enum NotificationPreset;
        // NOTE: currently abusing toast colors
        switch(info.preset) {
            case CUSTOM:
                noverlay->addNotification(info.text, info.custom_color, false, info.duration);
                return;
            case INFO:
                noverlay->addNotification(info.text, INFO_TOAST, false, info.duration);
                return;
            case ERROR:
                noverlay->addNotification(info.text, ERROR_TOAST, false, info.duration);
                return;
            case SUCCESS:
                noverlay->addNotification(info.text, SUCCESS_TOAST, false, info.duration);
                return;
            case STATUS:
                noverlay->addNotification(info.text, STATUS_TOAST, false, info.duration);
                return;
        }
        std::unreachable();
    }

    // "CUSTOM" class does nothing
    debugLog(info.text);
    return;
}

void Osu::reloadMapInterface() { this->map_iface = std::make_unique<BeatmapInterface>(*this->musicTrack); }

void Osu::saveScreenshot(bool upload) {
    static std::atomic<i32> screenshotNumber{0};

    constexpr u8 screenshotChannels{3};

    auto saveFunc = [internalRes = this->internalRect.getSize(), &skin = this->skin,
                     upload](std::vector<u8> pixelData) -> void {
        if(!osu) return;  // paranoia
        if(pixelData.empty()) {
            static uint8_t once = 0;
            if(!once++)
                ui->getNotificationOverlay()->addNotification(_("Error: Couldn't grab a screenshot :("), Colors::RED,
                                                              false, 3.0f);
            debugLog("failed to get pixel data for screenshot");
            return;
        }

        if(skin) {
            soundEngine->play(skin->s_shutter);
        }

        struct SaveResult {
            std::string savePath;
            std::vector<u8> pngData;
            std::string error;
        };

        Async::submit(
            [graphicsRes = g->getResolution(), internalRes, pixels = std::move(pixelData)]() -> SaveResult {
                SaveResult ret;
                // the web version only keeps the encoded image, the player can't reach files in its filesystem
                if constexpr(!Env::cfg(OS::WASM)) {
                    if(!Environment::directoryExists(Mc::Paths::screenshots()) &&
                       !Environment::createDirectory(Mc::Paths::screenshots())) {
                        ret.error = "Error: Couldn't create screenshots folder.";
                        return ret;
                    }

                    do {
                        ret.savePath =
                            fmt::format("{}/screenshot{}.png", Mc::Paths::screenshots(), screenshotNumber.fetch_add(1));
                    } while(Environment::fileExists(ret.savePath));
                }

                ret.error = "Error: Couldn't grab a screenshot :(";  // default error

                const f32 outerWidth = graphicsRes.x;
                const f32 outerHeight = graphicsRes.y;
                const f32 innerWidth = internalRes.x;
                const f32 innerHeight = internalRes.y;

                const u8 *finalPixels = pixels.data();
                i32 finalWidth = static_cast<i32>(outerWidth);
                i32 finalHeight = static_cast<i32>(outerHeight);

                std::vector<u8> croppedPixels;

                // crop if needed
                if(cv::crop_screenshots.getBool() && (graphicsRes != internalRes)) {
                    f32 offsetXpct = 0, offsetYpct = 0;
                    if(cv::letterboxing.getBool()) {
                        offsetXpct = cv::letterboxing_offset_x.getFloat();
                        offsetYpct = cv::letterboxing_offset_y.getFloat();
                    }

                    const i32 startX =
                        Mc::clamp<i32>(static_cast<i32>((outerWidth - innerWidth) * (1 + offsetXpct) / 2), 0,
                                       static_cast<i32>(outerWidth - innerWidth));
                    const i32 startY =
                        Mc::clamp<i32>(static_cast<i32>((outerHeight - innerHeight) * (1 + offsetYpct) / 2), 0,
                                       static_cast<i32>(outerHeight - innerHeight));

                    finalWidth = static_cast<i32>(innerWidth);
                    finalHeight = static_cast<i32>(innerHeight);
                    croppedPixels.resize(static_cast<size_t>(finalWidth) * finalHeight * screenshotChannels);

                    for(sSz y = 0; y < finalHeight; ++y) {
                        auto srcRowStart = pixels.begin() +
                                           ((startY + y) * static_cast<sSz>(outerWidth) + startX) * screenshotChannels;
                        auto destRowStart =
                            croppedPixels.begin() + (y * static_cast<sSz>(finalWidth)) * screenshotChannels;
                        Mc::copy_n(srcRowStart, static_cast<sSz>(finalWidth) * screenshotChannels, destRowStart);
                    }

                    finalPixels = croppedPixels.data();
                }

                // encode to PNG
                auto pngData = Image::encodeToPNG(finalPixels, finalWidth, finalHeight, screenshotChannels);
                if(pngData.empty()) return ret;

                if constexpr(!Env::cfg(OS::WASM)) {
                    // write to file
                    debugLog("Saving image to {:s} ...", ret.savePath);
                    FILE *fp = File::fopen_c(ret.savePath, "wb");
                    if(!fp) {
                        ret.error = fmt::format("Screenshot error: Could not open file {:s} for writing", ret.savePath);
                        return ret;
                    }
                    const bool ok = fwrite(pngData.data(), 1, pngData.size(), fp) == pngData.size();
                    fclose(fp);
                    if(!ok) {
                        ret.error = fmt::format("Screenshot error: Failed to write to {:s}", ret.savePath);
                        return ret;
                    }
                }
                ret.pngData = std::move(pngData);
                return ret;
            },
            Lane::Background)
            .then_on_main([upload](SaveResult screenshotRes) {
                if(!osu || !osu->UIReady()) return;
                auto [screenshotFilename, pngData, error]{std::move(screenshotRes)};
                auto *notif = ui->getNotificationOverlay();
                if(upload && !pngData.empty()) {
                    if(!BanchoState::is_online()) {
                        notif->addNotification(_("Can't upload screenshot: not logged in."), Colors::RED, false, 3.0f);
                    } else {
                        const bool oauth = BanchoState::is_oauth;
                        const std::string user = oauth ? "$token" : BanchoState::get_username();
                        const std::string_view pw = oauth ? BanchoState::cho_token : BanchoState::pw_md5.string();
                        auto progress = std::make_shared<std::atomic<f32>>(0.f);
                        Sync::stop_source cancel;
                        const u32 transfer = ui->getTransferOverlay()->addTransfer(
                            _("Uploading screenshot"), progress, [cancel]() mutable { cancel.request_stop(); });
                        Mc::Net::RequestOptions options{
                            .user_agent = "osu!",
                            .mime_parts{
                                {.name = "u", .data = {user.begin(), user.end()}},
                                {.name = "p", .data = {pw.begin(), pw.end()}},
                                {.name = "v", .data = {'1'}},
                                {.filename = "screenshot.png", .name = "ss", .data = pngData},
                            },
                            .progress_callback = [progress](float p) { progress->store(p, std::memory_order_relaxed); },
                            .timeout = cv::net_transfer_timeout.getVal<long>(),
                            .connect_timeout = 5,
                            .cancel_token = cancel.get_token(),
                        };
                        networkHandler->httpRequestAsync(
                            fmt::format("osu.{}/web/osu-screenshot.php", BanchoState::endpoint), std::move(options),
                            [endpoint = BanchoState::endpoint, transfer](const Mc::Net::Response &response) {
                                if(!osu || !osu->UIReady()) return;
                                ui->getTransferOverlay()->removeTransfer(transfer);
                                auto *notif = ui->getNotificationOverlay();
                                const std::string_view body = SString::trimmed(response.text());
                                if(!response.success || response.response_code != 200 || body.empty()) {
                                    notif->addNotification(
                                        tformat("Screenshot upload failed: {}",
                                                body.empty() ? std::string_view{response.error_msg} : body),
                                        Colors::RED, false, 3.0f);
                                    return;
                                }
                                auto url = fmt::format(
                                    "{}osu.{}/ss/{}", cv::use_https.getBool() ? "https://" : "http://", endpoint, body);
                                env->setClipBoardText(url);
                                notif
                                    ->addToast(_("Screenshot uploaded, link copied to clipboard (click to open)"),
                                               CHAT_TOAST,
                                               [url = std::move(url)] { osu->openURLWithNotification(url); })
                                    .detach();
                            });
                    }
                }
                if(pngData.empty()) {
                    notif->addNotification(std::move(error), Colors::RED, false, 3.0f);
                } else if constexpr(Env::cfg(OS::WASM)) {
                    const bool copied = cv::screenshot_clipboard.getBool() && env->setClipBoardImage(pngData);
                    notif
                        ->addToast(copied ? _("Screenshot copied to clipboard (click to open in a new tab)")
                                          : _("Screenshot taken (click to open in a new tab)"),
                                   CHAT_TOAST,
                                   [png = std::move(pngData)] {
                                       if(!env->openDataInDefaultBrowser(png, "image/png")) {
                                           debugLog("couldn't open the screenshot in a new tab");
                                       }
                                   })
                        .detach();
                } else {
                    std::string toastString;
                    // put it in the clipboard as well
                    if(cv::screenshot_clipboard.getBool() && env->setClipBoardImage(std::move(pngData))) {
                        toastString = tformat("Screenshot copied to clipboard and saved to {:s}", screenshotFilename);
                    } else {
                        toastString = tformat("Screenshot saved to {:s}", screenshotFilename);
                    }

                    notif
                        ->addToast(std::move(toastString), CHAT_TOAST,
                                   [file = std::move(screenshotFilename)] { env->revealFile(file); })
                        .detach();
                }
            });
    };

    g->takeScreenshot({.savePath = {}, .dataCB = std::move(saveFunc), .withAlpha = screenshotChannels > 3});
}

void Osu::openScoreScreenWhenReady(const FinishedScore &score) {
    this->pendingScoreOpen = std::make_unique<FinishedScore>(score);
}

void Osu::openEditorLink(const MD5Hash &md5, std::string timestamp) {
    if(!canOpenEditorLink()) return;
    EditorScreen *editor = ui->getEditorScreen();
    if(!md5.empty()) {
        this->pendingEditorLink = std::make_unique<PendingEditorLink>();
        this->pendingEditorLink->fetcher.target_map(0, md5);
        this->pendingEditorLink->timestamp = std::move(timestamp);
        if(!db->isFinished() || db->isCancelled()) ui->getSongBrowser()->refreshBeatmaps(ui->getActiveScreen());
        return;
    }
    if(editor->isVisible()) {
        editor->enter(std::nullopt, std::move(timestamp));
    } else if(const DatabaseBeatmap *selected = this->map_iface->getBeatmap()) {
        if(Database::MapLocation location = db->locate(*selected); !location.file.empty()) {
            editor->enter(std::move(location), std::move(timestamp));
        }
    }
}

void Osu::onPlayEnd(const FinishedScore &score, bool quit) {
    if(!quit && cv::mod_endless.getBool()) {
        this->bScheduleEndlessModNextBeatmap = true;
        return;  // nothing more to do here
    }

    if(quit && !Osu::isKioskMode()) {
        if(BanchoState::spectating) {
            ui->setScreen(ui->getSpectatorScreen());
        } else {
            ui->setScreen(ui->getSongBrowser());
        }
    } else {
        ui->getRankingScreen()->setScore(score);
        ui->setScreen(ui->getRankingScreen());
        soundEngine->play(this->skin->getApplause(score.calculate_grade()));
    }

    ui->getSongBrowser()->onPlayEnd(quit);

    this->updateConfineCursor();
    this->updateWindowsKeyDisable();
}

float Osu::getDifficultyMultiplier() {
    if(cv::mod_easy.getBool())
        return .5f;
    else if(cv::mod_hardrock.getBool())
        return 1.4f;
    else
        return 1.f;
}

float Osu::getCSDifficultyMultiplier() {
    if(cv::mod_easy.getBool())
        return .5f;
    else if(cv::mod_hardrock.getBool())
        return 1.3f;  // different!
    else
        return 1.f;
}

float Osu::getScoreMultiplier() const { return this->score->getScoreMultiplier(); }

float Osu::getAnimationSpeedMultiplier() const {
    float animationSpeedMultiplier = this->map_iface->getSpeedMultiplier();

    if(cv::animation_speed_override.getFloat() >= 0.0f) return Mc::max(cv::animation_speed_override.getFloat(), 0.05f);

    return animationSpeedMultiplier;
}

bool Osu::slidersRenderDynamically() const {
    return cv::mod_wobble.getBool() || cv::mod_wobble2.getBool() || cv::mod_minimize.getBool() ||
           ui->getModSelector()->isCSOverrideSliderActive()
        /* || (this->osu_playfield_rotation->getFloat() < -0.01f || m_osu_playfield_rotation->getFloat() > 0.01f)*/;
}

void Osu::doResolutionChange(vec2 newResolution, ResolutionRequestFlags src) {
    if(src == R_ENGINE && this->last_res_change_req_src != R_NOT_PENDING) {
        // since cv::windowed_resolution does env->setWindowSize, it goes through the engine first
        src |= this->last_res_change_req_src;
    }

    this->last_res_change_req_src = R_NOT_PENDING;  // reset to default

    std::string req_srcstr;
    if(src & R_ENGINE) req_srcstr += "engine/external;";
    if(src & R_CV_RESOLUTION) req_srcstr += "convar (resolution);";
    if(src & R_CV_LETTERBOXED_RES) req_srcstr += "convar (letterboxed_res);";
    if(src & R_CV_LETTERBOXING) req_srcstr += "convar (letterboxing);";
    if(src & R_CV_WINDOWED_RESOLUTION) req_srcstr += "convar (windowed_resolution);";
    if(src & R_MISC_MANUAL) req_srcstr += "misc/manual;";
    req_srcstr.pop_back();

    debugLog("{:.0f}x{:.0f}, minimized: {} request source: {}", newResolution.x, newResolution.y, env->winMinimized(),
             req_srcstr);

    const bool manual_request = src != R_ENGINE;

    if(env->winMinimized() && !manual_request) return;  // ignore if minimized and not a manual req

    const bool fs = env->winFullscreened();
    const bool fs_letterboxed = fs && cv::letterboxing.getBool();

    // ignore engine resolution size request and find it from cvars, if we are in fullscreen/letterboxed
    // (not in browsers: their fullscreen is just the viewport, which the browser sizes)
    const bool res_from_cvars = !Env::cfg(OS::WASM) && (fs || fs_letterboxed) &&
                                (src & (R_ENGINE | R_CV_LETTERBOXING | R_CV_RESOLUTION | R_CV_LETTERBOXED_RES));

    if(res_from_cvars) {
        const std::string &res_cv_str =
            fs_letterboxed ? cv::letterboxed_resolution.getString() : cv::resolution.getString() /* fullscreen */;

        if(!res_cv_str.empty()) {
            newResolution = Parsing::parse_resolution(res_cv_str).value_or(this->internalRect.getSize());
        }
    }

    {
        const vec2 graphicsRes = g->getResolution();
        const vec2 nativeScreenSize = env->getNativeScreenSize();

        const vec2 maxRes = vec::max(graphicsRes, nativeScreenSize);
        if(vec::any(vec::greaterThan(newResolution, maxRes))) {
            // clamp it to desktop/graphics rect
            newResolution = maxRes;
        }
    }

    auto res_str = fmt::format("{:d}x{:d}", (i32)newResolution.x, (i32)newResolution.y);

    const bool dbgcond = cv::debug_env.getBool() || cv::debug_osu.getBool();
    logIf(dbgcond, "Actual ({}): {}", res_str, fs_letterboxed ? "FS letterboxed" : fs ? "FS" : "windowed");

    // save setting depending on request source
    if(fs_letterboxed && (src & R_CV_LETTERBOXED_RES)) {
        logIf(dbgcond, "FS letterboxed: updating from {} to {}", cv::letterboxed_resolution.getString(), res_str);
        cv::letterboxed_resolution.setValue(res_str, false);
    } else if(fs && (src & R_CV_RESOLUTION)) {
        logIf(dbgcond, "FS: updating from {} to {}", cv::resolution.getString(), res_str);
        cv::resolution.setValue(res_str, false);
    } else if((!fs && !fs_letterboxed) && (src & R_CV_WINDOWED_RESOLUTION)) {
        logIf(dbgcond, "windowed: updating from {} to {}", cv::windowed_resolution.getString(), res_str);
        cv::windowed_resolution.setValue(res_str, false);
    }

    const bool resolution_changed = (this->sliderFrameBuffer->getSize() != newResolution);  // HACK
    this->internalRect = {vec2{}, newResolution};

    // update dpi specific engine globals
    const f32 newUIScale = Osu::getUIScale();
    cv::ui_scrollview_scrollbarwidth.setValue(15.0f * newUIScale);  // not happy with this as a convar

    // skip rebuilding rendertargets if we didn't change resolution
    if(resolution_changed) {
        this->rebuildRenderTargets();
    }

    // a bit hacky, but detect resolution-specific-dpi-scaling changes and force a font reload
    // (after updating internal resolution)
    if(this->bFontReloadScheduled || (std::abs(newUIScale - this->prevUIScale) >= 0.00001f)) {
        this->bFontReloadScheduled = false;
        this->prevUIScale = newUIScale;
        this->reloadFonts();
    }

    // (styled widgets and boxes follow it by themselves)
    uiStyle().setScale(newUIScale);

    // always call onResolutionChange, since DPI changes cause layout changes
    ui->onResolutionChange(this->getVirtScreenSize());

    // update fposu projection matrix
    this->fposu->onResolutionChange(this->getVirtScreenSize());

    this->updateMouseViewport();

    // cursor clipping
    this->updateConfineCursor();
}

void Osu::onDPIChanged() {
    // delay
    this->bFontReloadScheduled = true;
    this->last_res_change_req_src |= R_MISC_MANUAL;
}

void Osu::rebuildRenderTargets() {
    debugLog("{}x{}", this->internalRect.getWidth(), this->internalRect.getHeight());

    this->backBuffer->rebuild(0, 0, this->internalRect.getWidth(), this->internalRect.getHeight());

    if(cv::mod_fposu.getBool())
        this->playfieldBuffer->rebuild(0, 0, this->internalRect.getWidth(), this->internalRect.getHeight());
    else
        this->playfieldBuffer->rebuild(0, 0, 64, 64);

    this->sliderFrameBuffer->rebuild(0, 0, this->internalRect.getWidth(), this->internalRect.getHeight(),
                                     MultisampleType::X0);

    if constexpr(!Env::cfg(OS::WASM))
        this->AAFrameBuffer->rebuild(0, 0, this->internalRect.getWidth(), this->internalRect.getHeight());

    if(cv::mod_mafham.getBool()) {
        this->frameBuffer->rebuild(0, 0, this->internalRect.getWidth(), this->internalRect.getHeight());
        this->frameBuffer2->rebuild(0, 0, this->internalRect.getWidth(), this->internalRect.getHeight());
    } else {
        this->frameBuffer->rebuild(0, 0, 64, 64);
        this->frameBuffer2->rebuild(0, 0, 64, 64);
    }
}

void Osu::reloadFonts() {
    const int baseDPI = 96;
    const int newDPI = Osu::getUIScale() * baseDPI;

    for(McFont *font : this->fonts) {
        if(font->getDPI() != newDPI) {
            font->setDPI(newDPI);
            resourceManager->reloadResource(font);
            if(font == this->fontIcons) {
                float averageIconHeight = 0.0f;
                for(char32_t icon : Icons::icons) {
                    const float height = font->getGlyphHeight(icon);
                    if(height > averageIconHeight) averageIconHeight = height;
                }
                font->setHeight(averageIconHeight);
            }
        }
    }
}

void Osu::loadCJKFont() {
    if(!this->UIReady() || this->cjkFontTransfer != 0) return;

    const std::string_view lang = i18n::get_current_language().code;
    if(!cv::prefer_cjk.getBool() && !lang.starts_with("ja") && !lang.starts_with("ko") && !lang.starts_with("zh")) {
        return;
    }

    // the bundled fonts only cover the language names, so these probe for a font with the rest of CJK
    if(Mc::ranges::all_of(std::array{U'あ', U'가', U'们'}, McFont::fallbacksHaveGlyph)) return;

    static constexpr std::string_view FONT_NAME = "NotoSansCJKjp-Regular.woff2";
    const std::string path = fmt::format("{}/{}", Mc::Paths::cache(), FONT_NAME);
    if(Environment::fileExists(path)) {
        if(McFont::addFallbackFont(path)) {
            // re-measure the text that was laid out without it
            this->last_res_change_req_src |= R_MISC_MANUAL;
            return;
        }
        Environment::deleteFile(path);
    }

    // not translated: the language they would be translated to may be the one that needs this font
    auto progress = std::make_shared<std::atomic<f32>>(0.f);
    this->cjkFontCancel = {};
    this->cjkFontTransfer = ui->getTransferOverlay()->addTransfer("Downloading CJK font", progress,
                                                                  [cancel = this->cjkFontCancel]() mutable {
                                                                      cancel.request_stop();
                                                                      if(osu) osu->cjkFontTransfer = 0;
                                                                  });
    Mc::Net::RequestOptions options{
        .progress_callback = [progress](float p) { progress->store(p, std::memory_order_relaxed); },
        .timeout = cv::net_transfer_timeout.getVal<long>(),
        .connect_timeout = 5,
        .flags = Mc::Net::RequestOptions::FOLLOW_REDIRECTS,
        .cancel_token = this->cjkFontCancel.get_token(),
    };
    networkHandler->httpRequestAsync(
        fmt::format(NEOMOD_DOMAIN "/fonts/{}", FONT_NAME), std::move(options), [path](Mc::Net::Response response) {
            if(!osu || !osu->UIReady()) return;
            ui->getTransferOverlay()->removeTransfer(osu->cjkFontTransfer);
            if(!response.success || response.response_code != 200 || response.body.empty()) {
                osu->cjkFontTransfer = 0;
                ui->getNotificationOverlay()->addNotification("Failed to download CJK font", Colors::RED);
                return;
            }
            io->write(path, std::move(response.body), [path](bool success) {
                  if(!osu || !osu->UIReady()) return;
                  osu->cjkFontTransfer = 0;
                  if(success && McFont::addFallbackFont(path)) {
                      osu->last_res_change_req_src |= R_MISC_MANUAL;
                      return;
                  }
                  Environment::deleteFile(path);
                  ui->getNotificationOverlay()->addNotification("Failed to download CJK font", Colors::RED);
              }).detach();
        });
}

McRect Osu::getVirtScreenViewport() const {
    const vec2 res = g->getResolution();
    const vec2 virt = this->getVirtScreenSize();
    if(res == virt) return {vec2{}, virt};

    const vec2 offsetScale{1.0f + cv::letterboxing_offset_x.getFloat(), 1.0f + cv::letterboxing_offset_y.getFloat()};
    McRect viewport{vec2{}, res};
    if(cv::letterboxing.getBool()) {
        viewport = {(res - virt) / 2.f * offsetScale, virt};
    } else if(cv::resolution_keep_aspect_ratio.getBool()) {
        const vec2 size = virt * getRectScaleToFitResolution(virt, res);
        viewport = {vec::max(res / 2.f - size / 2.f, vec2{0.f}) * offsetScale, size};
    }
    return {vec2{ivec2{viewport.getMin()}}, vec2{ivec2{viewport.getSize()}}};
}

void Osu::updateMouseViewport() {
    const McRect viewport = this->getVirtScreenViewport();
    mouse->setAppViewport(viewport, this->getVirtScreenSize());
    logIf(cv::debug_mouse.getBool() || cv::debug_osu.getBool(), "viewport {}", viewport);
}

void Osu::updateWindowsKeyDisable() {
    if(!this->UIReady()) return;

    const bool isPlayerPlaying = (env->winFocused() && !env->winMinimized()) && this->isInPlayMode() &&
                                 (!(this->map_iface->isPaused() || this->map_iface->isContinueScheduled()) ||
                                  this->map_iface->isRestartScheduled()) &&
                                 !(cv::mod_autoplay.getBool() || this->map_iface->isWatching());

    const bool disable = cv::win_disable_windows_key_while_playing.getBool() && isPlayerPlaying;
    logIfCV(debug_osu, "{} windows key", disable ? "disabling" : "enabling");

    env->setWindowsKeyDisabled(disable);
}

void Osu::onWindowedResolutionChanged(std::string_view args) {
    // discord decides the size of the iframe, a saved one would only make the canvas not fit it
    if(Osu::isDiscordActivity()) return;

    // ignore if we're still loading or not in fullscreen
    this->last_res_change_req_src |= R_CV_WINDOWED_RESOLUTION;

    if(env->winFullscreened() || !this->UIReady()) return;

    auto parsed = Parsing::parse_resolution(args);
    if(!parsed.has_value()) {
        debugLog(
            "Error: Invalid arguments {} for command 'windowed_resolution'! (Usage: e.g. \"windowed_resolution "
            "1280x720\")",
            args);
        return;
    }

    i32 width{parsed->x}, height{parsed->y};
    debugLog("{}x{}", width, height);

    env->setWindowSize(width, height);
    env->centerWindow();
}

void Osu::onFSResChanged(std::string_view args) {
    auto parsed = Parsing::parse_resolution(args);
    if(!parsed.has_value()) {
        debugLog("Error: Invalid arguments {} for command 'resolution'! (Usage: e.g. \"resolution 1280x720\")", args);
        return;
    }

    vec2 newRes = parsed.value();
    debugLog("{:.0f}x{:.0f}", newRes.x, newRes.y);

    // clamp requested internal resolution to current renderer resolution
    // however, this could happen while we are transitioning into fullscreen. therefore only clamp when not in
    // fullscreen or not in fullscreen transition
    if(this->UIReady()) {
        bool isTransitioningIntoFullscreenHack =
            g->getResolution().x < env->getNativeScreenSize().x || g->getResolution().y < env->getNativeScreenSize().y;
        if(!env->winFullscreened() || !isTransitioningIntoFullscreenHack) {
            if(newRes.x > g->getResolution().x) newRes.x = g->getResolution().x;
            if(newRes.y > g->getResolution().y) newRes.y = g->getResolution().y;
        }
    }

    std::string res_str = fmt::format("{:.0f}x{:.0f}", newRes.x, newRes.y);
    cv::resolution.setValue(res_str, false);  // set it to the cleaned up value

    // delay
    this->last_res_change_req_src |= R_CV_RESOLUTION;
}

void Osu::onFSLetterboxedResChanged(std::string_view args) {
    auto parsed = Parsing::parse_resolution(args);
    if(!parsed.has_value()) {
        debugLog(
            "Error: Invalid arguments {} for command 'letterboxed_resolution'! (Usage: e.g. \"letterboxed_resolution "
            "1280x720\")",
            args);
        return;
    }

    vec2 newRes = parsed.value();
    debugLog("{:.0f}x{:.0f}", newRes.x, newRes.y);
    if(this->UIReady()) {
        bool isTransitioningIntoFullscreenHack =
            g->getResolution().x < env->getNativeScreenSize().x || g->getResolution().y < env->getNativeScreenSize().y;
        if(!env->winFullscreened() || !isTransitioningIntoFullscreenHack) {
            if(newRes.x > g->getResolution().x) newRes.x = g->getResolution().x;
            if(newRes.y > g->getResolution().y) newRes.y = g->getResolution().y;
        }
    }

    std::string res_str = fmt::format("{:.0f}x{:.0f}", newRes.x, newRes.y);
    cv::letterboxed_resolution.setValue(res_str, false);  // set it to the cleaned up value

    this->last_res_change_req_src |= R_CV_LETTERBOXED_RES;
}

void Osu::doChangeFocus(bool focused) {
    if(focused) {
        if(this->bWasBossKeyPaused) {
            this->bWasBossKeyPaused = false;
            this->musicTrack->togglePause();
        }

        this->ui_memb->getVolumeOverlay()->gainFocus();
        this->ui_memb->getEditorScreen()->onFocusGained();
    } else {
        if(this->isInPlayMode() && !this->map_iface->isPaused() && cv::pause_on_focus_loss.getBool()) {
            if(!BanchoState::is_playing_a_multi_map() && !this->map_iface->isWatching()) {
                this->map_iface->pause(false);
                // (past the last object + end_skip_time, the pause ends the play)
                if(this->isInPlayMode()) {
                    ui->getPauseOverlay()->setVisible(true);
                    ui->getModSelector()->setVisible(false);
                }
            }
        }

        this->ui_memb->getVolumeOverlay()->loseFocus();
    }

    // grab/ungrab cursor+keyboard
    this->updateConfineCursor();
    this->updateWindowsKeyDisable();
}

void Osu::onMinimized() {
    if(this->UIReady()) ui->getVolumeOverlay()->loseFocus();
}

void Osu::saveEverything() {
    if(this->UIReady()) {
        this->ui_memb->getOptionsOverlay()->save();
    }
    if(db) {
        db->save();
    }

    File::flushToDisk();
}

bool Osu::onShutdown() {
    debugLog("Osu::onShutdown()");

    if(!Env::cfg(OS::WASM) && this->map_iface && !cv::alt_f4_quits_even_while_playing.getBool() &&
       this->isInPlayMode()) {
        this->map_iface->stop();
        return false;
    }

    this->saveEverything();
    BanchoState::disconnect(true);
    Discord::clear_activity();

    // the process may go on without us (the app selection screen of test builds): like what the server had set, what
    // the skin had set isn't for whichever app comes next (nor are the settings of a map that was still being played,
    // or the mods of a replay that was still being watched)
    cvars().clearLayer(CvarEditor::SKIN);
    cvars().clearLayer(CvarEditor::CONTEXT);
    Replay::Mods::end_session();

    return true;
}

void Osu::onSkinReload() {
    this->bSkinLoadWasReload = true;
    this->onSkinChange(cv::skin.getString());
}

void Osu::exportSkin(std::string_view name) {
    // (a skin that's still loading has already found all of its files, and it's the one that got picked)
    const Skin *skin = this->skinScheduledToLoad ? this->skinScheduledToLoad : this->skin.get();
    if(!skin) return;

    SkinArchive::submit_export(*skin, MapExporter::export_root() + "skins", std::string{name},
                               cv::skin_export_include_default.getBool())
        .then_on_main([](SkinArchive::ExportResult res) -> void {
            if(!osu || !osu->UIReady()) return;
            auto *notif = ui->getNotificationOverlay();
            using enum SkinArchive::ExportResult::Status;
            switch(res.status) {
                case Exported:
                    // on wasm the archive only reaches the user as a download, by its name
                    if constexpr(Env::cfg(OS::WASM)) env->revealFile(res.path);
                    notif
                        ->addToast(
                            tformat("Skin exported to {:s}",
                                    Env::cfg(OS::WASM) ? Environment::getFileNameFromFilePath(res.path) : res.path),
                            SUCCESS_TOAST, [path = res.path] { env->revealFile(path); })
                        .detach();
                    return;
                case DefaultSkin:
                    notif->addToast(_("Can't export the default skin."), ERROR_TOAST);
                    return;
                case Failed:
                    notif->addToast(tformat("Couldn't export the skin to {:s}", res.path), ERROR_TOAST);
                    return;
            }
        });
}

// resolve a skin name to its directory path
// tries neomod skins folder first, then osu! skins folder
// returns empty string for "default" or empty name
static std::string resolve_skin_path(std::string_view skinName) {
    if(skinName.empty() || skinName == "default") return {};

    std::string neomodFolder = fmt::format("{}/{}/", Mc::Paths::skins(), skinName);
    if(env->directoryExists(neomodFolder)) return neomodFolder;

    std::string ppyFolder{
        fmt::format("{}/{}/{}/", cv::osu_folder.getString(), cv::osu_folder_sub_skins.getString(), skinName)};
    File::normalizeSlashes(ppyFolder, '\\', '/');
    return ppyFolder;
}

void Osu::onSkinChange(std::string_view newSkinName) {
    // (a skin applies its convars while it gets constructed, none of their callbacks get to start another load from
    // in there)
    if(this->bSkinLoadScheduled || this->skinScheduledToLoad != nullptr) return;
    if(this->skin && newSkinName.length() < 1) return;
    this->bSkinLoadScheduled = true;
    this->skinScheduledFor = newSkinName;

    // resolve fallback skin path
    std::string fallbackDir;
    const auto &fallbackName = cv::skin_fallback.getString();
    if(!fallbackName.empty() && fallbackName != newSkinName && fallbackName != "default") {
        fallbackDir = resolve_skin_path(fallbackName);
    }

    if(newSkinName == "default") {
        this->skinScheduledToLoad =
            new Skin(std::string{newSkinName}, Mc::Paths::materials() + "/default/", std::move(fallbackDir));
        if(!this->skin) this->skin.reset(this->skinScheduledToLoad);
        return;
    }

    std::string skinDir = resolve_skin_path(newSkinName);
    this->skinScheduledToLoad = new Skin(std::string{newSkinName}, std::move(skinDir), std::move(fallbackDir));

    // initial load
    if(!this->skin) this->skin.reset(this->skinScheduledToLoad);
}

void Osu::updateAnimationSpeed() {
    if(this->skin) {
        float speed = this->getAnimationSpeedMultiplier() / this->map_iface->getSpeedMultiplier();
        this->skin->anim_speed = (speed >= 0.01f ? speed : 0.0f);
    }
}

void Osu::onSpeedChange(float speed) {
    this->map_iface->setMusicSpeed(speed >= 0.01f ? speed : this->map_iface->getSpeedMultiplier());
    this->updateAnimationSpeed();

    // Update mod menu UI
    this->ui_memb->getModSelector()->useCurrentMods();
}

void Osu::onPlayfieldChange() { this->map_iface->onModUpdate(); }

void Osu::onUIScaleChange(float oldValue, float newValue) {
    if(oldValue != newValue) {
        // delay
        this->bFontReloadScheduled = true;
        this->last_res_change_req_src |= R_MISC_MANUAL;
    }
    Osu::rawUIScale = newValue;
}

void Osu::onUIScaleToDPIChange(float oldValue, float newValue) {
    if((oldValue > 0) != (newValue > 0)) {
        // delay
        this->bFontReloadScheduled = true;
        this->last_res_change_req_src |= R_MISC_MANUAL;
    }
}

void Osu::onLetterboxingChange(float oldValue, float newValue) {
    if((oldValue > 0) != (newValue > 0)) {
        // delay
        this->last_res_change_req_src |= R_CV_LETTERBOXING;
    }
}

// Here, "cursor" is the OS mouse cursor, not the game cursor: the game cursor replaces it over the game, unless
// the game cursor isn't following the player (autoplay/autopilot, replays, spectating)
void Osu::updateCursorVisibility() {
    if(!this->UIReady()) return;

    const bool playing = this->isInPlayMode();

    // the editor is a tool, with the os cursor
    const bool forced_visible =
        (playing && !this->map_iface->isPaused() &&
         (cv::mod_autoplay.getBool() || cv::mod_autopilot.getBool() || this->map_iface->isWatching())) ||
        ui->getEditorScreenBase()->isVisible();

    // the os cursor can show the game cursor instead, as long as it can stay visible and in absolute mode
    const bool hardware_wanted = cv::cursor_hardware.getBool() && !forced_visible && !mouse->isRawInputWanted() &&
                                 !(playing && (cv::mod_fposu.getBool() || cv::mod_fadingcursor.getBool()));
    const bool hardware = ui->getHUD()->updateHardwareCursor(hardware_wanted);

    mouse->setAppCursorHidden(!forced_visible && !hardware);
}

void Osu::updateConfineCursor() {
    if(!this->UIReady()) return;

    const bool is_fullscreen = env->winFullscreened();
    const bool playing = this->isInPlayMode();
    // we need relative mode (rawinput) for fposu without absolute mode
    const bool playing_fposu_nonabs = (playing && cv::mod_fposu.getBool() && !cv::fposu_absolute_mode.getBool());

    const std::string &confine = cv::confine_cursor.getString();
    const bool might_confine = (playing_fposu_nonabs) ||                                                     //
                               (confine == "always") ||                                                      //
                               (is_fullscreen && confine == "fullscreen") ||                                 //
                               (!is_fullscreen && confine == "windowed") ||                                  //
                               (playing && !(ui->getPauseOverlay() && ui->getPauseOverlay()->isVisible()));  //

    const bool force_no_confine = !env->winFocused() ||                                  //
                                  (!playing_fposu_nonabs && confine == "never") ||       //
                                  this->getModAuto() ||                                  //
                                  this->getModAutopilot() ||                             //
                                  (this->map_iface && this->map_iface->isWatching()) ||  //
                                  BanchoState::spectating;                               //

    const bool confine_cursor = might_confine && !force_no_confine;
    logIfCV(debug_mouse, "confined: {}", confine_cursor);

    mouse->setAppCursorConfined(confine_cursor);
}

// keys can hold several flags, for a key bound to several actions; they act like keys pressed at the same time
void Osu::onGameplayKey(u8 keys, bool down, u64 timestamp) {
    // always track raw physical state before keylock filtering
    // all keys of the event go in first, so a key released together with its sibling doesn't hand the hold to it
    const u8 click_keys = keys & ~GameplayKeys::Smoke;
    if(down)
        this->map_iface->raw_gameplay_keys |= click_keys;
    else
        this->map_iface->raw_gameplay_keys &= ~click_keys;

    // smoke has no keylock and doesn't click, so just add/remove it
    if(keys & GameplayKeys::Smoke) {
        if(down)
            this->map_iface->current_keys |= GameplayKeys::Smoke;
        else
            this->map_iface->current_keys &= ~GameplayKeys::Smoke;
    }

    auto *hud = this->ui_memb->getHUD();

    // with keylock, a key bound to both K1 and M1 clicks with K1, and likewise for K2 and M2
    for(const auto key_flag : {GameplayKeys::K1, GameplayKeys::M1, GameplayKeys::K2, GameplayKeys::M2}) {
        if(!(click_keys & key_flag)) continue;

        // remove smoke from consideration
        const u8 held_now = this->map_iface->getKeys() & ~GameplayKeys::Smoke;

        const bool changed = !(held_now & key_flag) == down;
        if(!changed) continue;

        // a test's player takes over from its autoplay by pressing a key
        if(down && this->isInPlayMode() && this->getModAuto() &&
           this->map_iface->getKind() == BeatmapInterface::PlayKind::TEST) {
            ui->getModSelector()->toggleAuto();
        }

        const auto k1m1 = (GameplayKeys::K1 | GameplayKeys::M1);
        const auto k2m2 = (GameplayKeys::K2 | GameplayKeys::M2);
        const bool is_k1m1 = !!(key_flag & k1m1);
        const auto group = is_k1m1 ? k1m1 : k2m2;

        // always allow keyup
        bool can_press = !down || cv::mod_no_keylock.getBool();
        if(!can_press) {
            can_press = !(held_now & group);
        }

        // when a key is released with keylock active, check if a sibling in the same
        // group is still physically held and should take over the held state.
        // this doesn't register a new click; it only maintains hold for sliders/spinners.
        // done before onKey so that current_keys is already correct before replay frames etc.
        if(!down && !cv::mod_no_keylock.getBool()) {
            const auto sibling = this->map_iface->raw_gameplay_keys & group;
            if(sibling && !(this->map_iface->current_keys & sibling)) {
                this->map_iface->current_keys |= sibling;
                // manually animate input overlay

                // NOTE: stable seems bugged/inconsistent in this regard, it adds keys to the key counter even though
                // they would not have actually resulted in a new keypress
                // (e.g. m1d->k1d->k1u results in m1 having 2 inputs, k1 having 1 input, but only the first m1 actually did anything)
                // but we don't do that here (we just move the held key down to the sibling but don't add any key presses to the keycounts)
                hud->animateInputOverlay(static_cast<GameplayKeys>(sibling), true);
            }
        }

        // NOTE: allow events even while beatmap is paused, to correctly not-continue immediately due to pressed keys
        // debugLog("got key{} {:04b} held_now {:04b} can_press {}", down ? "down" : "up", static_cast<u8>(key_flag),
        //          held_now, can_press);
        if(can_press) {
            this->map_iface->onKey(key_flag, down, timestamp);
        }

        // cursor anim + ripples
        if(down && can_press) {
            hud->animateCursorExpand();
            if(cv::draw_cursor_ripples.getBool()) hud->addCursorRipple(mouse->getPos());
        } else if(!this->map_iface->isClickHeld()) {
            hud->animateCursorShrink();
        }
    }
}

void Osu::onUserCardChange(std::string_view new_username) {
    if(!new_username.empty()) cv::name.setValue(new_username);
    this->userButton->setID(BanchoState::get_uid());
}

float Osu::getRectScaleToFitResolution(vec2 size, vec2 resolution) {
    if(resolution.x / size.x > resolution.y / size.y) {
        return resolution.y / size.y;
    } else {
        return resolution.x / size.x;
    }
}

float Osu::getImageScaleToFitResolution(const Image *img, vec2 resolution) {
    return getRectScaleToFitResolution(vec2(img->getWidth(), img->getHeight()), resolution);
}

float Osu::getRectScaleToFillResolution(vec2 size, vec2 resolution) {
    if(resolution.x / size.x < resolution.y / size.y) {
        return resolution.y / size.y;
    } else {
        return resolution.x / size.x;
    }
}

float Osu::getImageScaleToFillResolution(const Image *img, vec2 resolution) {
    return getRectScaleToFillResolution(vec2(img->getWidth(), img->getHeight()), resolution);
}

float Osu::getRectScale(vec2 size, float osuSize) {
    auto screen = likely(osu) ? osu->getVirtScreenSize() : engine->getScreenSize();
    if(screen.x * 3 > screen.y * 4) {
        // Reduce width to fit 4:3
        screen.x = screen.y * 4 / 3;
    } else {
        // Reduce height to fit 4:3
        screen.y = screen.x * 3 / 4;
    }

    f32 x = screen.x / Osu::osuBaseResolution.x / size.x;
    f32 y = screen.y / Osu::osuBaseResolution.y / size.y;
    return osuSize * Mc::max(x, y);
}

float Osu::getImageScale(const Image *img, float osuSize) {
    return getRectScale(vec2(img->getWidth(), img->getHeight()), osuSize);
}

float Osu::getUIScale(float osuSize) {
    // return osuSize * Osu::getImageScaleToFitResolution(Osu::osuBaseResolution, osu->getVirtScreenSize());

    auto screen = likely(osu) ? osu->getVirtScreenSize() : engine->getScreenSize();
    if(screen.x * 3 > screen.y * 4) {
        return osuSize * screen.y / Osu::osuBaseResolution.y;
    } else {
        return osuSize * screen.x / Osu::osuBaseResolution.x;
    }
}

float Osu::getUIScale() { return Osu::getUIScale(likely(osu) ? osu->getVirtScreenSize() : engine->getScreenSize()); }

float Osu::getUIScale(vec2 resolution) {
    f32 scale = Osu::getRawUIScale();

    if(cv::ui_scale_to_dpi.getBool()) {
        f32 w = resolution.x;
        f32 h = resolution.y;
        if(w >= cv::ui_scale_to_dpi_minimum_width.getInt() && h >= cv::ui_scale_to_dpi_minimum_height.getInt()) {
            scale *= env->getDPIScale();
        }
    }

    return scale;
}

bool Osu::getModAuto() const { return flags::has<ModFlags::Autoplay>(this->score->mods.flags); }
bool Osu::getModAutopilot() const { return flags::has<ModFlags::Autopilot>(this->score->mods.flags); }
bool Osu::getModRelax() const { return flags::has<ModFlags::Relax>(this->score->mods.flags); }
bool Osu::getModSpunout() const { return flags::has<ModFlags::SpunOut>(this->score->mods.flags); }
bool Osu::getModTarget() const { return flags::has<ModFlags::Target>(this->score->mods.flags); }
bool Osu::getModScorev2() const { return flags::has<ModFlags::ScoreV2>(this->score->mods.flags); }
bool Osu::getModFlashlight() const { return flags::has<ModFlags::Flashlight>(this->score->mods.flags); }
bool Osu::getModNF() const { return flags::has<ModFlags::NoFail>(this->score->mods.flags); }
bool Osu::getModHD() const { return flags::has<ModFlags::Hidden>(this->score->mods.flags); }
bool Osu::getModHR() const { return flags::has<ModFlags::HardRock>(this->score->mods.flags); }
bool Osu::getModEZ() const { return flags::has<ModFlags::Easy>(this->score->mods.flags); }
bool Osu::getModSD() const { return flags::has<ModFlags::SuddenDeath>(this->score->mods.flags); }
bool Osu::getModSS() const { return flags::has<ModFlags::Perfect>(this->score->mods.flags); }
bool Osu::getModTD() const { return flags::has<ModFlags::TouchDevice>(this->score->mods.flags); }
bool Osu::getModTraceable() const { return flags::has<ModFlags::Traceable>(this->score->mods.flags); }
bool Osu::getModFreezeFrame() const { return flags::has<ModFlags::FreezeFrame>(this->score->mods.flags); }
bool Osu::getModDT() const { return this->score->mods.speed == 1.5f; }
bool Osu::getModNC() const {
    return this->score->mods.speed == 1.5f && flags::has<ModFlags::NoPitchCorrection>(this->score->mods.flags);
}
bool Osu::getModHT() const { return this->score->mods.speed == 0.75f; }
bool Osu::getModDKS() const { return flags::has<ModFlags::DKS>(this->score->mods.flags); }

bool Osu::isDiscordActivity() {
    // only ever used in wasm builds with a custom shell for discord activities
    // as in, the embedded games you can open in discord voice chat.
    static bool isDiscordActivity = Environment::getEnvVariable("NEOMOD_DISCORD_ACTIVITY") == "1";
    return isDiscordActivity;
}

bool Osu::isKioskMode() {
    // on wasm, kiosk mode is used for the online replay viewer and for the discord activity
    // on desktop, kiosk mode is currently unused, but could be useful for LAN events
    static bool isKioskMode = Environment::getEnvVariable("NEOMOD_KIOSK_MODE") == "1";
    return !!isKioskMode;
}

bool Osu::isBleedingEdge() {
    if constexpr(Env::cfg(OS::WASM)) {
        return Environment::getEnvVariable("IS_BLEEDINGEDGE") == "1";
    } else {
        return cv::is_bleedingedge.getBool();
    }
}

// part 1 of callback
void Osu::audioRestartCallbackBefore() {
    // abort loudness calc (needed especially for BASS since BASS_Free() is global)
    VolNormalization::shutdown();
}

// the actual reset will be sandwiched between these during restart
// part 2 of callback
void Osu::audioRestartCallbackAfter() {
    if(this->UIReady()) {
        auto *options = this->ui_memb->getOptionsOverlay();
        options->onOutputDeviceChange();
        if(this->skin) {
            this->skin->reloadSounds();
        }
        options->scheduleLayoutUpdate();
    }

    // resume loudness calc
    if(db) {
        VolNormalization::start_calc(db->loudness_to_calc);
    }
}

void Osu::setupAudio() {
    if(Env::cfg(AUD::BASS) && soundEngine->getTypeId() == SoundEngine::BASS) {
        soundEngine->updateOutputDevices(true);
        soundEngine->initializeOutputDevice(soundEngine->getWantedDevice());
        cv::snd_output_device.setValue(soundEngine->getOutputDeviceName());
        cv::snd_freq.setCallback(SA::MakeDelegate<&SoundEngine::onFreqChanged>(soundEngine));
        cv::cmd::snd_restart.setCallback(SA::MakeDelegate<&SoundEngine::restart>(soundEngine));
        cv::win_snd_wasapi_exclusive.setCallback(SA::MakeDelegate<&SoundEngine::onParamChanged>(soundEngine));
        cv::win_snd_wasapi_buffer_size.setCallback(SA::MakeDelegate<&SoundEngine::onParamChanged>(soundEngine));
        cv::win_snd_wasapi_period_size.setCallback(SA::MakeDelegate<&SoundEngine::onParamChanged>(soundEngine));
        cv::win_snd_wasapi_event_callbacks.setCallback(SA::MakeDelegate<&SoundEngine::onParamChanged>(soundEngine));
        cv::asio_buffer_size.setCallback(SA::MakeDelegate<&SoundEngine::onParamChanged>(soundEngine));
        cv::snd_output_device.setCallback(
            []() -> void { osu && osu->UIReady() ? ui->getOptionsOverlay()->scheduleLayoutUpdate() : (void)0; });
    }

    this->audioDeviceListener =
        soundEngine->addDeviceChangeListener(SA::MakeDelegate<&Osu::audioRestartCallbackBefore>(this),
                                             SA::MakeDelegate<&Osu::audioRestartCallbackAfter>(this));

    if(Env::cfg(AUD::SOLOUD) && soundEngine->getTypeId() == SoundEngine::SOLOUD) {  // bass works differently
        // this sets convar callbacks for things that require a soundengine reinit, do it
        // only after init so config files don't restart it over and over again
        soundEngine->allowInternalCallbacks();
    }
}

// guaranteed to never return an empty string
std::string Osu::getDefaultFallbackOsuFolder() {
    // default fallback return value
    std::string folderRet = env->getUserDataPath();
    // directory to look for osu in
    std::string toplevelDir;

    // non-windows, or windows in wine (try to find default osu-winello install folder)
    bool isWine = false;
    if(!Env::cfg(OS::WINDOWS) || (isWine = (RuntimePlatform::current() & RuntimePlatform::WIN_WINE))) {
        // try $XDG_DATA_HOME/
        toplevelDir = Environment::getEnvVariable("XDG_DATA_HOME");
        if(toplevelDir.empty() && isWine) {
            toplevelDir = Environment::getEnvVariable("WINE_HOST_XDG_DATA_HOME");
        }
        if(toplevelDir.empty()) {
            // try ~/.local/share/
            if(isWine) {
                toplevelDir = Environment::getEnvVariable("HOME");
                if(toplevelDir.empty()) {
                    toplevelDir = Environment::getEnvVariable("WINE_HOST_HOME");
                }
                if(!toplevelDir.empty()) {
                    toplevelDir += "/.local/share/";
                }
            } else {
                // this should be equivalent to ~/.local/share
                toplevelDir = env->getUserDataPath();
            }
        }
    } else {  // windows, try to find osu install folder manually in the default location (since we didn't find it in the registry)
        std::string appDataFolder = env->getUserDataPath();
        if(size_t roamPos = appDataFolder.rfind("Roaming"); roamPos != std::string::npos) {
            appDataFolder = appDataFolder.substr(0, roamPos);
            appDataFolder += "Local";
        }
        toplevelDir = appDataFolder;
    }

    if(!toplevelDir.empty()) {
        File::normalizeSlashes(toplevelDir, '\\', '/');
        if(!toplevelDir.empty() && !toplevelDir.ends_with('/')) {
            toplevelDir.push_back('/');
        }
        for(std::string_view subdir : {"osu!/", "osu-wine/", "osu-wine/osu!/", "osu/", "osu/osu!/"}) {
            const std::string checkDir = fmt::format("{}{}", toplevelDir, subdir);
            if(Environment::directoryExists(checkDir)) {
                // check for osu!.exe
                const std::string checkFile = fmt::format("{}{}", checkDir, "osu!.exe");
                if(Environment::fileExists(checkFile)) {
                    // found
                    folderRet = checkDir;
                    break;
                }
            }
        }
    }

    return folderRet;
}

void Osu::openURLWithNotification(std::string_view url) const {
    if(!this->UIReady()) return;
    this->ui_memb->getNotificationOverlay()->addNotification(_("Opening browser, please wait ..."), Colors::WHITE,
                                                             false, 0.75f);
    env->openURLInDefaultBrowser(url);
}
