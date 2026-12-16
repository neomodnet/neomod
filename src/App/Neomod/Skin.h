#pragma once
// Copyright (c) 2015, PG, 2024-2025, kiwec, 2025-2026, WH, All rights reserved.
#include "noinclude.h"
#include "Color.h"
#include "Vectors.h"
#include "Image.h"
#include "SkinImage.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class Image;
class Sound;
class Resource;
class ConVar;

class SkinImage;

enum class ScoreGrade : uint8_t;

extern Image *MISSING_TEXTURE;

namespace Replay {
struct Mods;
}
enum class LegacyFlags : u32;

struct BasicSkinImage;
struct Skin;

// minimal Image wrapper for some cached info (not a full SkinImage, which is used for pre-sized/animated images)
struct BasicSkinImage final {
    BasicSkinImage() = default;
    BasicSkinImage(Image *img) : img(img) {}

    Image *img{MISSING_TEXTURE};

    // passthroughs
    void bind(unsigned int textureUnit = 0) const { return img->bind(textureUnit); }
    void unbind() const { return img->unbind(); }
    [[nodiscard]] inline const std::string &getName() const { return img->getName(); }
    [[nodiscard]] inline i32 getWidth() const { return img->getWidth(); }
    [[nodiscard]] inline i32 getHeight() const { return img->getHeight(); }
    [[nodiscard]] inline ivec2 getSize() const { return img->getSize(); }

    [[nodiscard]] inline bool isFromDefault() const { return this->is_default; }

    // 1.0 or 2.0 (depending on loaded with @2x or not)
    [[nodiscard]] inline f32 scale() const { return static_cast<f32>(this->scale_mul); }

    inline Image *operator->() const noexcept { return img; }
    inline operator Image *() const noexcept { return img; }
    inline explicit operator bool() const noexcept { return !!img; }
    inline bool operator==(Image *other) const noexcept { return img == other; }

   private:
    friend struct Skin;

    i8 scale_mul{1};
    bool is_default{false};
};

struct Skin final {
    NOCOPY_NOMOVE(Skin)
   private:
    // custom
    void randomizeFilePath();

    struct TextColors;
    // (convarValues: what the [neomod] section wants convars to be, textColors: the [Colours] it sets for text over
    // elements, both for load() to apply)
    bool parseSkinINI(std::string_view filepath, std::vector<std::pair<ConVar *, std::string>> &convarValues,
                      TextColors &textColors);
    void parseFallbackPrefixes(const std::string &iniPath);
    static void fixupPrefix(std::string &prefix, const std::string &baseDir);

    void createSkinImage(SkinImage &ref, const std::string &skinElementName, vec2 baseSizeForScaling2x, f32 osuSize,
                         bool ignoreDefaultSkin = false, const std::string &animationSeparator = "-");
    // (onDemand: only find the file, request() loads it)
    void loadUnsizedImage(BasicSkinImage &ref, const std::string &skinElementName, const std::string &resourceName,
                          bool ignoreDefaultSkin = false, const std::string &fileExtension = "png",
                          bool forceLoadMipmaps = false, const std::string &overrideDir = {}, bool onDemand = false);

    enum LoadSoundFlags : u8 {
        OVERLAYABLE = (1 << 0),
        SAMPLE = (1 << 1),  // STREAM = !SAMPLE
        LOOPING = (1 << 2),
        NO_DEFAULT = (1 << 3),  // don't fallback to default skin if missing
        BEATMAP = (1 << 4)      // a map may override it (unless ignore_beatmap_samples)
    };
    void loadSound(Sound *&ref, const std::string &skinElementName, const std::string &resourceName, u8 flags = {});

    void load();
    void loadElements();

    struct BeatmapOverride;
    std::unique_ptr<BeatmapOverride> beatmap_override;

    // where the elements loaded on demand come from
    struct OnDemandImage {
        BasicSkinImage *element;
        std::string path;
        std::string resourceName;
        bool mipmaps;
    };
    std::vector<OnDemandImage> on_demand_images;

