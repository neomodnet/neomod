// Copyright (c) 2015, PG, 2024-2025, kiwec, 2025-2026, WH, All rights reserved.
#include "Skin.h"

#include "ContainerRanges.h"
#include "OsuConVars.h"
#include "Font.h"
#include "Sound.h"
#include "ConVarHandler.h"
#include "Engine.h"
#include "Environment.h"
#include "Paths.h"
#include "File.h"
#include "Database.h"
#include "NotificationOverlay.h"
#include "Parsing.h"
#include "ResourceManager.h"
#include "SString.h"
#include "SkinImage.h"
#include "SoundEngine.h"
#include "UI.h"
#include "Hashing.h"
#include "Logging.h"
#include "crypto.h"
#include "score.h"
#include "UniString.h"

#include "ctre.hpp"
#include "Algorithms.h"

#include <cstring>
#include <utility>

struct Skin::BeatmapOverride {
    // what it was loaded from
    std::string dir;
    std::vector<std::string> sample_files;  // the files hit samples name, by HITSAMPLE_BITS::filename - 1
    std::optional<Color> map_slider_border;
    std::optional<Color> map_slider_track_override;
    bool images;  // whether its images (and slider colours) replace the skin's
    bool sounds;  // whether its sounds do, and its hitsound samples get loaded

    Hash::unstable_ncase_set<std::string> files;  // the folder's, by name in any case

    // the replaced elements, with what the skin had before (in the order they were replaced, which can be more than once)
    std::vector<std::pair<BasicSkinImage *, BasicSkinImage>> basic_images;
    std::vector<std::pair<SkinImage *, std::unique_ptr<SkinImage>>> skin_images;  // (holding the skin's own)
    std::vector<std::pair<Sound **, Sound *>> sounds_replaced;
    Color slider_border;
    Color slider_track_override;
    bool slider_track_overridden;

    Hash::unstable_ncase_stringmap<Sound *> samples;  // by name without extension
    std::vector<Sound *> file_samples;                // by HITSAMPLE_BITS::filename - 1 (nullptr: not in the folder)
};

// a sound from a map folder, loaded like the skin sounds
static Sound *loadBeatmapSound(std::string path, bool loop) {
    if(cv::skin_async.getBool()) resourceManager->requestNextLoadAsync();
    return resourceManager->loadSoundAbs(std::move(path), "", false, !loop, loop);
}

// the path to the sound file in the worn map with this name before its extension, empty if it has none
static std::string findBeatmapSound(const Skin &skin, std::string_view stem) {
    for(const auto ext : Skin::SOUND_EXTENSIONS) {
        if(std::string path = skin.getBeatmapFile(fmt::format("{}{}", stem, ext)); !path.empty()) return path;
    }
    return {};
}

bool Skin::isElementFile(std::string_view path) {
    if(SString::strcase_equal(Environment::getFileNameFromFilePath(path), "skin.ini")) return true;
    const std::string ext = "." + Environment::getFileExtensionFromFilePath(path);
    return SString::strcase_equal(ext, ".png") || SString::strcase_equal(ext, ".jpg") ||
           Mc::ranges::any_of(SOUND_EXTENSIONS, [&](auto e) { return SString::strcase_equal(ext, e); });
}

std::vector<Skin::Folder> Skin::findFolders(std::string_view osuSkinsDir) {
    std::vector<Folder> folders;
    const std::string localDir = Mc::Paths::skins() + "/";
    for(auto &name : Environment::getFoldersInFolder(localDir)) {
        std::string dir = localDir + name + "/";
        folders.push_back({.name = std::move(name), .dir = std::move(dir)});
    }
    for(auto &name : Environment::getFoldersInFolder(osuSkinsDir)) {
        if(Environment::directoryExists(localDir + name)) continue;
        std::string dir = fmt::format("{}{}/", osuSkinsDir, name);
        folders.push_back({.name = std::move(name), .dir = std::move(dir)});
    }
    return folders;
}

struct Skin::TextColors {
    std::optional<Color> song_select_active;
    std::optional<Color> song_select_inactive;
    std::optional<Color> input_overlay;
};

// the text colours for the default skin images, same as in the default skin.ini
static constexpr Color DEFAULT_SONG_SELECT_ACTIVE_TEXT{rgb(220, 220, 220)};
static constexpr Color DEFAULT_SONG_SELECT_INACTIVE_TEXT{Colors::WHITE};
static constexpr Color DEFAULT_INPUT_OVERLAY_TEXT{Colors::WHITE};

Skin::Skin(std::string name, std::string filepath, std::string fallbackDir)
    : name(std::move(name)),
      skin_dir(std::move(filepath)),
      fallback_dir(std::move(fallbackDir)),
      // vars
      c_spinner_approach_circle(Colors::WHITE),
      c_spinner_bg(rgb(100, 100, 100)),  // https://osu.ppy.sh/wiki/en/Skinning/skin.ini#[colours]
      c_slider_border(Colors::WHITE),
      c_slider_track_override(
          rgb(0, 0, 0)),  // initial value (not actually used until a SliderTrackOverride is parsed from skin.ini)
      c_slider_ball(Colors::WHITE),  // NOTE: rgb(0x02aaff) is a hardcoded special case for osu!'s default skin, but it
                                     // does not apply to user skins
      c_slider_true_end_tint(rgb(255, 255, 255)),
      c_song_select_inactive_text(Colors::WHITE),
      c_song_select_active_text(Colors::BLACK),
      c_input_overlay_text(Colors::BLACK),
      // custom
      o_random(cv::skin_random.getBool()),
      o_random_elements(cv::skin_random_elements.getBool()) {
    // load all files
    this->load();
}

Skin::~Skin() { this->destroy(); }

void Skin::destroy(bool everything) {
    this->unloadBeatmapOverride();

    const auto destroyFlags = everything ? ResourceDestroyFlags::RDF_FORCE_BLOCKING : ResourceDestroyFlags::RDF_DEFAULT;

    const auto destroyImage = [destroyFlags](const BasicSkinImage &bimg) {
        // don't destroy named/cached default skin images (because we might have multiple copies of them)
        // we still add it to the basic_images vector so that we can check if it's finished loading
        if(bimg.img && bimg.img != MISSING_TEXTURE && !bimg.isFromDefault()) {
            resourceManager->destroyResource(bimg.img, destroyFlags);
        }
    };
    for(const auto *bimg : this->basic_images) destroyImage(*bimg);
    this->basic_images.clear();
    // (request() doesn't add what it loads to basic_images)
    for(const auto &onDemand : this->on_demand_images) destroyImage(*onDemand.element);
    this->on_demand_images.clear();

    for(auto &simg : this->skin_images) {
        simg->destroy(everything);
    }
    this->skin_images.clear();

    // cached _DEFAULT sounds may be used by other skins
    for(auto &sound : this->sounds) {
        if(!sound->getName().ends_with("_DEFAULT")) {
            resourceManager->destroyResource(sound, destroyFlags);
            sound = nullptr;
        }
    }
    this->sounds.clear();
}

void Skin::update(bool isInPlayMode, bool isPlaying, i32 curMusicPos) {
    // tasks which have to be run after async loading finishes
    if(!this->is_ready && this->isReady()) {
        this->is_ready = true;
    }

    // shitty check to not animate while paused with hitobjects in background
    if(isInPlayMode && !isPlaying && !cv::skin_animation_force.getBool()) return;

    const bool useEngineTimeForAnimations = !isInPlayMode;
    for(auto *image : this->skin_images) {
        image->update(this->anim_speed, useEngineTimeForAnimations, curMusicPos);
    }
}

bool Skin::isReady() const {
    if(this->is_ready) return true;

    // default skin sounds aren't added to the resources vector... so check explicitly for that
    for(const auto *sound : this->sounds) {
        if(resourceManager->isLoadingResource(sound)) return false;
    }

    for(const auto *image : this->basic_images) {
        if(resourceManager->isLoadingResource(image->img)) return false;
    }

    for(const auto *image : this->skin_images) {
        if(!image->isReady()) return false;
    }

    if(const auto *o = this->beatmap_override.get()) {
        for(const auto &[ref, own] : o->basic_images) {
            if(resourceManager->isLoadingResource(ref->img)) return false;
        }
        for(const auto *sound : this->getBeatmapSamples()) {
            if(resourceManager->isLoadingResource(sound)) return false;
        }
    }

    // (ready is set in update())
    return true;
}

void Skin::load() {
    const std::string default_dir{Mc::Paths::materials() + "/default/"};

    // random skins
    {
        this->filepaths_for_random_skin.clear();
        if(this->o_random || this->o_random_elements) {
            const auto folders =
                findFolders(fmt::format("{}{}", cv::osu_folder.getString(), cv::osu_folder_sub_skins.getString()));
            for(const auto &folder : folders) this->filepaths_for_random_skin.push_back(folder.dir);

            if(this->o_random && !folders.empty()) {
                const auto &picked = folders[prand() % folders.size()];
                this->name = picked.name;
                this->skin_dir = picked.dir;
            }
        }
    }
    // (a random skin, or one made of random elements, isn't the default one even if that's the one selected)
    this->is_default = !this->hasRandomElements() && this->skin_dir.starts_with(default_dir);

    // build the search directory list: [primary, fallback?, default?]
    this->search_dirs.clear();
    this->search_dirs.push_back(this->skin_dir);
    if(!this->fallback_dir.empty() && this->fallback_dir != this->skin_dir && this->fallback_dir != default_dir) {
        this->search_dirs.push_back(this->fallback_dir);
    }
    // if we are not the neomod-provided default skin, add it as the third-tier fallback level
    if(!this->is_default) {
        this->search_dirs.push_back(default_dir);
    }

    // skin ini
    this->randomizeFilePath();
    this->skin_ini_path = this->skin_dir + "skin.ini";

    bool parseSkinIni1Status = true;
    bool parseSkinIni2Status = true;
    std::vector<std::pair<ConVar *, std::string>> convarValues;
    TextColors textColors;
    if(!this->parseSkinINI(this->skin_ini_path, convarValues, textColors)) {
        parseSkinIni1Status = false;
        this->skin_ini_path = Mc::Paths::materials() + "/default/skin.ini";
        convarValues.clear();
        textColors = {};
        parseSkinIni2Status = this->parseSkinINI(this->skin_ini_path, convarValues, textColors);
    }
    if(parseSkinIni1Status || parseSkinIni2Status) {
        this->files_for_export.push_back({.dir = parseSkinIni1Status ? this->skin_dir : default_dir,
                                          .path = this->skin_ini_path,
                                          .name = "skin.ini"});
    }

    // the skin's convars replace the previous skin's as one change, so that what stays the same (all of them, for a
    // reload) isn't touched. this happens here and not once the skin is in use, since the rest of the load depends on
    // some of them (skin_hd, skin_mipmaps, ...)
    {
        if(!convarValues.empty() && !cv::skin_allow_convars.getBool()) {
            debugLog("Skin wants to set {} cvars, which skin_allow_convars is keeping it from.", convarValues.size());
            convarValues.clear();
        }

        const auto results = cvars().setLayer(CvarEditor::SKIN, convarValues);
        for(size_t i = 0; i < results.size(); i++) {
            const auto &[cvar, value] = convarValues[i];
            if(results[i] == CvarSetResult::INVALID) {
                debugLog("Skin wanted to set cvar '{}' to '{}', but that's not a valid value for it!", cvar->getName(),
                         value);
            } else if(results[i] == CvarSetResult::DENIED) {
                debugLog("Skin wanted to set cvar '{}' to '{}', but skins can't change it!", cvar->getName(), value);
            } else if(results[i] == CvarSetResult::VETOED) {
                debugLog("Skin wanted to set cvar '{}' to '{}', but it can't be changed right now!", cvar->getName(),
                         value);
            }
        }
    }

    // parse fallback skin's skin.ini for prefix settings
    if(!this->fallback_dir.empty()) {
        this->parseFallbackPrefixes(this->fallback_dir + "skin.ini");
    }

    // default values, if none were loaded
    if(this->c_combo_colors.size() == 0) {
        this->c_combo_colors.push_back(argb(255, 255, 192, 0));
        this->c_combo_colors.push_back(argb(255, 0, 202, 0));
        this->c_combo_colors.push_back(argb(255, 18, 124, 255));
        this->c_combo_colors.push_back(argb(255, 242, 24, 57));
    }

    this->loadElements();

    // text colours the skin.ini doesn't set match the image behind the text.
    // default skin images get the default skin.ini colours, everything else gets the osu!stable ones.
    {
        const bool menuButtonFromDefault = this->i_menu_button_bg.isFromDefault();
        const bool inputOverlayKeyFromDefault = this->i_input_overlay_key.isFromDefaultSkin();
        this->c_song_select_active_text = textColors.song_select_active.value_or(
            menuButtonFromDefault ? DEFAULT_SONG_SELECT_ACTIVE_TEXT : this->c_song_select_active_text);
        this->c_song_select_inactive_text = textColors.song_select_inactive.value_or(
            menuButtonFromDefault ? DEFAULT_SONG_SELECT_INACTIVE_TEXT : this->c_song_select_inactive_text);
        this->c_input_overlay_text = textColors.input_overlay.value_or(
            inputOverlayKeyFromDefault ? DEFAULT_INPUT_OVERLAY_TEXT : this->c_input_overlay_text);
    }

    // always load default skin menu-back (to show in options menu)
    {
        std::string origdir = this->search_dirs[0];
        this->search_dirs[0] = Mc::Paths::materials() + "/default/";
        const size_t recorded = this->files_for_export.size();
        this->createSkinImage(this->i_menu_back2_DEFAULTSKIN, "menu-back", vec2(225, 87), 87 * 0.625f);
        this->files_for_export.resize(recorded);  // (not part of this skin)
        this->search_dirs[0] = std::move(origdir);
    }

    if(!this->s_click_button) this->s_click_button = this->s_menu_hit;
    if(!this->s_hover_button) this->s_hover_button = this->s_menu_hover;
    if(!this->s_pause_hover) this->s_pause_hover = this->s_hover_button;
    if(!this->s_select_difficulty) this->s_select_difficulty = this->s_click_button;
    if(!this->s_message_received) this->s_message_received = this->s_message_sent;
    if(!this->s_typing2) this->s_typing2 = this->s_typing1;
    if(!this->s_typing3) this->s_typing3 = this->s_typing2;
    if(!this->s_typing4) this->s_typing4 = this->s_typing3;
    if(!this->s_click_back_button) this->s_click_back_button = this->s_click_button;
    if(!this->s_hover_back_button) this->s_hover_back_button = this->s_hover_button;
    if(!this->s_menu_back) this->s_menu_back = this->s_click_button;
    if(!this->s_close_chat_tab) this->s_close_chat_tab = this->s_click_button;
    if(!this->s_click_main_menu_cube) this->s_click_main_menu_cube = this->s_click_button;
    if(!this->s_hover_main_menu_cube) this->s_hover_main_menu_cube = this->s_menu_hover;
    if(!this->s_click_sp) this->s_click_sp = this->s_click_button;
    if(!this->s_hover_sp) this->s_hover_sp = this->s_menu_hover;
    if(!this->s_click_mp) this->s_click_mp = this->s_click_button;
    if(!this->s_hover_mp) this->s_hover_mp = this->s_menu_hover;
    if(!this->s_click_edit) this->s_click_edit = this->s_click_button;
    if(!this->s_hover_edit) this->s_hover_edit = this->s_menu_hover;
    if(!this->s_click_options) this->s_click_options = this->s_click_button;
    if(!this->s_hover_options) this->s_hover_options = this->s_menu_hover;
    if(!this->s_click_exit) this->s_click_exit = this->s_click_button;
    if(!this->s_hover_exit) this->s_hover_exit = this->s_menu_hover;
    if(!this->s_click_pause_back) this->s_click_pause_back = this->s_click_button;
    if(!this->s_hover_pause_back) this->s_hover_pause_back = this->s_pause_hover;
    if(!this->s_click_pause_continue) this->s_click_pause_continue = this->s_click_button;
    if(!this->s_hover_pause_continue) this->s_hover_pause_continue = this->s_pause_hover;
    if(!this->s_click_pause_retry) this->s_click_pause_retry = this->s_click_button;
    if(!this->s_hover_pause_retry) this->s_hover_pause_retry = this->s_pause_hover;

    // always load these from the bundled default skin for consistent UI appearance (e.g. options menu buttons).
    // can't rely on the _DEFAULT resource cache from checkLoadImage, since a user fallback skin may have
    // provided the element before we ever reach the default dir.
    if(this->is_default) {
        this->i_cursor_default = this->i_cursor;
        this->i_button_left_default = this->i_button_left;
        this->i_button_mid_default = this->i_button_mid;
        this->i_button_right_default = this->i_button_right;
    } else {
        this->loadUnsizedImage(this->i_cursor_default, "cursor", "SK_I_CURSOR", false, "png", false, default_dir);
        this->loadUnsizedImage(this->i_button_left_default, "button-left", "SK_I_BUTTON_LEFT", false, "png", false,
                               default_dir);
        this->loadUnsizedImage(this->i_button_mid_default, "button-middle", "SK_I_BUTTON_MIDDLE", false, "png", false,
                               default_dir);
        this->loadUnsizedImage(this->i_button_right_default, "button-right", "SK_I_BUTTON_RIGHT", false, "png", false,
                               default_dir);
    }

    // print some debug info
    debugLog("Skin: Folder: {}, Version {:.2f}, HitCircleOverlap = {:d}", this->search_dirs[0], this->version,
             this->hitcircle_overlap_amt);
    if(!this->load_missing_images.empty()) {
        debugLog("Skin missing images: {}", SString::join(this->load_missing_images, ' '));
        this->load_missing_images.clear();
    }
    if(!this->load_missing_sounds.empty()) {
        debugLog("Skin missing sounds: {}", SString::join(this->load_missing_sounds, ' '));
        this->load_missing_sounds.clear();
    }
    // delayed error notifications due to resource loading potentially blocking engine time
    if(auto *notifOverlay = ui && ui->getNotificationOverlay() ? ui->getNotificationOverlay() : nullptr) {
        if(!parseSkinIni1Status && parseSkinIni2Status && cv::skin.getString() != "default")
            notifOverlay->addNotification("Error: Couldn't load skin.ini!", Colors::RED);
        else if(!parseSkinIni2Status)
            notifOverlay->addNotification("Error: Couldn't load DEFAULT skin.ini!!!", Colors::RED);
    }
}