    // only used for logging after load()ing
    std::vector<std::string> load_missing_sounds;
    std::vector<std::string> load_missing_images;

   public:
    // the audio formats a sound element can come in, in the order they're looked for
    static constexpr std::array<std::string_view, 4> SOUND_EXTENSIONS{".wav", ".mp3", ".ogg", ".flac"};
    // whether a file can be an element or the skin.ini, judging by its name
    [[nodiscard]] static bool isElementFile(std::string_view path);

    struct Folder {
        std::string name;
        std::string dir;  // with a trailing slash
    };
    // the selectable skins: the local skins folder, then the osu! one (a local skin shadows an osu! one of the same name)
    [[nodiscard]] static std::vector<Folder> findFolders(std::string_view osuSkinsDir);

    Skin(std::string name, std::string filepath, std::string fallbackDir = "");
    ~Skin();
    void destroy(bool everything = false);

    void update(bool isInPlayMode, bool isPlaying, i32 curMusicPos);

    [[nodiscard]] bool isReady() const;

    // a map's folder replaces what it has of the skin's images (with the map's slider colours) and of its sounds (with
    // the files its hit samples name), until it's unloaded
    void loadBeatmapOverride(std::string_view folder, std::span<const std::string> sampleFiles,
                             std::optional<Color> sliderBorder, std::optional<Color> sliderTrackOverride, bool images,
                             bool sounds);
    void unloadBeatmapOverride();
    // the override map changed in place: the files its hit samples name now and its slider colours. sounds are kept by
    // file name, so only new names load
    void updateBeatmapOverride(std::span<const std::string> sampleFiles, std::optional<Color> sliderBorder,
                               std::optional<Color> sliderTrackOverride);
    // loads the override `other` has
    void copyBeatmapOverride(const Skin &other);
    void reloadSounds();

    [[nodiscard]] std::string getBeatmapFile(std::string_view filename) const;
    [[nodiscard]] inline bool hasBeatmapOverride() const { return !!this->beatmap_override; }

    [[nodiscard]] Sound *getBeatmapSample(std::string_view name) const;  // name == "drum-slidertick3"
    [[nodiscard]] Sound *getBeatmapFileSample(u16 filename) const;       // filename == HITSAMPLE_BITS::filename
    [[nodiscard]] std::vector<Sound *> getBeatmapSamples() const;        // every sound loaded from the map folder

    // drawable helpers
    // the colour of the i-th combo, skipped ahead by offset: one of the map's colours unless they're ignored, else the skin's
    [[nodiscard]] Color getComboColorForCounter(int i, int offset, std::span<const Color> beatmapColors = {}) const;

    // these theoretically "should" match osu!stable mod image stacking order (by increasing bit position)
    static void getModImagesForMods(std::vector<SkinImage Skin::*> &outVec, LegacyFlags flags);
    static void getModImagesForMods(std::vector<SkinImage Skin::*> &outVec, const Replay::Mods &mods);

    inline static std::vector<SkinImage Skin::*> getModImagesForMods(LegacyFlags flags) {
        std::vector<SkinImage Skin::*> ret;
        getModImagesForMods(ret, flags);
        return ret;
    }
    inline static std::vector<SkinImage Skin::*> getModImagesForMods(const Replay::Mods &mods) {
        std::vector<SkinImage Skin::*> ret;
        getModImagesForMods(ret, mods);
        return ret;
    }

    // large elements only some modes draw (FPoSu's skybox and cube) are found when the skin loads, but only read from
    // disk the first time they're requested: draw what request() returns, and skip it while it isn't GPU-ready
    [[nodiscard]] const BasicSkinImage &request(const BasicSkinImage &element) const;

    [[nodiscard]] const BasicSkinImage &getGradeImageLarge(ScoreGrade grade) const;
    [[nodiscard]] const SkinImage &getGradeImageSmall(ScoreGrade grade) const;
    // the applause of a grade: its own sample ("applause-s") if there is one, the plain one otherwise
    [[nodiscard]] Sound *getApplause(ScoreGrade grade) const;