void Skin::loadElements() {
    // (map overrides never have a prefix)
    const bool beatmap = this->hasBeatmapOverride();

    // spinner loading has top priority in async
    this->randomizeFilePath();
    {
        this->loadUnsizedImage(this->i_loading_spinner, "loading-spinner", "SK_I_LOADING_SPINNER");
    }

    // and the cursor comes right after that
    this->randomizeFilePath();
    {
        this->loadUnsizedImage(this->i_cursor, "cursor", "SK_I_CURSOR");
        this->loadUnsizedImage(this->i_cursor_middle, "cursormiddle", "SK_I_CURSORMIDDLE", true);
        this->loadUnsizedImage(this->i_cursor_trail, "cursortrail", "SK_I_CURSORTRAIL");
        this->loadUnsizedImage(this->i_cursor_ripple, "cursor-ripple", "SK_I_CURSORRIPPLE");
        this->loadUnsizedImage(this->i_cursor_smoke, "cursor-smoke", "SK_I_CURSORSMOKE");

        // special case: if fallback to default cursor, do load cursorMiddle
        if(this->i_cursor.img == resourceManager->getImage("SK_I_CURSOR_DEFAULT"))
            this->loadUnsizedImage(this->i_cursor_middle, "cursormiddle", "SK_I_CURSORMIDDLE");
    }

    // images
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_hitcircle, "hitcircle", "SK_I_HITCIRCLE");
    this->createSkinImage(this->i_hitcircleoverlay, "hitcircleoverlay", vec2(128, 128), 64);
    this->i_hitcircleoverlay.setAnimationFramerate(2);

    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_hitcircleselect, "hitcircleselect", "SK_I_HITCIRCLESELECT");

    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_approachcircle, "approachcircle", "SK_I_APPROACHCIRCLE");
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_reversearrow, "reversearrow", "SK_I_REVERSEARROW");

    this->randomizeFilePath();
    this->createSkinImage(this->i_followpoint, "followpoint", vec2(16, 22), 64);

    // (a digit that only the fallback skin's prefix has goes under the skin's own prefix in an export)
    const auto loadFallbackPrefixDigit = [this](BasicSkinImage &ref, const std::string &fallbackPrefix,
                                                const std::string &prefix, int i, const std::string &resName) {
        const size_t recorded = this->files_for_export.size();
        this->loadUnsizedImage(ref, fmt::format("{}-{}", fallbackPrefix, i), resName);
        for(size_t f = recorded; f < this->files_for_export.size(); f++) {
            this->files_for_export[f].name.replace(0, fallbackPrefix.size(), prefix);
        }
    };

    this->randomizeFilePath();
    {
        const std::string hitCirclePrefix =
            beatmap || this->hitcircle_prefix.empty() ? "default" : this->hitcircle_prefix;
        const std::string fbHitCirclePrefix = beatmap ? "" : this->fallback_hitcircle_prefix;
        for(int i = 0; i < 10; i++) {
            const std::string resName = fmt::format("SK_I_DEFAULT{}", i);
            this->loadUnsizedImage(this->i_defaults[i], fmt::format("{}-{}", hitCirclePrefix, i), resName);
            // try fallback skin's prefix if it differs from primary
            if(this->i_defaults[i].img == MISSING_TEXTURE && !fbHitCirclePrefix.empty() &&
               fbHitCirclePrefix != hitCirclePrefix)
                loadFallbackPrefixDigit(this->i_defaults[i], fbHitCirclePrefix, hitCirclePrefix, i, resName);
            // special cases: fallback to default skin hitcircle numbers if the
            // defined prefix doesn't point to any valid files
            if(this->i_defaults[i].img == MISSING_TEXTURE)
                this->loadUnsizedImage(this->i_defaults[i], fmt::format("default-{}", i), resName);
        }
    }

    this->randomizeFilePath();
    {
        const std::string scorePrefix = beatmap || this->score_prefix.empty() ? "score" : this->score_prefix;
        const std::string fbScorePrefix = beatmap ? "" : this->fallback_score_prefix;
        for(int i = 0; i < 10; i++) {
            const std::string resName = fmt::format("SK_I_SCORE{}", i);
            this->loadUnsizedImage(this->i_scores[i], fmt::format("{}-{}", scorePrefix, i), resName);
            // try fallback skin's prefix if it differs from primary
            if(this->i_scores[i].img == MISSING_TEXTURE && !fbScorePrefix.empty() && fbScorePrefix != scorePrefix)
                loadFallbackPrefixDigit(this->i_scores[i], fbScorePrefix, scorePrefix, i, resName);
            // fallback logic
            if(this->i_scores[i].img == MISSING_TEXTURE)
                this->loadUnsizedImage(this->i_scores[i], fmt::format("score-{}", i), resName);
        }

        this->loadUnsizedImage(this->i_score_x, fmt::format("{}-x", scorePrefix), "SK_I_SCOREX");
        // if (this->scoreX == MISSING_TEXTURE) checkLoadImage(m_scoreX, "score-x", "SK_I_SCOREX"); // special
        // case: ScorePrefix'd skins don't get default fallbacks, instead missing extraneous things like the X are
        // simply not drawn
        this->loadUnsizedImage(this->i_score_percent, fmt::format("{}-percent", scorePrefix), "SK_I_SCOREPERCENT");
        this->loadUnsizedImage(this->i_score_dot, fmt::format("{}-dot", scorePrefix), "SK_I_SCOREDOT");
    }

    this->randomizeFilePath();
    {
        // yes, "score" is the default value for the combo prefix
        const std::string comboPrefix = beatmap || this->combo_prefix.empty() ? "score" : this->combo_prefix;
        const std::string fbComboPrefix = beatmap ? "" : this->fallback_combo_prefix;
        for(int i = 0; i < 10; i++) {
            const std::string resName = fmt::format("SK_I_COMBO{}", i);
            this->loadUnsizedImage(this->i_combos[i], fmt::format("{}-{}", comboPrefix, i), resName);
            // try fallback skin's prefix if it differs from primary
            if(this->i_combos[i].img == MISSING_TEXTURE && !fbComboPrefix.empty() && fbComboPrefix != comboPrefix)
                loadFallbackPrefixDigit(this->i_combos[i], fbComboPrefix, comboPrefix, i, resName);
            // fallback logic
            if(this->i_combos[i].img == MISSING_TEXTURE)
                this->loadUnsizedImage(this->i_combos[i], fmt::format("score-{}", i), resName);
        }

        // same special case as above for extras
        this->loadUnsizedImage(this->i_combo_x, fmt::format("{}-x", comboPrefix), "SK_I_COMBOX");
    }

    this->randomizeFilePath();
    this->createSkinImage(this->i_play_skip, "play-skip", vec2(193, 147), 94);
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_play_warning_arrow, "play-warningarrow", "SK_I_PLAYWARNINGARROW");
    this->createSkinImage(this->i_play_warning_arrow2, "play-warningarrow", vec2(167, 129), 128);
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_circular_metre, "circularmetre", "SK_I_CIRCULARMETRE");
    this->randomizeFilePath();
    this->createSkinImage(this->i_scorebar_bg, "scorebar-bg", vec2(695, 44), 27.5f);
    this->createSkinImage(this->i_scorebar_colour, "scorebar-colour", vec2(645, 10), 6.25f);
    this->createSkinImage(this->i_scorebar_marker, "scorebar-marker", vec2(24, 24), 15.0f, true);
    this->createSkinImage(this->i_scorebar_ki, "scorebar-ki", vec2(116, 116), 72.0f);
    this->createSkinImage(this->i_scorebad_ki_danger, "scorebar-kidanger", vec2(116, 116), 72.0f);
    this->createSkinImage(this->i_scorebar_ki_danger2, "scorebar-kidanger2", vec2(116, 116), 72.0f);
    this->randomizeFilePath();
    this->createSkinImage(this->i_section_pass, "section-pass", vec2(650, 650), 400.0f);
    this->randomizeFilePath();
    this->createSkinImage(this->i_section_fail, "section-fail", vec2(650, 650), 400.0f);
    this->randomizeFilePath();
    this->createSkinImage(this->i_input_overlay_bg, "inputoverlay-background", vec2(193, 55), 34.25f);
    this->createSkinImage(this->i_input_overlay_key, "inputoverlay-key", vec2(43, 46), 26.75f);

    this->randomizeFilePath();
    // clang-format off
#define MKPAIR_(hitimgname) std::pair<SkinImage *, std::string>{&this->i_##hitimgname, #hitimgname ""sv}
    for(const auto &[imgptr, str] : std::array{
            MKPAIR_(hit0),
            MKPAIR_(hit50),
            MKPAIR_(hit100), MKPAIR_(hit100k),
            MKPAIR_(hit300), MKPAIR_(hit300g), MKPAIR_(hit300k),
        }) {
        this->createSkinImage(*imgptr, str, vec2(128, 128), 42);
        imgptr->setAnimationFramerate(60);
    }
#undef MKPAIR_
    // clang-format on

    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_particle50, "particle50", "SK_I_PARTICLE50", true);
    this->loadUnsizedImage(this->i_particle100, "particle100", "SK_I_PARTICLE100", true);
    this->loadUnsizedImage(this->i_particle300, "particle300", "SK_I_PARTICLE300", true);

    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_slider_gradient, "slidergradient", "SK_I_SLIDERGRADIENT");
    this->randomizeFilePath();
    this->createSkinImage(this->i_sliderb, "sliderb", vec2(128, 128), 64, false, "");
    this->i_sliderb.setAnimationFramerate(/*45.0f*/ 50.0f);
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_slider_score_point, "sliderscorepoint", "SK_I_SLIDERSCOREPOINT");
    this->randomizeFilePath();
    this->createSkinImage(this->i_slider_follow_circle, "sliderfollowcircle", vec2(259, 259), 64);
    this->randomizeFilePath();
    this->loadUnsizedImage(
        this->i_slider_start_circle, "sliderstartcircle", "SK_I_SLIDERSTARTCIRCLE",
        !this->is_default);  // !m_bIsDefaultSkin ensures that default doesn't override user, in these special cases
    this->createSkinImage(this->i_slider_start_circle2, "sliderstartcircle", vec2(128, 128), 64, !this->is_default);
    this->loadUnsizedImage(this->i_slider_start_circle_overlay, "sliderstartcircleoverlay",
                           "SK_I_SLIDERSTARTCIRCLEOVERLAY", !this->is_default);
    this->createSkinImage(this->i_slider_start_circle_overlay2, "sliderstartcircleoverlay", vec2(128, 128), 64,
                          !this->is_default);
    this->i_slider_start_circle_overlay2.setAnimationFramerate(2);
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_slider_end_circle, "sliderendcircle", "SK_I_SLIDERENDCIRCLE", !this->is_default);
    this->createSkinImage(this->i_slider_end_circle2, "sliderendcircle", vec2(128, 128), 64, !this->is_default);
    this->loadUnsizedImage(this->i_slider_end_circle_overlay, "sliderendcircleoverlay", "SK_I_SLIDERENDCIRCLEOVERLAY",
                           !this->is_default);
    this->createSkinImage(this->i_slider_end_circle_overlay2, "sliderendcircleoverlay", vec2(128, 128), 64,
                          !this->is_default);
    this->i_slider_end_circle_overlay2.setAnimationFramerate(2);
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_slider_true_end, "slidertrueend", "SK_I_SLIDERTRUEEND");

    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_spinner_bg, "spinner-background", "SK_I_SPINNERBACKGROUND");
    this->loadUnsizedImage(this->i_spinner_circle, "spinner-circle", "SK_I_SPINNERCIRCLE");
    this->loadUnsizedImage(this->i_spinner_approach_circle, "spinner-approachcircle", "SK_I_SPINNERAPPROACHCIRCLE");
    this->loadUnsizedImage(this->i_spinner_bottom, "spinner-bottom", "SK_I_SPINNERBOTTOM");
    this->loadUnsizedImage(this->i_spinner_middle, "spinner-middle", "SK_I_SPINNERMIDDLE");
    this->loadUnsizedImage(this->i_spinner_middle2, "spinner-middle2", "SK_I_SPINNERMIDDLE2");
    this->loadUnsizedImage(this->i_spinner_top, "spinner-top", "SK_I_SPINNERTOP");
    this->loadUnsizedImage(this->i_spinner_spin, "spinner-spin", "SK_I_SPINNERSPIN");
    this->loadUnsizedImage(this->i_spinner_clear, "spinner-clear", "SK_I_SPINNERCLEAR");
    this->loadUnsizedImage(this->i_spinner_metre, "spinner-metre", "SK_I_SPINNERMETRE");
    this->loadUnsizedImage(this->i_spinner_glow, "spinner-glow", "SK_I_SPINNERGLOW");
    this->loadUnsizedImage(this->i_spinner_osu, "spinner-osu", "SK_I_SPINNEROSU");
    this->loadUnsizedImage(this->i_spinner_rpm, "spinner-rpm", "SK_I_SPINNERRPM");

    this->randomizeFilePath();
    this->createSkinImage(this->i_modselect_ez, "selection-mod-easy", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_nf, "selection-mod-nofail", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_ht, "selection-mod-halftime", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_hr, "selection-mod-hardrock", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_sd, "selection-mod-suddendeath", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_pf, "selection-mod-perfect", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_dt, "selection-mod-doubletime", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_nc, "selection-mod-nightcore", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_dc, "selection-mod-daycore", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_hd, "selection-mod-hidden", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_fl, "selection-mod-flashlight", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_rx, "selection-mod-relax", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_ap, "selection-mod-relax2", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_so, "selection-mod-spunout", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_auto, "selection-mod-autoplay", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_target, "selection-mod-target", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_sv2, "selection-mod-scorev2", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_td, "selection-mod-touchdevice", vec2(68, 66), 38);
    this->createSkinImage(this->i_modselect_cinema, "selection-mod-cinema", vec2(68, 66), 38);

    this->createSkinImage(this->i_mode_osu, "mode-osu", vec2(32, 32), 32);
    this->createSkinImage(this->i_mode_osu_small, "mode-osu-small", vec2(32, 32), 32);

    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_pause_continue, "pause-continue", "SK_I_PAUSE_CONTINUE");
    this->loadUnsizedImage(this->i_pause_replay, "pause-replay", "SK_I_PAUSE_REPLAY");
    this->loadUnsizedImage(this->i_pause_retry, "pause-retry", "SK_I_PAUSE_RETRY");
    this->loadUnsizedImage(this->i_pause_back, "pause-back", "SK_I_PAUSE_BACK");
    this->loadUnsizedImage(this->i_pause_overlay, "pause-overlay", "SK_I_PAUSE_OVERLAY");
    if(this->i_pause_overlay.img == MISSING_TEXTURE)
        this->loadUnsizedImage(this->i_pause_overlay, "pause-overlay", "SK_I_PAUSE_OVERLAY", true, "jpg");
    this->loadUnsizedImage(this->i_fail_bg, "fail-background", "SK_I_FAIL_BACKGROUND");
    if(this->i_fail_bg.img == MISSING_TEXTURE)
        this->loadUnsizedImage(this->i_fail_bg, "fail-background", "SK_I_FAIL_BACKGROUND", true, "jpg");
    this->loadUnsizedImage(this->i_unpause, "unpause", "SK_I_UNPAUSE");

    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_button_left, "button-left", "SK_I_BUTTON_LEFT");
    this->loadUnsizedImage(this->i_button_mid, "button-middle", "SK_I_BUTTON_MIDDLE");
    this->loadUnsizedImage(this->i_button_right, "button-right", "SK_I_BUTTON_RIGHT");
    this->randomizeFilePath();
    // the regular sprite scale (0.625 osu px per image px): skins continue its art in the song select bottom bar
    this->createSkinImage(this->i_menu_back2, "menu-back", vec2(225, 87), 87 * 0.625f);

    this->randomizeFilePath();

    // NOTE: scaling is ignored when drawing this specific element
    this->createSkinImage(this->i_sel_mode, "selection-mode", vec2(90, 90), 38);

    this->createSkinImage(this->i_sel_mode_over, "selection-mode-over", vec2(88, 90), 38);
    this->createSkinImage(this->i_sel_mods, "selection-mods", vec2(74, 90), 38);
    this->createSkinImage(this->i_sel_mods_over, "selection-mods-over", vec2(74, 90), 38);
    this->createSkinImage(this->i_sel_random, "selection-random", vec2(74, 90), 38);
    this->createSkinImage(this->i_sel_random_over, "selection-random-over", vec2(74, 90), 38);
    this->createSkinImage(this->i_sel_options, "selection-options", vec2(74, 90), 38);
    this->createSkinImage(this->i_sel_options_over, "selection-options-over", vec2(74, 90), 38);

    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_songselect_top, "songselect-top", "SK_I_SONGSELECT_TOP");
    this->loadUnsizedImage(this->i_songselect_bot, "songselect-bottom", "SK_I_SONGSELECT_BOTTOM");
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_menu_button_bg, "menu-button-background", "SK_I_MENU_BUTTON_BACKGROUND");
    this->createSkinImage(this->i_menu_button_bg2, "menu-button-background", vec2(699, 103), 64.0f);
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_star, "star", "SK_I_STAR");

    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_ranking_panel, "ranking-panel", "SK_I_RANKING_PANEL");
    this->loadUnsizedImage(this->i_ranking_graph, "ranking-graph", "SK_I_RANKING_GRAPH");
    this->loadUnsizedImage(this->i_ranking_title, "ranking-title", "SK_I_RANKING_TITLE");
    this->loadUnsizedImage(this->i_ranking_max_combo, "ranking-maxcombo", "SK_I_RANKING_MAXCOMBO");
    this->loadUnsizedImage(this->i_ranking_accuracy, "ranking-accuracy", "SK_I_RANKING_ACCURACY");

    this->loadUnsizedImage(this->i_ranking_a, "ranking-A", "SK_I_RANKING_A");
    this->loadUnsizedImage(this->i_ranking_b, "ranking-B", "SK_I_RANKING_B");
    this->loadUnsizedImage(this->i_ranking_c, "ranking-C", "SK_I_RANKING_C");
    this->loadUnsizedImage(this->i_ranking_d, "ranking-D", "SK_I_RANKING_D");
    this->loadUnsizedImage(this->i_ranking_s, "ranking-S", "SK_I_RANKING_S");
    this->loadUnsizedImage(this->i_ranking_sh, "ranking-SH", "SK_I_RANKING_SH");
    this->loadUnsizedImage(this->i_ranking_x, "ranking-X", "SK_I_RANKING_X");
    this->loadUnsizedImage(this->i_ranking_xh, "ranking-XH", "SK_I_RANKING_XH");

    this->createSkinImage(this->i_ranking_a_small, "ranking-A-small", vec2(34, 40), 128);
    this->createSkinImage(this->i_ranking_b_small, "ranking-B-small", vec2(34, 40), 128);
    this->createSkinImage(this->i_ranking_c_small, "ranking-C-small", vec2(34, 40), 128);
    this->createSkinImage(this->i_ranking_d_small, "ranking-D-small", vec2(34, 40), 128);
    this->createSkinImage(this->i_ranking_s_small, "ranking-S-small", vec2(34, 40), 128);
    this->createSkinImage(this->i_ranking_sh_small, "ranking-SH-small", vec2(34, 40), 128);
    this->createSkinImage(this->i_ranking_x_small, "ranking-X-small", vec2(34, 40), 128);
    this->createSkinImage(this->i_ranking_xh_small, "ranking-XH-small", vec2(34, 40), 128);

    this->createSkinImage(this->i_ranking_perfect, "ranking-perfect", vec2(478, 150), 128);

    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_beatmap_import_spinner, "beatmapimport-spinner", "SK_I_BEATMAP_IMPORT_SPINNER");
    this->loadUnsizedImage(this->i_circle_empty, "circle-empty", "SK_I_CIRCLE_EMPTY");
    this->loadUnsizedImage(this->i_circle_full, "circle-full", "SK_I_CIRCLE_FULL");
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_seek_triangle, "seektriangle", "SK_I_SEEKTRIANGLE");
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_user_icon, "user-icon", "SK_I_USER_ICON");
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_background_cube, "backgroundcube", "SK_I_FPOSU_BACKGROUNDCUBE", false, "png",
                           true /*force mipmaps*/, {}, true /*on demand*/);
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_menu_bg, "menu-background", "SK_I_MENU_BACKGROUND", false, "jpg");
    this->randomizeFilePath();
    this->loadUnsizedImage(this->i_skybox, "skybox", "SK_I_FPOSU_3D_SKYBOX", false, "png", false, {},
                           true /*on demand*/);

    // slider ticks
    this->loadSound(this->s_normal_slidertick, "normal-slidertick", "SK_S_NORMALSLIDERTICK",  //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_soft_slidertick, "soft-slidertick", "SK_S_SOFTSLIDERTICK",        //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_drum_slidertick, "drum-slidertick", "SK_S_DRUMSLIDERTICK",        //
                    OVERLAYABLE | SAMPLE);                                                    //

    // silder slides
    this->loadSound(this->s_normal_sliderslide, "normal-sliderslide", "SK_S_NORMALSLIDERSLIDE",  //
                    SAMPLE | LOOPING);                                                           //
    this->loadSound(this->s_soft_sliderslide, "soft-sliderslide", "SK_S_SOFTSLIDERSLIDE",        //
                    SAMPLE | LOOPING);                                                           //
    this->loadSound(this->s_drum_sliderslide, "drum-sliderslide", "SK_S_DRUMSLIDERSLIDE",        //
                    SAMPLE | LOOPING);                                                           //

    // slider whistles
    this->loadSound(this->s_normal_sliderwhistle, "normal-sliderwhistle", "SK_S_NORMALSLIDERWHISTLE",  //
                    SAMPLE | LOOPING);                                                                 //
    this->loadSound(this->s_soft_sliderwhistle, "soft-sliderwhistle", "SK_S_SOFTSLIDERWHISTLE",        //
                    SAMPLE | LOOPING);                                                                 //
    this->loadSound(this->s_drum_sliderwhistle, "drum-sliderwhistle", "SK_S_DRUMSLIDERWHISTLE",        //
                    SAMPLE | LOOPING);                                                                 //

    // hitcircle
    this->loadSound(this->s_normal_hitnormal, "normal-hitnormal", "SK_S_NORMALHITNORMAL",     //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_soft_hitnormal, "soft-hitnormal", "SK_S_SOFTHITNORMAL",           //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_drum_hitnormal, "drum-hitnormal", "SK_S_DRUMHITNORMAL",           //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_normal_hitwhistle, "normal-hitwhistle", "SK_S_NORMALHITWHISTLE",  //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_soft_hitwhistle, "soft-hitwhistle", "SK_S_SOFTHITWHISTLE",        //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_drum_hitwhistle, "drum-hitwhistle", "SK_S_DRUMHITWHISTLE",        //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_normal_hitfinish, "normal-hitfinish", "SK_S_NORMALHITFINISH",     //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_soft_hitfinish, "soft-hitfinish", "SK_S_SOFTHITFINISH",           //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_drum_hitfinish, "drum-hitfinish", "SK_S_DRUMHITFINISH",           //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_normal_hitclap, "normal-hitclap", "SK_S_NORMALHITCLAP",           //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_soft_hitclap, "soft-hitclap", "SK_S_SOFTHITCLAP",                 //
                    OVERLAYABLE | SAMPLE);                                                    //
    this->loadSound(this->s_drum_hitclap, "drum-hitclap", "SK_S_DRUMHITCLAP",                 //
                    OVERLAYABLE | SAMPLE);                                                    //

    // spinner
    this->loadSound(this->s_spinner_bonus, "spinnerbonus", "SK_S_SPINNERBONUS", OVERLAYABLE | SAMPLE | BEATMAP);
    this->loadSound(this->s_spinner_spin, "spinnerspin", "SK_S_SPINNERSPIN", SAMPLE | LOOPING | BEATMAP);

    // others
    this->loadSound(this->s_combobreak, "combobreak", "SK_S_COMBOBREAK", OVERLAYABLE | SAMPLE | BEATMAP);
    this->loadSound(this->s_fail, "failsound", "SK_S_FAILSOUND", BEATMAP);
    this->loadSound(this->s_applause, "applause", "SK_S_APPLAUSE", BEATMAP);
    for(size_t i = 0; const std::string_view grade : {"XH", "SH", "X", "S", "A", "B", "C", "D"}) {
        this->loadSound(this->s_applause_grades[i++], fmt::format("applause-{}", SString::to_lower(grade)),
                        fmt::format("SK_S_APPLAUSE_{}", grade), NO_DEFAULT);
    }
    this->loadSound(this->s_menu_hit, "menuhit", "SK_S_MENUHIT", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_menu_hover, "menuclick", "SK_S_MENUCLICK", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_check_on, "check-on", "SK_S_CHECKON", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_check_off, "check-off", "SK_S_CHECKOFF", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_shutter, "shutter", "SK_S_SHUTTER", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_metronome_high, "metronomehigh", "SK_S_METRONOMEHIGH", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_metronome_low, "metronomelow", "SK_S_METRONOMELOW", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_section_pass, "sectionpass", "SK_S_SECTIONPASS", BEATMAP);
    this->loadSound(this->s_section_fail, "sectionfail", "SK_S_SECTIONFAIL", BEATMAP);
    this->loadSound(this->s_nightcore_kick, "nightcore-kick", "SK_S_NIGHTCORE_KICK", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_nightcore_clap, "nightcore-clap", "SK_S_NIGHTCORE_CLAP", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_nightcore_hat, "nightcore-hat", "SK_S_NIGHTCORE_HAT", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_nightcore_finish, "nightcore-finish", "SK_S_NIGHTCORE_FINISH", OVERLAYABLE | SAMPLE);

    // UI feedback
    this->loadSound(this->s_message_sent, "key-confirm", "SK_S_MESSAGE_SENT", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_message_received, "message-received", "SK_S_MESSAGE_RECEIVED",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_deleting_text, "key-delete", "SK_S_DELETING_TEXT", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_moving_text_cursor, "key-movement", "SK_S_MOVING_TEXT_CURSOR", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_typing1, "key-press-1", "SK_S_TYPING_1", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_typing2, "key-press-2", "SK_S_TYPING_2", OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_typing3, "key-press-3", "SK_S_TYPING_3", OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_typing4, "key-press-4", "SK_S_TYPING_4", OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_menu_back, "menuback", "SK_S_MENU_BACK", OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_close_chat_tab, "click-close", "SK_S_CLOSE_CHAT_TAB", OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_click_button, "click-short-confirm", "SK_S_CLICK_BUTTON",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_hover_button, "click-short", "SK_S_HOVER_BUTTON", OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_click_back_button, "back-button-click", "SK_S_BACK_BUTTON_CLICK",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_hover_back_button, "back-button-hover", "SK_S_BACK_BUTTON_HOVER",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_click_main_menu_cube, "menu-play-click", "SK_S_CLICK_MAIN_MENU_CUBE",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_hover_main_menu_cube, "menu-play-hover", "SK_S_HOVER_MAIN_MENU_CUBE",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_click_sp, "menu-freeplay-click", "SK_S_CLICK_SINGLEPLAYER",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_hover_sp, "menu-freeplay-hover", "SK_S_HOVER_SINGLEPLAYER",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_click_mp, "menu-multiplayer-click", "SK_S_CLICK_MULTIPLAYER",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_hover_mp, "menu-multiplayer-hover", "SK_S_HOVER_MULTIPLAYER",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_click_edit, "menu-edit-click", "SK_S_CLICK_EDIT", OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_hover_edit, "menu-edit-hover", "SK_S_HOVER_EDIT", OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_click_options, "menu-options-click", "SK_S_CLICK_OPTIONS",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_hover_options, "menu-options-hover", "SK_S_HOVER_OPTIONS",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_click_exit, "menu-exit-click", "SK_S_CLICK_EXIT", OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_hover_exit, "menu-exit-hover", "SK_S_HOVER_EXIT", OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_expand, "select-expand", "SK_S_EXPAND", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_select_difficulty, "select-difficulty", "SK_S_SELECT_DIFFICULTY",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_sliderbar, "sliderbar", "SK_S_DRAG_SLIDER", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_match_confirm, "match-confirm", "SK_S_ALL_PLAYERS_READY", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_room_joined, "match-join", "SK_S_ROOM_JOINED", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_room_quit, "match-leave", "SK_S_ROOM_QUIT", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_room_not_ready, "match-notready", "SK_S_ROOM_NOT_READY", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_room_ready, "match-ready", "SK_S_ROOM_READY", OVERLAYABLE | SAMPLE);
    this->loadSound(this->s_match_start, "match-start", "SK_S_MATCH_START", OVERLAYABLE | SAMPLE);

    this->loadSound(this->s_pause_loop, "pause-loop", "SK_S_PAUSE_LOOP", LOOPING);
    this->loadSound(this->s_pause_hover, "pause-hover", "SK_S_PAUSE_HOVER", OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_click_pause_back, "pause-back-click", "SK_S_CLICK_QUIT_SONG",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_hover_pause_back, "pause-back-hover", "SK_S_HOVER_QUIT_SONG",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_click_pause_continue, "pause-continue-click", "SK_S_CLICK_RESUME_SONG",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_hover_pause_continue, "pause-continue-hover", "SK_S_HOVER_RESUME_SONG",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_click_pause_retry, "pause-retry-click", "SK_S_CLICK_RETRY_SONG",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
    this->loadSound(this->s_hover_pause_retry, "pause-retry-hover", "SK_S_HOVER_RETRY_SONG",
                    OVERLAYABLE | SAMPLE | NO_DEFAULT);
}