    [[nodiscard]] inline bool useSmoothCursorTrail() const { return this->i_cursor_middle.img != MISSING_TEXTURE; }
    // whether the elements come from random skins (skin_random_elements) instead of the skin's own folder
    [[nodiscard]] inline bool hasRandomElements() const {
        return this->o_random_elements && !this->filepaths_for_random_skin.empty();
    }

    std::string name;           // the skin name by itself
    std::string skin_dir;       // fully qualified skin directory (e.g. /path/to/skins_directory/<name>/)
    std::string fallback_dir;   // optional fallback skin directory (between primary and default)
    std::string skin_ini_path;  // fully qualified skin.ini path (e.g. /path/to/skins_directory/<name>/skin.ini)

    // ordered list of directories to search for skin elements (first match wins)
    // typically: [user_skin_dir, default_skin_dir] or [user_skin_dir, fallback_skin_dir, default_skin_dir]
    // the default skin itself only searches its own dir
    std::vector<std::string> search_dirs;

    std::vector<Sound *> sounds;
    std::vector<BasicSkinImage *> basic_images;
    std::vector<SkinImage *> skin_images;

    // images
    std::array<BasicSkinImage, 10> i_defaults{};
    std::array<BasicSkinImage, 10> i_scores{};
    std::array<BasicSkinImage, 10> i_combos{};

    BasicSkinImage i_hitcircle{};
    BasicSkinImage i_hitcircleselect{};  // over a selected object
    BasicSkinImage i_approachcircle{};
    BasicSkinImage i_reversearrow{};
    BasicSkinImage i_score_x{};
    BasicSkinImage i_score_percent{};
    BasicSkinImage i_score_dot{};
    BasicSkinImage i_combo_x{};
    BasicSkinImage i_play_warning_arrow{};
    BasicSkinImage i_circular_metre{};
    BasicSkinImage i_particle50{};
    BasicSkinImage i_particle100{};
    BasicSkinImage i_particle300{};
    BasicSkinImage i_slider_gradient{};
    BasicSkinImage i_slider_score_point{};
    BasicSkinImage i_slider_start_circle{};
    BasicSkinImage i_slider_start_circle_overlay{};
    BasicSkinImage i_slider_end_circle{};
    BasicSkinImage i_slider_end_circle_overlay{};
    BasicSkinImage i_slider_true_end{};  // where the tail is judged
    BasicSkinImage i_spinner_approach_circle{};
    BasicSkinImage i_spinner_bg{};
    BasicSkinImage i_spinner_circle{};
    BasicSkinImage i_spinner_clear{};
    BasicSkinImage i_spinner_bottom{};
    BasicSkinImage i_spinner_glow{};
    BasicSkinImage i_spinner_metre{};
    BasicSkinImage i_spinner_middle{};
    BasicSkinImage i_spinner_middle2{};
    BasicSkinImage i_spinner_osu{};
    BasicSkinImage i_spinner_top{};
    BasicSkinImage i_spinner_rpm{};
    BasicSkinImage i_spinner_spin{};
    BasicSkinImage i_cursor{};
    BasicSkinImage i_cursor_default{};
    BasicSkinImage i_cursor_middle{};
    BasicSkinImage i_cursor_trail{};
    BasicSkinImage i_cursor_ripple{};
    BasicSkinImage i_cursor_smoke{};
    BasicSkinImage i_pause_continue{};
    BasicSkinImage i_pause_replay{};
    BasicSkinImage i_pause_retry{};
    BasicSkinImage i_pause_back{};
    BasicSkinImage i_pause_overlay{};
    BasicSkinImage i_fail_bg{};
    BasicSkinImage i_unpause{};
    BasicSkinImage i_button_left{};
    BasicSkinImage i_button_mid{};
    BasicSkinImage i_button_right{};
    BasicSkinImage i_button_left_default{};
    BasicSkinImage i_button_mid_default{};
    BasicSkinImage i_button_right_default{};
    BasicSkinImage i_songselect_top{};
    BasicSkinImage i_songselect_bot{};
    BasicSkinImage i_menu_button_bg{};
    BasicSkinImage i_star{};
    BasicSkinImage i_ranking_panel{};
    BasicSkinImage i_ranking_graph{};
    BasicSkinImage i_ranking_title{};
    BasicSkinImage i_ranking_max_combo{};
    BasicSkinImage i_ranking_accuracy{};
    BasicSkinImage i_ranking_a{};
    BasicSkinImage i_ranking_b{};
    BasicSkinImage i_ranking_c{};
    BasicSkinImage i_ranking_d{};
    BasicSkinImage i_ranking_s{};
    BasicSkinImage i_ranking_sh{};
    BasicSkinImage i_ranking_x{};
    BasicSkinImage i_ranking_xh{};
    BasicSkinImage i_beatmap_import_spinner{};
    BasicSkinImage i_loading_spinner{};
    BasicSkinImage i_circle_empty{};
    BasicSkinImage i_circle_full{};
    BasicSkinImage i_seek_triangle{};
    BasicSkinImage i_user_icon{};
    mutable BasicSkinImage i_background_cube{};  // (on demand)
    BasicSkinImage i_menu_bg{};
    mutable BasicSkinImage i_skybox{};  // (on demand)