void Skin::loadBeatmapOverride(std::string_view folder, std::span<const std::string> sampleFiles,
                               std::optional<Color> sliderBorder, std::optional<Color> sliderTrackOverride, bool images,
                               bool sounds) {
    this->unloadBeatmapOverride();
    if(!images && !sounds) return;

    auto o = std::make_unique<BeatmapOverride>();
    o->dir = folder;
    if(!o->dir.ends_with('/')) o->dir.push_back('/');
    for(auto &file : Environment::getFilesInFolder(o->dir)) {
        o->files.insert(std::move(file));
    }
    o->images = images;
    o->sounds = sounds;
    o->slider_border = this->c_slider_border;
    o->slider_track_override = this->c_slider_track_override;
    o->slider_track_overridden = this->o_slider_track_overridden;
    this->beatmap_override = std::move(o);

    this->loadElements();

    if(sounds) {
        auto &ov = *this->beatmap_override;
        // the hitsound samples for custom sample indices ("soft-hitclap", "drum-slidertick3", ...)
        static constexpr ctll::fixed_string sample_pattern{
            "(normal|soft|drum)-(hit(normal|whistle|finish|clap)|slider(slide|whistle|tick))[0-9]*"};
        for(const auto &file : ov.files) {
            const size_t dot = file.rfind('.');
            if(dot == std::string::npos ||
               !Mc::ranges::any_of(SOUND_EXTENSIONS, [ext = std::string_view{file}.substr(dot)](auto e) {
                   return SString::strcase_equal(ext, e);
               })) {
                continue;
            }
            const std::string stem = SString::to_lower(std::string_view{file}.substr(0, dot));
            if(!ctre::match<sample_pattern>(stem) || ov.samples.contains(stem)) continue;
            std::string path = findBeatmapSound(*this, stem);
            if(path.empty()) continue;
            const bool loop = stem.contains("sliderslide") || stem.contains("sliderwhistle");
            ov.samples.emplace(stem, loadBeatmapSound(std::move(path), loop));
        }
    }
    this->updateBeatmapOverride(sampleFiles, sliderBorder, sliderTrackOverride);

    // (the skin's own sounds get theirs from VolumeOverlay::updateEffectVolume())
    const std::vector<Sound *> beatmapSamples = this->getBeatmapSamples();
    for(Sound *sound : beatmapSamples) sound->setBaseVolume(cv::volume_effects.getFloat());

    const auto &ov = *this->beatmap_override;
    debugLog("Skin: {} elements and {} samples from {}", ov.basic_images.size() + ov.skin_images.size(),
             beatmapSamples.size(), ov.dir);

    // (until the map's elements have loaded as well)
    this->is_ready = false;
}

void Skin::updateBeatmapOverride(std::span<const std::string> sampleFiles, std::optional<Color> sliderBorder,
                                 std::optional<Color> sliderTrackOverride) {
    auto *o = this->beatmap_override.get();
    if(!o) return;

    o->map_slider_border = sliderBorder;
    o->map_slider_track_override = sliderTrackOverride;
    if(o->images) {
        this->c_slider_border = sliderBorder.value_or(o->slider_border);
        this->c_slider_track_override = sliderTrackOverride.value_or(o->slider_track_override);
        this->o_slider_track_overridden = sliderTrackOverride || o->slider_track_overridden;
    }

    if(Mc::ranges::equal(o->sample_files, sampleFiles)) return;
    // a file that's still named keeps its sound, whatever its number is now
    Hash::unstable_stringmap<Sound *> loaded;
    for(size_t i = 0; i < o->file_samples.size(); i++) {
        loaded.emplace(std::move(o->sample_files[i]), o->file_samples[i]);
    }
    o->sample_files.assign(sampleFiles.begin(), sampleFiles.end());
    o->file_samples.clear();
    if(o->sounds) {
        o->file_samples.reserve(o->sample_files.size());
        for(const std::string &file : o->sample_files) {
            if(const auto it = loaded.find(file); it != loaded.end()) {
                o->file_samples.push_back(it->second);
                loaded.erase(it);
                continue;
            }
            // named with or without its extension
            std::string name = file;
            File::normalizeSlashes(name, '\\', '/');
            std::string path = this->getBeatmapFile(name);
            if(path.empty()) path = findBeatmapSound(*this, std::string_view{name}.substr(0, name.rfind('.')));
            Sound *sound = path.empty() ? nullptr : loadBeatmapSound(std::move(path), false);
            if(sound) sound->setBaseVolume(cv::volume_effects.getFloat());
            o->file_samples.push_back(sound);
        }
    }
    for(const auto &[name, sound] : loaded) {
        if(sound) resourceManager->destroyResource(sound);
    }
}

void Skin::copyBeatmapOverride(const Skin &other) {
    if(const auto *o = other.beatmap_override.get()) {
        this->loadBeatmapOverride(o->dir, o->sample_files, o->map_slider_border, o->map_slider_track_override,
                                  o->images, o->sounds);
    }
}

void Skin::unloadBeatmapOverride() {
    if(!this->beatmap_override) return;
    const auto o = std::move(this->beatmap_override);

    // (in reverse, so that an element replaced twice gets back what the skin had)
    for(auto &[ref, own] : Mc::ranges::reversed(o->basic_images)) {
        resourceManager->destroyResource(ref->img);
        *ref = own;
    }
    // (own then holds the map's, destroyed with o)
    for(auto &[ref, own] : Mc::ranges::reversed(o->skin_images)) {
        ref->swap(*own);
    }
    for(auto &[ref, own] : Mc::ranges::reversed(o->sounds_replaced)) {
        resourceManager->destroyResource(*ref);
        *ref = own;
    }
    for(const auto &[name, sound] : o->samples) {
        resourceManager->destroyResource(sound);
    }
    for(auto *sound : o->file_samples) {
        if(sound) resourceManager->destroyResource(sound);
    }

    this->c_slider_border = o->slider_border;
    this->c_slider_track_override = o->slider_track_override;
    this->o_slider_track_overridden = o->slider_track_overridden;
}

std::string Skin::getBeatmapFile(std::string_view filename) const {
    const auto *o = this->beatmap_override.get();
    if(!o) return {};
    if(const auto it = o->files.find(filename); it != o->files.end()) return o->dir + *it;
    // (one in a subfolder only as it's written, and never anything outside of the map's folder)
    if(filename.contains('/') && !filename.starts_with('/') &&
       Mc::ranges::none_of(SString::split(filename, '/'), [](std::string_view part) { return part == ".."; })) {
        std::string path = o->dir + std::string{filename};
        if(Environment::fileExists(path)) return path;
    }
    return {};
}

Sound *Skin::getBeatmapSample(std::string_view name) const {
    const auto *o = this->beatmap_override.get();
    if(!o) return nullptr;
    const auto it = o->samples.find(name);
    return it != o->samples.end() ? it->second : nullptr;
}

Sound *Skin::getBeatmapFileSample(u16 filename) const {
    const auto *o = this->beatmap_override.get();
    if(!o || filename == 0 || filename > o->file_samples.size()) return nullptr;
    return o->file_samples[filename - 1];
}

std::vector<Sound *> Skin::getBeatmapSamples() const {
    std::vector<Sound *> ret;
    if(const auto *o = this->beatmap_override.get()) {
        for(const auto &[ref, own] : o->sounds_replaced) ret.push_back(*ref);
        for(const auto &[name, sound] : o->samples) ret.push_back(sound);
        for(auto *sound : o->file_samples) {
            if(sound) ret.push_back(sound);
        }
    }
    return ret;
}

void Skin::reloadSounds() {
    std::vector<Resource *> toReload{this->sounds.begin(), this->sounds.end()};
    for(auto *sound : this->getBeatmapSamples()) toReload.push_back(sound);
    resourceManager->reloadResources(toReload, cv::skin_async.getBool());
}