    mutable SkinImage i_hitcircleoverlay{};
    mutable SkinImage i_followpoint{};

    mutable SkinImage i_play_skip{};
    mutable SkinImage i_play_warning_arrow2{};
    mutable SkinImage i_scorebar_bg{};
    mutable SkinImage i_scorebar_colour{};
    mutable SkinImage i_scorebar_marker{};
    mutable SkinImage i_scorebar_ki{};
    mutable SkinImage i_scorebad_ki_danger{};
    mutable SkinImage i_scorebar_ki_danger2{};
    mutable SkinImage i_section_pass{};
    mutable SkinImage i_section_fail{};
    mutable SkinImage i_input_overlay_bg{};
    mutable SkinImage i_input_overlay_key{};

    mutable SkinImage i_hit0{};
    mutable SkinImage i_hit50{};
    mutable SkinImage i_hit100{};
    mutable SkinImage i_hit100k{};
    mutable SkinImage i_hit300{};
    mutable SkinImage i_hit300g{};
    mutable SkinImage i_hit300k{};

    mutable SkinImage i_sliderb{};
    mutable SkinImage i_slider_follow_circle{};
    mutable SkinImage i_slider_start_circle2{};
    mutable SkinImage i_slider_start_circle_overlay2{};
    mutable SkinImage i_slider_end_circle2{};
    mutable SkinImage i_slider_end_circle_overlay2{};

    mutable SkinImage i_modselect_ez{};
    mutable SkinImage i_modselect_nf{};
    mutable SkinImage i_modselect_ht{};
    mutable SkinImage i_modselect_dc{};
    mutable SkinImage i_modselect_hr{};
    mutable SkinImage i_modselect_sd{};
    mutable SkinImage i_modselect_pf{};
    mutable SkinImage i_modselect_dt{};
    mutable SkinImage i_modselect_nc{};
    mutable SkinImage i_modselect_hd{};
    mutable SkinImage i_modselect_fl{};
    mutable SkinImage i_modselect_rx{};
    mutable SkinImage i_modselect_ap{};
    mutable SkinImage i_modselect_so{};
    mutable SkinImage i_modselect_auto{};
    mutable SkinImage i_modselect_target{};
    mutable SkinImage i_modselect_sv2{};
    mutable SkinImage i_modselect_td{};
    mutable SkinImage i_modselect_cinema{};

    mutable SkinImage i_mode_osu{};
    mutable SkinImage i_mode_osu_small{};

    mutable SkinImage i_menu_back2_DEFAULTSKIN{};
    mutable SkinImage i_menu_back2{};
    mutable SkinImage i_sel_mode{};
    mutable SkinImage i_sel_mode_over{};
    mutable SkinImage i_sel_mods{};
    mutable SkinImage i_sel_mods_over{};
    mutable SkinImage i_sel_random{};
    mutable SkinImage i_sel_random_over{};
    mutable SkinImage i_sel_options{};
    mutable SkinImage i_sel_options_over{};

    mutable SkinImage i_menu_button_bg2{};
    mutable SkinImage i_ranking_a_small{};
    mutable SkinImage i_ranking_b_small{};
    mutable SkinImage i_ranking_c_small{};
    mutable SkinImage i_ranking_d_small{};
    mutable SkinImage i_ranking_s_small{};
    mutable SkinImage i_ranking_sh_small{};
    mutable SkinImage i_ranking_x_small{};
    mutable SkinImage i_ranking_xh_small{};
    mutable SkinImage i_ranking_perfect{};

    // sounds
    Sound *s_normal_hitnormal{nullptr};
    Sound *s_normal_hitwhistle{nullptr};
    Sound *s_normal_hitfinish{nullptr};
    Sound *s_normal_hitclap{nullptr};

    Sound *s_normal_slidertick{nullptr};
    Sound *s_normal_sliderslide{nullptr};
    Sound *s_normal_sliderwhistle{nullptr};

    Sound *s_soft_hitnormal{nullptr};
    Sound *s_soft_hitwhistle{nullptr};
    Sound *s_soft_hitfinish{nullptr};
    Sound *s_soft_hitclap{nullptr};

    Sound *s_soft_slidertick{nullptr};
    Sound *s_soft_sliderslide{nullptr};
    Sound *s_soft_sliderwhistle{nullptr};

    Sound *s_drum_hitnormal{nullptr};
    Sound *s_drum_hitwhistle{nullptr};
    Sound *s_drum_hitfinish{nullptr};
    Sound *s_drum_hitclap{nullptr};

    Sound *s_drum_slidertick{nullptr};
    Sound *s_drum_sliderslide{nullptr};
    Sound *s_drum_sliderwhistle{nullptr};

    Sound *s_spinner_bonus{nullptr};
    Sound *s_spinner_spin{nullptr};

    // Plays when sending a message in chat
    Sound *s_message_sent{nullptr};

    // Plays when a message arrives while the chat is open
    Sound *s_message_received{nullptr};

    // Plays when deleting text in a message in chat
    Sound *s_deleting_text{nullptr};

    // Plays when changing the text cursor position
    Sound *s_moving_text_cursor{nullptr};

    // Plays when pressing a key for chat, search, edit, etc
    Sound *s_typing1{nullptr};
    Sound *s_typing2{nullptr};
    Sound *s_typing3{nullptr};
    Sound *s_typing4{nullptr};

    // Plays when returning to the previous screen
    Sound *s_menu_back{nullptr};

    // Plays when closing a chat tab
    Sound *s_close_chat_tab{nullptr};

    // Plays when hovering above all selectable boxes except beatmaps or main screen buttons
    Sound *s_hover_button{nullptr};

    // Plays when clicking to confirm a button or dropdown option, opening or
    // closing chat, switching between chat tabs, or switching groups
    Sound *s_click_button{nullptr};

    // Main menu sounds
    Sound *s_click_main_menu_cube{nullptr};
    Sound *s_hover_main_menu_cube{nullptr};
    Sound *s_click_sp{nullptr};
    Sound *s_hover_sp{nullptr};
    Sound *s_click_mp{nullptr};
    Sound *s_hover_mp{nullptr};
    Sound *s_click_edit{nullptr};
    Sound *s_hover_edit{nullptr};
    Sound *s_click_options{nullptr};
    Sound *s_hover_options{nullptr};
    Sound *s_click_exit{nullptr};
    Sound *s_hover_exit{nullptr};

    // Pause menu sounds
    Sound *s_pause_loop{nullptr};
    Sound *s_pause_hover{nullptr};
    Sound *s_click_pause_back{nullptr};
    Sound *s_hover_pause_back{nullptr};
    Sound *s_click_pause_continue{nullptr};
    Sound *s_hover_pause_continue{nullptr};
    Sound *s_click_pause_retry{nullptr};
    Sound *s_hover_pause_retry{nullptr};