bool Skin::parseSkinINI(std::string_view filepath, std::vector<std::pair<ConVar *, std::string>> &convarValues,
                        TextColors &textColors) {
    std::string fileContent;

    size_t fileSize{0};
    {
        File file(filepath);
        if(!file.canRead() || !(fileSize = file.getFileSize())) {
            debugLog("OsuSkin Error: Couldn't load {:s}", filepath);
            return false;
        }
        // convert possible non-UTF8 file to UTF8
        fileContent = UniString::to_utf8(file.readToString());
        // close the file here
    }

    enum class SkinSection : u8 {
        GENERAL,
        COLOURS,
        FONTS,
        NEOMOD,
    };

    bool hasNonEmptyLines = false;

    std::array<std::optional<Color>, 8> tempColors;

    // osu! defaults to [General] and loads properties even before the actual section start
    SkinSection curBlock = SkinSection::GENERAL;
    using enum SkinSection;

    for(const auto curLine : SString::split_newlines(fileContent)) {
        // ignore comments, but only if at the beginning of a line
        if(curLine.empty() || SString::is_comment(curLine)) continue;
        hasNonEmptyLines = true;

        // section detection
        if(curLine.find("[General]") != std::string::npos) {
            curBlock = GENERAL;
            continue;
        } else if(curLine.find("[Colours]") != std::string::npos || curLine.find("[Colors]") != std::string::npos) {
            curBlock = COLOURS;
            continue;
        } else if(curLine.find("[Fonts]") != std::string::npos) {
            curBlock = FONTS;
            continue;
        } else if(curLine.find("[" PACKAGE_NAME "]") != std::string::npos ||
                  curLine.find("[neosu]") != std::string::npos) {
            curBlock = NEOMOD;
            continue;
        }

        switch(curBlock) {
// to go to the next line after we successfully parse a line
#define PARSE_LINE(...) \
    if(!!(Parsing::parse(curLine, __VA_ARGS__))) break;

            case GENERAL: {
                std::string version;
                if(Parsing::parse(curLine, "Version", ':', &version)) {
                    if((version.find("latest") != std::string::npos) || (version.find("User") != std::string::npos)) {
                        this->version = 2.5f;
                    } else {
                        PARSE_LINE("Version", ':', &this->version);
                    }
                    break;
                }

                PARSE_LINE("CursorRotate", ':', &this->o_cursor_rotate);
                PARSE_LINE("CursorCentre", ':', &this->o_cursor_centered);
                PARSE_LINE("CursorExpand", ':', &this->o_cursor_expand);
                PARSE_LINE("LayeredHitSounds", ':', &this->o_layered_hitsounds);
                PARSE_LINE("SliderBallFlip", ':', &this->o_sliderball_flip);
                PARSE_LINE("AllowSliderBallTint", ':', &this->o_allow_sliderball_tint);
                PARSE_LINE("AllowSliderTrueEndTint", ':', &this->o_allow_slider_true_end_tint);
                PARSE_LINE("HitCircleOverlayAboveNumber", ':', &this->o_hitcircle_overlay_above_number);
                PARSE_LINE("SpinnerFadePlayfield", ':', &this->o_spinner_fade_playfield);
                PARSE_LINE("SpinnerFrequencyModulate", ':', &this->o_spinner_frequency_modulate);
                PARSE_LINE("SpinnerNoBlink", ':', &this->o_spinner_no_blink);

                // https://osu.ppy.sh/community/forums/topics/314209
                PARSE_LINE("HitCircleOverlayAboveNumer", ':', &this->o_hitcircle_overlay_above_number);

                if(Parsing::parse(curLine, "SliderStyle", ':', &this->slider_style)) {
                    if(this->slider_style != 1 && this->slider_style != 2) this->slider_style = 2;
                    break;
                }

                if(Parsing::parse(curLine, "AnimationFramerate", ':', &this->anim_framerate)) {
                    if(this->anim_framerate < 0.f) this->anim_framerate = 0.f;
                    break;
                }

                break;
            }

            case COLOURS: {
                u8 comboNum, r, g, b;  // NOLINT(cppcoreguidelines-init-variables)

                if(Parsing::parse(curLine, "Combo", &comboNum, ':', &r, ',', &g, ',', &b)) {
                    if(comboNum >= 1 && comboNum <= 8) tempColors[comboNum - 1] = rgb(r, g, b);
                    break;
                } else if(Parsing::parse(curLine, "SpinnerApproachCircle", ':', &r, ',', &g, ',', &b))
                    this->c_spinner_approach_circle = rgb(r, g, b);
                else if(Parsing::parse(curLine, "SpinnerBackground", ':', &r, ',', &g, ',', &b))
                    this->c_spinner_bg = rgb(r, g, b);
                else if(Parsing::parse(curLine, "SliderBall", ':', &r, ',', &g, ',', &b))
                    this->c_slider_ball = rgb(r, g, b);
                else if(Parsing::parse(curLine, "SliderBorder", ':', &r, ',', &g, ',', &b))
                    this->c_slider_border = rgb(r, g, b);
                else if(Parsing::parse(curLine, "SliderTrackOverride", ':', &r, ',', &g, ',', &b)) {
                    this->c_slider_track_override = rgb(r, g, b);
                    this->o_slider_track_overridden = true;
                } else if(Parsing::parse(curLine, "SliderTrueEndTint", ':', &r, ',', &g, ',', &b))
                    this->c_slider_true_end_tint = rgb(r, g, b);
                else if(Parsing::parse(curLine, "SongSelectActiveText", ':', &r, ',', &g, ',', &b))
                    textColors.song_select_active = rgb(r, g, b);
                else if(Parsing::parse(curLine, "SongSelectInactiveText", ':', &r, ',', &g, ',', &b))
                    textColors.song_select_inactive = rgb(r, g, b);
                else if(Parsing::parse(curLine, "InputOverlayText", ':', &r, ',', &g, ',', &b))
                    textColors.input_overlay = rgb(r, g, b);

                break;
            }

            case FONTS: {
                PARSE_LINE("ComboOverlap", ':', &this->combo_overlap_amt);
                PARSE_LINE("ScoreOverlap", ':', &this->score_overlap_amt);
                PARSE_LINE("HitCircleOverlap", ':', &this->hitcircle_overlap_amt);

                PARSE_LINE("ComboPrefix", ':', &this->combo_prefix);
                PARSE_LINE("ScorePrefix", ':', &this->score_prefix);
                PARSE_LINE("HitCirclePrefix", ':', &this->hitcircle_prefix);
                break;
            }
#undef PARSE_LINE

            case NEOMOD: {
                const size_t pos = curLine.find(':');
                if(pos == std::string::npos) break;

                std::string name, value;

                // (only collected here: load() applies them)
                if(Parsing::parse(curLine.substr(0, pos), &name) && Parsing::parse(curLine.substr(pos + 1), &value)) {
                    auto *cvar = cvars().getConVarByName(name);
                    if(cvar) {
                        convarValues.emplace_back(cvar, std::move(value));
                    } else {
                        debugLog("Skin wanted to set cvar '{}' to '{}', but it doesn't exist!", name, value);
                    }
                }

                break;
            }
        }
    }

    if(!hasNonEmptyLines) return false;

    for(const auto &tempCol : tempColors) {
        if(tempCol.has_value()) {
            this->c_combo_colors.push_back(tempCol.value());
        }
    }

    for(std::string *prefix_ref : {&this->combo_prefix, &this->score_prefix, &this->hitcircle_prefix}) {
        Skin::fixupPrefix(*prefix_ref, this->skin_dir);
    }

    return true;
}

void Skin::parseFallbackPrefixes(const std::string &iniPath) {
    const std::string content{UniString::to_utf8(File{iniPath}.readToString())};
    if(content.empty()) return;

    bool inFonts = false;
    for(const auto curLine : SString::split_newlines(content)) {
        if(curLine.empty() || SString::is_comment(curLine)) continue;
        if(curLine.find("[Fonts]") != std::string::npos) {
            inFonts = true;
            continue;
        }
        if(curLine.starts_with('[')) {
            inFonts = false;
            continue;
        }
        if(!inFonts) continue;

        Parsing::parse(curLine, "ComboPrefix", ':', &this->fallback_combo_prefix);
        Parsing::parse(curLine, "ScorePrefix", ':', &this->fallback_score_prefix);
        Parsing::parse(curLine, "HitCirclePrefix", ':', &this->fallback_hitcircle_prefix);
    }

    for(std::string *prefix_ref :
        {&this->fallback_combo_prefix, &this->fallback_score_prefix, &this->fallback_hitcircle_prefix}) {
        Skin::fixupPrefix(*prefix_ref, this->fallback_dir);
    }
}

// fixup incorrectly-cased subfolder prefixes for compatibility with case-sensitive filesystems
// e.g. "Images\\Main\\score" where on disk it's "images/main/"
// TODO: have a check to determine whether the current filesystem is case-insensitive already
void Skin::fixupPrefix(std::string &prefix, const std::string &baseDir) {
    if(prefix.empty()) return;

    File::normalizeSlashes(prefix, '\\', '/');
    if(!prefix.contains('/')) return;  // no subdirectory, nothing to fix

    const bool debug = cv::debug_osu.getBool() || cv::debug_file.getBool();

    // split into directory components + filename prefix (last element)
    auto parts = SString::split<std::string>(prefix, '/');
    const auto filename_prefix = std::move(parts.back());
    parts.pop_back();

    // walk directory components, fixing case against what's actually on disk
    std::string cur_path = baseDir;
    for(auto &dir_part : parts) {
        auto folders = Environment::getFoldersInFolder(cur_path);
        Hash::unstable_ncase_set<std::string> folders_nocase(folders.begin(), folders.end());

        if(auto it = folders_nocase.find(dir_part); it != folders_nocase.end()) {
            logIf(debug, "prefix fixup: matched '{}' -> '{}' in {}", dir_part, *it, cur_path);
            dir_part = *it;
            if(!cur_path.ends_with('/')) cur_path += '/';
            cur_path += *it;
        } else {
            logIf(debug, "prefix fixup: '{}' not found in {}, leaving as-is", dir_part, cur_path);
            break;
        }
    }

    // reassemble: dir1/dir2/.../filenameprefix
    prefix.clear();
    for(const auto &dir_part : parts) {
        prefix += dir_part;
        prefix += '/';
    }
    prefix += filename_prefix;
    logIf(debug, "prefix fixup result: {}", prefix);
}

Color Skin::getComboColorForCounter(int i, int offset, std::span<const Color> beatmapColors) const {
    i += cv::skin_color_index_add.getInt();
    i = Mc::max(i, 0);

    if(beatmapColors.size() > 0 && !cv::ignore_beatmap_combo_colors.getBool()) {
        return beatmapColors[(i + offset) % beatmapColors.size()];
    }

    // since we ignore map colors, we should also ignore map color skips
    if(beatmapColors.size() > 0 && cv::ignore_beatmap_combo_colors.getBool()) {
        offset = 0;
    }

    if(this->c_combo_colors.size() > 0)
        return this->c_combo_colors[(i + offset) % this->c_combo_colors.size()];
    else
        return argb(255, 0, 255, 0);
}

void Skin::randomizeFilePath() {
    if(this->hasRandomElements() && !this->beatmap_override)
        this->search_dirs[0] = this->filepaths_for_random_skin[prand() % this->filepaths_for_random_skin.size()];
}

void Skin::createSkinImage(SkinImage &ref, const std::string &skinElementName, vec2 baseSizeForScaling2x, float osuSize,
                           bool ignoreDefaultSkin, const std::string &animationSeparator) {
    if(auto *o = this->beatmap_override.get()) {
        if(!o->images) return;
        std::unique_ptr<SkinImage> img{new SkinImage()};
        img->init(this, skinElementName, baseSizeForScaling2x, osuSize, animationSeparator, true);
        if(img->isMissingTexture()) return;
        ref.swap(*img);
        o->skin_images.emplace_back(&ref, std::move(img));
        return;
    }

    assert(!ref.isReady());

    this->skin_images.push_back(&ref);
    ref.init(this, skinElementName, baseSizeForScaling2x, osuSize, animationSeparator, ignoreDefaultSkin);
    if(ref.isMissingTexture()) {
        this->load_missing_images.push_back(skinElementName);
    }
}