    // Back button sounds
    Sound *s_click_back_button{nullptr};
    Sound *s_hover_back_button{nullptr};

    // Plays when switching into song selection, selecting a beatmap, opening dropdown boxes, opening chat tabs
    Sound *s_expand{nullptr};

    // Plays when selecting a difficulty of a beatmap
    Sound *s_select_difficulty{nullptr};

    // Plays when changing the options via a slider
    Sound *s_sliderbar{nullptr};

    // Multiplayer sounds
    Sound *s_match_confirm{nullptr};   // all players are ready
    Sound *s_room_joined{nullptr};     // a player joined
    Sound *s_room_quit{nullptr};       // a player left
    Sound *s_room_not_ready{nullptr};  // a player is no longer ready
    Sound *s_room_ready{nullptr};      // a player is now ready
    Sound *s_match_start{nullptr};     // match started

    Sound *s_combobreak{nullptr};
    Sound *s_fail{nullptr};
    Sound *s_applause{nullptr};
    std::array<Sound *, 8> s_applause_grades{};  // by ScoreGrade (XH to D), null without a sample for the grade
    Sound *s_menu_hit{nullptr};
    Sound *s_menu_hover{nullptr};
    Sound *s_check_on{nullptr};
    Sound *s_check_off{nullptr};
    Sound *s_shutter{nullptr};
    Sound *s_metronome_high{nullptr};
    Sound *s_metronome_low{nullptr};
    Sound *s_section_pass{nullptr};
    Sound *s_section_fail{nullptr};
    Sound *s_nightcore_kick{nullptr};
    Sound *s_nightcore_clap{nullptr};
    Sound *s_nightcore_hat{nullptr};
    Sound *s_nightcore_finish{nullptr};

    // colors
    Color c_spinner_approach_circle;
    Color c_spinner_bg;
    Color c_slider_border;
    Color c_slider_track_override;
    Color c_slider_ball;
    Color c_slider_true_end_tint;

    Color c_song_select_inactive_text;
    Color c_song_select_active_text;

    Color c_input_overlay_text;

    std::vector<Color> c_combo_colors;

    // custom
    std::vector<std::string> filepaths_for_random_skin;
    // the files the elements (and skin.ini) were found in: all variants of an image, from the first search dir that has
    // it. name is what a file is called in a skin that has everything in its own folder
    struct ExportFile {
        std::string dir;  // the search dir it's in
        std::string path;
        std::string name;
    };
    std::vector<ExportFile> files_for_export;

    std::string combo_prefix;
    std::string score_prefix;
    std::string hitcircle_prefix;

    // prefixes from the fallback skin's skin.ini (for per-directory prefix resolution)
    std::string fallback_combo_prefix;
    std::string fallback_score_prefix;
    std::string fallback_hitcircle_prefix;
    f32 anim_speed{1.f};

    // skin.ini
    f32 version{1.f};
    f32 anim_framerate{0.f};
    i32 slider_style{2};
    i32 combo_overlap_amt{0};
    i32 score_overlap_amt{0};
    i32 hitcircle_overlap_amt{0};

    bool o_cursor_centered{true};
    bool o_cursor_rotate{true};
    bool o_cursor_expand{true};
    bool o_layered_hitsounds{
        true};  // when true, hitnormal sounds must always be played regardless of map hitsound flags
    bool o_spinner_fade_playfield{false};     // Should the spinner add black bars during spins
    bool o_spinner_frequency_modulate{true};  // Should the spinnerspin sound pitch up the longer the spinner goes
    bool o_spinner_no_blink{false};           // Should the highest bar of the metre stay visible all the time

    bool o_sliderball_flip{true};
    bool o_allow_sliderball_tint{false};
    bool o_allow_slider_true_end_tint{false};  // with the combo color, instead of c_slider_true_end_tint
    bool o_hitcircle_overlay_above_number{true};
    bool o_slider_track_overridden{false};

    bool o_random;
    bool o_random_elements;

    bool is_ready{false};
    bool is_default{false};
};