void Skin::loadUnsizedImage(BasicSkinImage &ref, const std::string &skinElementName, const std::string &resourceName,
                            bool ignoreDefaultSkin, const std::string &fileExtension, bool forceLoadMipmaps,
                            const std::string &overrideDir, bool onDemand) {
    const bool use_mipmaps = cv::skin_mipmaps.getBool() || forceLoadMipmaps;

    // map overrides never load @2x images
    if(auto *o = this->beatmap_override.get()) {
        if(!o->images || !overrideDir.empty()) return;
        std::string path = this->getBeatmapFile(fmt::format("{}.{}", skinElementName, fileExtension));
        if(path.empty()) return;

        o->basic_images.emplace_back(&ref, ref);
        if(cv::skin_async.getBool()) resourceManager->requestNextLoadAsync();
        ref.img = resourceManager->loadImageAbsUnnamed(std::move(path), use_mipmaps);
        ref.scale_mul = 1;
        ref.is_default = false;
        return;
    }

    assert(ref == MISSING_TEXTURE);

    const size_t n_dirs = overrideDir.empty() ? (ignoreDefaultSkin ? 1 : this->search_dirs.size()) : 1;

    const bool load_hd = cv::skin_hd.getBool();
    const bool load_async = cv::skin_async.getBool();

    // forward iteration: first match wins
    bool exported = false;
    for(size_t i = 0; i < n_dirs; i++) {
        const auto &dir = overrideDir.empty() ? this->search_dirs[i] : overrideDir;

        std::string base = dir;
        base.append(skinElementName);

        std::string path_2x = base;
        path_2x.append("@2x.");
        path_2x.append(fileExtension);

        std::string path_1x = base;
        path_1x.append(".");
        path_1x.append(fileExtension);
        const bool exists_2x = Environment::fileExists(path_2x);
        const bool exists_1x = Environment::fileExists(path_1x);

        if(!exists_2x && !exists_1x) continue;

        // the first dir that has the image supplies it to an export, even if skin_hd makes it load from further down
        // (what's always taken from the default skin isn't part of this one)
        if(!exported && overrideDir.empty()) {
            if(exists_2x) {
                this->files_for_export.push_back(
                    {.dir = dir, .path = path_2x, .name = fmt::format("{}@2x.{}", skinElementName, fileExtension)});
            }
            if(exists_1x) {
                this->files_for_export.push_back(
                    {.dir = dir, .path = path_1x, .name = fmt::format("{}.{}", skinElementName, fileExtension)});
            }
            exported = true;
        }

        // only the built-in default dir (last entry for non-default skins) uses _DEFAULT naming;
        // primary and fallback dirs use unnamed resources tracked in this->resources.
        // compare against full search_dirs size, not n_dirs, since ignoreDefaultSkin truncates n_dirs.
        // overrideDir loads are also cached (they explicitly target the default dir).
        const bool is_cached_default = !this->is_default && (!overrideDir.empty() || i == this->search_dirs.size() - 1);

        std::string res_name;
        if(is_cached_default) {
            res_name = resourceName;
            res_name.append("_DEFAULT");
        }

        // (a dir with only the @2x one doesn't count without skin_hd)
        const bool use_2x = load_hd && exists_2x;
        if(!use_2x && !exists_1x) continue;

        ref.scale_mul = use_2x ? 2 : 1;
        ref.is_default = is_cached_default;
        std::string &path = use_2x ? path_2x : path_1x;

        if(onDemand) {
            this->on_demand_images.push_back(OnDemandImage{
                .element = &ref, .path = std::move(path), .resourceName = std::move(res_name), .mipmaps = use_mipmaps});
            return;
        }

        if(load_async) resourceManager->requestNextLoadAsync();
        ref.img = resourceManager->loadImageAbs(std::move(path), res_name, use_mipmaps);
        break;
    }

    if(ref.img != MISSING_TEXTURE) {
        this->basic_images.push_back(&ref);
    } else {
        this->load_missing_images.push_back(skinElementName);
    }
}

const BasicSkinImage &Skin::request(const BasicSkinImage &element) const {
    if(element.img != MISSING_TEXTURE) return element;

    const auto it = Mc::ranges::find(this->on_demand_images, &element, &OnDemandImage::element);
    if(it == this->on_demand_images.end()) return element;

    if(cv::skin_async.getBool()) resourceManager->requestNextLoadAsync();
    it->element->img = resourceManager->loadImageAbs(it->path, it->resourceName, it->mipmaps);
    return element;
}

void Skin::loadSound(Sound *&ref, const std::string &skinElementName, const std::string &resourceName, u8 flags) {
    const bool isOverlayable = !!(flags & OVERLAYABLE);
    const bool isSample = !!(flags & SAMPLE);
    const bool loop = !!(flags & LOOPING);
    const bool fallback_to_default = !(flags & NO_DEFAULT);

    if(auto *o = this->beatmap_override.get()) {
        if(!o->sounds || !(flags & BEATMAP)) return;
        std::string path;
        for(const auto ext : SOUND_EXTENSIONS) {
            if(!(path = this->getBeatmapFile(skinElementName + std::string{ext})).empty()) break;
        }
        if(path.empty()) return;

        o->sounds_replaced.emplace_back(&ref, ref);
        if(cv::skin_async.getBool()) resourceManager->requestNextLoadAsync();
        ref = resourceManager->loadSoundAbs(std::move(path), "", !isSample, isOverlayable, loop);
        return;
    }

    assert(!ref);

    this->randomizeFilePath();

    // find first existing file with any supported audio extension
    auto find_sound_file = [](const std::string &dir, const std::string &name) -> std::string {
        for(const auto ext : SOUND_EXTENSIONS) {
            std::string path = dir;
            path.append(name);
            path.append(ext);
            if(Environment::fileExists(path)) return path;
        }
        return {};
    };

    const size_t n_dirs = fallback_to_default ? this->search_dirs.size() : 1;

    for(size_t i = 0; i < n_dirs; i++) {
        if(i == 0 && isSample && !cv::skin_use_skin_hitsounds.getBool()) continue;

        std::string path = find_sound_file(this->search_dirs[i], skinElementName);
        if(path.empty()) continue;
        this->files_for_export.push_back(
            {.dir = this->search_dirs[i], .path = path, .name = skinElementName + path.substr(path.rfind('.'))});

        // only the built-in default dir (last entry for non-default skins) uses _DEFAULT naming.
        // compare against full search_dirs size, not n_dirs, since ignoreDefaultSkin truncates n_dirs
        const bool is_default_dir = !this->is_default && (i == this->search_dirs.size() - 1);

        // _DEFAULT sounds are cached forever by ResourceManager.
        // the others are unnamed, so the previous skin can keep playing sounds until replaced.
        if(cv::skin_async.getBool()) resourceManager->requestNextLoadAsync();
        ref = resourceManager->loadSoundAbs(std::move(path), is_default_dir ? resourceName + "_DEFAULT" : "", !isSample,
                                            isOverlayable, loop);
        break;
    }

    if(ref == nullptr) {
        this->load_missing_sounds.push_back(skinElementName);
    } else {
        this->sounds.push_back(ref);
    }

    return;
}

Sound *Skin::getApplause(ScoreGrade grade) const {
    const auto index = (size_t)grade;
    if(index >= this->s_applause_grades.size() || !this->s_applause_grades[index]) return this->s_applause;
    return this->s_applause_grades[index];
}

const BasicSkinImage &Skin::getGradeImageLarge(ScoreGrade grade) const {
    using enum ScoreGrade;
    switch(grade) {
        case XH:
            return this->i_ranking_xh;
        case SH:
            return this->i_ranking_sh;
        case X:
            return this->i_ranking_x;
        case S:
            return this->i_ranking_s;
        case A:
            return this->i_ranking_a;
        case B:
            return this->i_ranking_b;
        case C:
            return this->i_ranking_c;
        default:
            return this->i_ranking_d;
    }
}

const SkinImage &Skin::getGradeImageSmall(ScoreGrade grade) const {
    using enum ScoreGrade;
    switch(grade) {
        case XH:
            return this->i_ranking_xh_small;
        case SH:
            return this->i_ranking_sh_small;
        case X:
            return this->i_ranking_x_small;
        case S:
            return this->i_ranking_s_small;
        case A:
            return this->i_ranking_a_small;
        case B:
            return this->i_ranking_b_small;
        case C:
            return this->i_ranking_c_small;
        default:
            return this->i_ranking_d_small;
    }
}

void Skin::getModImagesForMods(std::vector<SkinImage Skin::*> &outVec, const Replay::Mods &mods) {
    using enum ModFlags;

    const bool modSS = flags::has<Perfect>(mods.flags);
    const bool modSD = flags::has<SuddenDeath>(mods.flags);

    // only for exact values
    const bool pitchCore = flags::has<NoPitchCorrection>(mods.flags);
    const bool modNC = mods.speed == 1.5f && pitchCore;
    const bool modDT = mods.speed == 1.5f && !modNC;  // only show dt/nc, not both

    const bool modDC = mods.speed == 0.75f && pitchCore;
    const bool modHT = mods.speed == 0.75f && !modDC;

    if(flags::has<NoFail>(mods.flags)) outVec.push_back(&Skin::i_modselect_nf);
    if(flags::has<Easy>(mods.flags)) outVec.push_back(&Skin::i_modselect_ez);
    if(flags::has<TouchDevice>(mods.flags)) outVec.push_back(&Skin::i_modselect_td);
    if(flags::has<Hidden>(mods.flags)) outVec.push_back(&Skin::i_modselect_hd);
    if(flags::has<HardRock>(mods.flags)) outVec.push_back(&Skin::i_modselect_hr);
    if(modSD && !modSS) outVec.push_back(&Skin::i_modselect_sd);
    if(modDT) outVec.push_back(&Skin::i_modselect_dt);
    if(flags::has<Relax>(mods.flags)) outVec.push_back(&Skin::i_modselect_rx);
    if(modHT)
        outVec.push_back(&Skin::i_modselect_ht);
    else if(modDC)
        outVec.push_back(&Skin::i_modselect_dc);  // idk where this should actually go since osu doesn't have it
    if(modNC) outVec.push_back(&Skin::i_modselect_nc);
    if(flags::has<Flashlight>(mods.flags)) outVec.push_back(&Skin::i_modselect_fl);
    if(flags::has<Autoplay>(mods.flags)) outVec.push_back(&Skin::i_modselect_auto);
    if(flags::has<SpunOut>(mods.flags)) outVec.push_back(&Skin::i_modselect_so);
    if(flags::has<Autopilot>(mods.flags)) outVec.push_back(&Skin::i_modselect_ap);
    if(modSS) outVec.push_back(&Skin::i_modselect_pf);
    if(flags::has<Target>(mods.flags)) outVec.push_back(&Skin::i_modselect_target);
    if(flags::has<ScoreV2>(mods.flags)) outVec.push_back(&Skin::i_modselect_sv2);

    return;
}

void Skin::getModImagesForMods(std::vector<SkinImage Skin::*> &outVec, LegacyFlags flags) {
    return Skin::getModImagesForMods(outVec, Replay::Mods::from_legacy(flags));
}
