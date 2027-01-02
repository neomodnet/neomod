#ifndef CONVARDEFS_H
#define CONVARDEFS_H

// DO NOT put osu-related convars in this file (put them in OsuConVarDefs.h)

// ########################################################################################################################
// # this first part is just to allow for proper code completion when editing this file
// ########################################################################################################################

// NOLINTBEGIN(misc-definitions-in-headers)

#if !defined(CONVAR_H) && (defined(_CLANGD) || defined(Q_CREATOR_RUN) || defined(__INTELLISENSE__) || \
                           defined(__CDT_PARSER__) || defined(__clang_analyzer__))
#define DEFINE_CONVARS
#include "ConVar.h"

struct dummyEngine {
    inline void shutdown() { ; }
    inline void toggleFullscreen() { ; }
};
dummyEngine *engine;

struct dummyGraphics {
    inline void takeScreenshot(std::string_view /*args*/) { ; }
};
dummyGraphics *g;

struct dummyResourceManager {
    inline void reloadShaders(std::string_view /*names*/) { ; }
};
dummyResourceManager *resourceManager;

namespace Console {
extern void execConfigFile(std::string_view /*filename*/);
extern void clearLog();
}  // namespace Console

namespace ConVarHandler::ConVarBuiltins {
extern void find(std::string_view args);
extern void help(std::string_view args);
extern void listcommands(void);
extern void dumpcommands(void);
extern void echo(std::string_view args);
}  // namespace ConVarHandler::ConVarBuiltins

extern void _borderless();
extern void _center();
extern void _dpiinfo();
extern void _errortest();
extern void _focus();
extern void _maximize();
extern void _minimize();
extern void _printsize();
extern void _toggleresizable();
extern void _restart();
extern void _update();

#endif

// ########################################################################################################################
// # actual declarations/definitions below
// ########################################################################################################################

#define _CV(name) name
// helper to create an SA delegate from a freestanding/static function
#define CFUNC(func) SA::delegate<decltype(func)>::template create<func>()

// defined and included at the end of ConVar.cpp
#if defined(DEFINE_CONVARS)
#undef CONVAR
#define CONVAR(name, ...) ConVar _CV(name)(#name __VA_OPT__(, ) __VA_ARGS__)

#include "BaseEnvironment.h"
#include "Thread.h"
#include <cstdlib>  // abort()

namespace Profiling {
extern void vprofToggleCB(float, float);
}

namespace CBaseUIDebug {
extern void onTraceChangeCallback(float newvalue);
}  // namespace CBaseUIDebug

namespace AnimationHandler {
extern void onDebugAnimChange(float newVal);
}

namespace Discord {
extern void on_rich_presence_change();
}

// TODO: cmake support
#ifdef MCENGINE_FEATURE_I18N
namespace i18n {
extern void load(std::string_view locale);
}
#define I18N_LOAD_CB , CFUNC(i18n::load)
#else
#define I18N_LOAD_CB
#endif

#else
#define CONVAR(name, ...) extern ConVar _CV(name)
#endif

class ConVar;
namespace cv {
// special cased to improve dependency tracked rebuilds
extern ConVar build_timestamp;
extern ConVar build_commit;
extern ConVar version;
namespace cmd {

// Generic commands
CONVAR(crash, CLIENT | HIDDEN | NOLOAD | NOSAVE, SA::delegate<void()>::template create<fubar_abort_>());  // debug
CONVAR(borderless, CLIENT, CFUNC(_borderless));
CONVAR(center, CLIENT, CFUNC(_center));
CONVAR(clear, CLIENT | NOLOAD, CFUNC(Console::clearLog));
CONVAR(dpiinfo, CLIENT, CFUNC(_dpiinfo));
CONVAR(dumpcommands, CLIENT, CFUNC(ConVarHandler::ConVarBuiltins::dumpcommands));
CONVAR(errortest, CLIENT, CFUNC(_errortest));
CONVAR(exec, CLIENT | NOLOAD, [](std::string_view file) -> void { Console::execConfigFile(file); });
CONVAR(find, CLIENT, CFUNC(ConVarHandler::ConVarBuiltins::find));
CONVAR(focus, CLIENT, CFUNC(_focus));
CONVAR(help, CLIENT, CFUNC(ConVarHandler::ConVarBuiltins::help));
CONVAR(listcommands, CLIENT, CFUNC(ConVarHandler::ConVarBuiltins::listcommands));
CONVAR(maximize, CLIENT, CFUNC(_maximize));
CONVAR(minimize, CLIENT, CFUNC(_minimize));
CONVAR(printsize, CLIENT, CFUNC(_printsize));
CONVAR(resizable_toggle, CLIENT, CFUNC(_toggleresizable));
CONVAR(restart, CLIENT, CFUNC(_restart));
CONVAR(shaders_reload, CLIENT | NOLOAD | NOSAVE,
       "recompile all shaders, or only some: \"shaders_reload text,cursortrail\"",
       [](std::string_view names) -> void { resourceManager ? resourceManager->reloadShaders(names) : (void)0; });
CONVAR(showconsolebox);  // callback set in Engine
CONVAR(snd_restart);
CONVAR(take_screenshot, CLIENT | NOLOAD | NOSAVE,
       [](std::string_view args) -> void { g ? g->takeScreenshot(args) : (void)0; });
CONVAR(update);

// Server-callable commands
CONVAR(exit, CLIENT | SERVER, []() -> void { engine ? engine->shutdown() : (void)0; });
CONVAR(shutdown, CLIENT | SERVER, []() -> void { engine ? engine->shutdown() : (void)0; });

// Server and skin-callable commands
CONVAR(echo, CLIENT | SKINS | SERVER, CFUNC(ConVarHandler::ConVarBuiltins::echo));

}  // namespace cmd

// Audio
CONVAR(asio_buffer_size, -1, CLIENT, "buffer size in samples (usually 44100 samples per second)");
CONVAR(asio_freq, 0, CLIENT, "preferred sample rate (0 means let the device decide)");
CONVAR(snd_async_buffer, 65536, CLIENT, "BASS_CONFIG_ASYNCFILE_BUFFER length in bytes. Set to 0 to disable.");
CONVAR(snd_dev_buffer, 30, CLIENT, "BASS_CONFIG_DEV_BUFFER length in milliseconds");
CONVAR(snd_dev_period, 10, CLIENT, "BASS_CONFIG_DEV_PERIOD length in milliseconds, or if negative then in samples");
CONVAR(snd_output_device, "Default"sv, CLIENT);
CONVAR(snd_ready_delay, 0.f, CLIENT, "after a sound engine restart, wait this many seconds before marking it as ready");
CONVAR(snd_restrict_play_frame, true, CLIENT,
       "only allow one new channel per frame for overlayable sounds (prevents lag and earrape)");
CONVAR(snd_updateperiod, 10, CLIENT, "BASS_CONFIG_UPDATEPERIOD length in milliseconds");
CONVAR(snd_file_min_size, 51, CLIENT,
       "minimum file size in bytes for WAV files to be considered valid (everything below will "
       "fail to load), this is a workaround for BASS crashes");
CONVAR(snd_force_load_unknown, false, CLIENT, "force loading of assumed invalid audio files");
CONVAR(snd_freq, 0, CLIENT | NOSAVE, "output sampling rate in Hz (0: neoloud picks the device's, BASS 44100)");
CONVAR(snd_soloud_buffer, 0, CLIENT | NOSAVE, "SoLoud audio device buffer size (recommended to leave this on 0/auto)");
CONVAR(
    snd_engine, Env::cfg(AUD::SOLOUD) ? "neoloud-miniaudio"sv : "bass"sv, CLIENT | STARTUP,
    R"(audio engine: "neoloud-miniaudio", "neoloud-sdl" or "bass" (switches while the game runs; at the start, the others are tried if it can't))");
CONVAR(snd_sanity_simultaneous_limit, 128, CLIENT | NOSAVE,
       "The maximum number of overlayable sounds that are allowed to be active at once");
CONVAR(
    snd_soloud_resampler, "sinc", CLIENT,
    "resampler to use. \"point\", \"linear\", \"catmull-rom\", or \"sinc\" (in order of increasing quality/cpu usage)");
CONVAR(snd_soloud_prefer_ffmpeg, 0, CLIENT,
       "(0=no, 1=streams, 2=streams+samples) prioritize using ffmpeg as a decoder (if available) over other decoder "
       "backends");
CONVAR(snd_soloud_prefer_exclusive, false, CLIENT, "try initializing in exclusive mode first for MiniAudio on Windows");
CONVAR(snd_soloud_num_periods, 3, CLIENT, "fewer periods = lower end-to-end latency");
CONVAR(snd_rate_transpose_algorithm, "cubic", CLIENT,
       "rate changing algorithm to use (BASS only). \"linear\", \"cubic\", or \"shannon\" (in order of increasing "
       "quality/cpu usage)");
CONVAR(snd_disable_exclusive_unfocused, true, CLIENT,
       "disable WASAPI exclusive mode when losing focus (currently SoLoud+MiniAudio only)");
CONVAR(snd_speed_compensate_pitch, true, CLIENT, "automatically keep pitch constant if speed changes");
CONVAR(volume_change_interval, 0.05f, CLIENT | SKINS | SERVER);
CONVAR(volume_effects, 1.0f, CLIENT | SKINS | SERVER);
CONVAR(volume_master, 0.7f, CLIENT | SKINS | SERVER);
CONVAR(volume_master_inactive, 0.25f, CLIENT | SKINS | SERVER);
CONVAR(volume_music, 0.4f, CLIENT | SKINS | SERVER);
CONVAR(win_snd_wasapi_buffer_size, 0.011f, CLIENT,
       "buffer size/length in seconds (e.g. 0.011 = 11 ms), directly responsible for audio delay and crackling");
CONVAR(win_snd_wasapi_exclusive, true, CLIENT);
CONVAR(win_snd_wasapi_period_size, 0.0f, CLIENT,
       "interval between OutputWasapiProc calls in seconds (e.g. 0.016 = 16 ms) (0 = use default)");
CONVAR(win_snd_wasapi_event_callbacks, false, CLIENT,
       "wait for WASAPI to ask for data instead of filling a buffer, potentially lower latency (ignores period/buffer "
       "size)");  // convar for testing

// Debug
CONVAR(debug_cv, false, CLIENT);
CONVAR(debug_network, false, CLIENT);
CONVAR(debug_anim, false, CLIENT, CFUNC(AnimationHandler::onDebugAnimChange));
CONVAR(debug_box_shadows, false, CLIENT);
CONVAR(debug_discord_rpc, false, CLIENT);
CONVAR(debug_engine, false, CLIENT);
CONVAR(debug_fixed_frametime, 0.0f, CLIENT | NOLOAD | NOSAVE | PROTECTED | GAMEPLAY,
       "advance engine time by a fixed step per frame instead of wall clock (deterministic headless testing), 0 = "
       "disabled, set once at startup");
CONVAR(debug_ui, false, CLIENT | HIDDEN);  // currently not hooked up to anything
CONVAR(ui_trace, 0, CLIENT | NOLOAD | NOSAVE,
       "log synthesized UI events for scripted testing (1 = inside events + hover, 2 = also outside events)",
       CFUNC(CBaseUIDebug::onTraceChangeCallback));
CONVAR(ui_validate_ticks, false, CLIENT | NOLOAD | NOSAVE,
       "log a UITEST FAIL line if a screen was not ticked this frame (debug builds, scripted testing)");
CONVAR(debug_env, false, CLIENT);
CONVAR(debug_font, false, CLIENT);
CONVAR(debug_file, false, CLIENT);
CONVAR(debug_cache, false, CLIENT);
CONVAR(debug_image, false, CLIENT | NOSAVE);
CONVAR(debug_mouse, false, CLIENT | SERVER | PROTECTED | GAMEPLAY);
CONVAR(debug_draw_hardware_cursor, false, CLIENT | NOSAVE);
CONVAR(debug_rm, false, CLIENT);
CONVAR(debug_rt, false, CLIENT | SERVER | PROTECTED | GAMEPLAY,
       "draws all rendertargets with a translucent green background");
CONVAR(debug_shaders, false, CLIENT | PROTECTED | GAMEPLAY);
// not PROTECTED, or the protection lock would hide it (using a convar for this is a bit of a hack but results in the most code reuse)
CONVAR(shaders_custom, 0, CONSTANT, "how many of the loaded shaders differ from the embedded ones");
CONVAR(debug_vprof, false, CLIENT | SERVER);
CONVAR(debug_opengl, false, CLIENT | PROTECTED | GAMEPLAY);
CONVAR(debug_snd, false, CLIENT | NOSAVE);
CONVAR(r_3dscene_zf, 5000.0f, CLIENT | PROTECTED | GAMEPLAY);
CONVAR(r_3dscene_zn, 5.0f, CLIENT | PROTECTED | GAMEPLAY);
CONVAR(r_debug_disable_3dscene, false, CLIENT | PROTECTED | GAMEPLAY);
CONVAR(r_debug_disable_cliprect, false, CLIENT | PROTECTED | GAMEPLAY);
CONVAR(r_debug_drawimage, false, CLIENT | PROTECTED | GAMEPLAY);
CONVAR(r_debug_flush_drawstring, false, CLIENT);
CONVAR(r_debug_drawstring_unbind, false, CLIENT);
CONVAR(r_debug_font_unicode, false, CLIENT, "debug messages for unicode/fallback font related stuff");
CONVAR(r_sync_timeout, 5000000, CLIENT, "timeout in microseconds for GPU synchronization operations");
CONVAR(r_sync_enabled, true, CLIENT, "enable explicit GPU synchronization for OpenGL");
CONVAR(r_disable_driver_threaded_opts, true, CLIENT | STARTUP,
       "force disable driver-enforced threaded optimizations (they increase framerate, but also increase latency)");
CONVAR(
    r_renderer, "auto"sv, CLIENT | STARTUP,
    R"(renderer to start with: "auto", "direct3d12", "vulkan", "metal", "dx11" or "opengl" (the others are tried if it can't start))");
CONVAR(r_dx11_exclusive, false, CLIENT | STARTUP, "exclusive fullscreen instead of flip presentation (DX11)");
CONVAR(font_load_system, true, CLIENT, "try to load a similar system font if a glyph is missing in the bundled fonts");
CONVAR(r_gl_image_unbind, false, CLIENT);
CONVAR(r_globaloffset_x, 0.0f, CLIENT | PROTECTED | GAMEPLAY);
CONVAR(r_globaloffset_y, 0.0f, CLIENT | PROTECTED | GAMEPLAY);
CONVAR(r_sync_debug, false, CLIENT | HIDDEN, "print debug information about sync objects");
CONVAR(vprof, false, CLIENT | SERVER, "enables/disables the visual profiler", CFUNC(Profiling::vprofToggleCB));
CONVAR(vprof_display_mode, 0, CLIENT | SERVER,
       "which info blade to show on the top right (gpu/engine/app/etc. info), use CTRL + TAB to "
       "cycle through, 0 = disabled");
CONVAR(vprof_graph, true, CLIENT | SERVER, "whether to draw the graph when the overlay is enabled");
CONVAR(vprof_graph_alpha, 0.9f, CLIENT | SERVER, "line opacity");
CONVAR(vprof_graph_draw_overhead, false, CLIENT | SERVER,
       "whether to draw the profiling overhead time in white (usually negligible)");
CONVAR(vprof_graph_height, 250.0f, CLIENT | SERVER);
CONVAR(vprof_graph_margin, 40.0f, CLIENT | SERVER);
CONVAR(vprof_graph_range_max, 16.666666f, CLIENT | SERVER, "max value of the y-axis in milliseconds");
CONVAR(vprof_graph_width, 800.0f, CLIENT | SERVER);
CONVAR(vprof_log_slow_frames, 0.0f, CLIENT | SERVER,
       "log the profiler tree of every frame taking longer than this many milliseconds, 0 = disabled",
       CFUNC(Profiling::vprofToggleCB));
CONVAR(vprof_spike, 0, CLIENT | SERVER,
       "measure and display largest spike details (1 = small info, 2 = extended info)");

// Display settings
CONVAR(fps_max, 1000.0f, CLIENT, "framerate limiter, gameplay");
CONVAR(fps_max_menu, 420.f, CLIENT, "framerate limiter, menus");
CONVAR(fps_max_background, 30.0f, CLIENT, "framerate limiter, background");
CONVAR(fps_max_yield, false, CLIENT, "always release rest of timeslice once per frame (call scheduler via sleep(0))");
CONVAR(fps_limiter_nobusywait, false, CLIENT, "only use 1ms sleeps to reach the FPS target, without busywaiting");
// fps_unlimited: Unused since v39.01. Instead we just check if fps_max <= 0 (see MainMenu.cpp for migration)
CONVAR(fps_unlimited, false, CLIENT | HIDDEN | NOSAVE);
CONVAR(
    fps_unlimited_yield, true, CLIENT,
    "always release rest of timeslice once per frame (call scheduler via sleep(0)), even if unlimited fps are enabled");
CONVAR(fullscreen_windowed_borderless, false, CLIENT);
CONVAR(fullscreen, false, CLIENT, [](float /*newValue*/) -> void { engine ? engine->toggleFullscreen() : (void)0; });
CONVAR(monitor, 0, CLIENT, "monitor/display device to switch to, 0 = primary monitor");
CONVAR(win_highdpi, true, CLIENT | STARTUP,
       "use the full resolution of high DPI displays, and DPI awareness on Windows (off is like -nodpi)");
CONVAR(r_sync_max_frames, 1, CLIENT,
       "maximum pre-rendered frames allowed in rendering pipeline");  // (a la "Max Prerendered Frames")
CONVAR(alt_sleep, 0, CLIENT,
       "use an alternative sleep implementation (on Windows) for potentially more accurate frame limiting");

// Sanity checks
CONVAR(r_drawstring_max_string_length, 16384, CLIENT,
       "maximum number of characters per call, sanity/memory buffer limit");

// Not sorted
CONVAR(console_logging, true, CLIENT | SKINS | SERVER);
CONVAR(console_overlay, false, CLIENT | SKINS | SERVER,
       "should the log overlay always be visible (or only if the console is out)");
CONVAR(console_overlay_lines, 12, CLIENT | SKINS | SERVER, "max number of lines of text");
CONVAR(console_overlay_scale, 1.0f, CLIENT | SKINS | SERVER, "log text size multiplier");
CONVAR(console_overlay_timeout, 8.0f, CLIENT | SKINS | SERVER,
       "how long to wait before fading out visible console log lines (0 = never fade out)");
CONVAR(console_scrollback_lines, 2000, CLIENT | SKINS, "max number of log lines kept for the console window");
CONVAR(console_style, 1, CLIENT | SKINS,
       "console display style (0 = quake-style overlay, 1 = source-style window)");  // callback set in Engine
CONVAR(console_window_alpha, 0.8f, CLIENT | SKINS, "opacity of the console window's background (the text stays opaque)",
       Range{0.001, 1.});
CONVAR(consolebox_draw_helptext, true, CLIENT | SKINS | SERVER, "whether convar suggestions also draw their helptext");
CONVAR(consolebox_draw_preview, true, CLIENT | SKINS | SERVER,
       "whether the textbox shows the topmost suggestion while typing");
CONVAR(engine_throttle, true, CLIENT | SKINS | SERVER,
       "limit some engine component updates to improve performance (non-gameplay-related, only turn this off if you "
       "like lower performance for no reason)");
CONVAR(file_size_max, 1024, CLIENT | SKINS | SERVER,
       "maximum filesize sanity limit in MB, all files bigger than this are not allowed to load");
CONVAR(interpolate_music_pos, 3L, CLIENT | SKINS | SERVER,
       "interpolate song position with engine time (0 = none, 2 = McOsu, 3 = \"lazer\")");
CONVAR(language, "en"sv, CLIENT | STARTUP, "display language used by the game" I18N_LOAD_CB);
CONVAR(minimize_on_focus_lost_if_fullscreen, Env::cfg(OS::WINDOWS) ? true : false,
       CLIENT | SKINS | SERVER);  // buggy/unpredictable on other platforms
CONVAR(mouse_raw_input, Env::cfg(OS::MAC) ? true : false,
       CLIENT | SKINS | SERVER);  // non-raw-input behaves horribly on macos
CONVAR(keyboard_raw_input, true, CLIENT | SKINS | SERVER,
       "listen to keyboard input on a separate thread (Windows only)");
CONVAR(mouse_sensitivity, 1.0f, CLIENT | SKINS | SERVER);
CONVAR(pen_input, true, CLIENT | SKINS | SERVER, "support OTD Artist Mode and native tablet drivers' pen events");
CONVAR(rich_presence, true, CLIENT | SKINS | SERVER, CFUNC(Discord::on_rich_presence_change));
CONVAR(ssl_verify, true, CLIENT);
CONVAR(use_https, true, CLIENT);
CONVAR(
    setenv, ""sv, CLIENT | NOSAVE | HIDDEN,
    "for advanced users, this may crash your game if used incorrectly (fmt: <var> <value>)");  // callbacks set in Environment ctor
CONVAR(getenv, ""sv, CLIENT | NOSAVE | HIDDEN, "for advanced users (fmt: <var1> [<var2> <var3>...])");
CONVAR(ui_scrollview_kinetic_approach_time, 0.075f, CLIENT | SKINS | SERVER,
       "approach target afterscroll delta over this duration");
CONVAR(ui_scrollview_kinetic_energy_multiplier, 24.0f, CLIENT, "afterscroll delta multiplier");
CONVAR(ui_scrollview_mousewheel_multiplier, 3.5f, CLIENT | SKINS | SERVER);
CONVAR(ui_scrollview_mousewheel_overscrollbounce, true, CLIENT);
CONVAR(ui_scrollview_resistance, 5.0f, CLIENT | SKINS | SERVER,
       "how many pixels you have to pull before you start scrolling");
CONVAR(ui_scrollview_scrollbarwidth, 15.0f, CLIENT | SKINS | SERVER);
CONVAR(ui_textbox_caret_blink_time, 0.5f, CLIENT | SKINS | SERVER);
CONVAR(ui_textbox_text_offset_x, 3, CLIENT | SKINS | SERVER);
CONVAR(vsync, false, CLIENT);  // callback set in Graphics.cpp
CONVAR(archive_threads, 1, CLIENT, "default number of threads to use for compressing archives");
// this is not windows-only anymore, just keeping it with the "win_" prefix to not break old configs
CONVAR(win_processpriority, (uint8_t)1, CLIENT | STARTUP, "sets the main process priority (0 = normal, 1 = high)",
       [](float newFloat) -> void { McThread::set_current_thread_prio((McThread::Priority)(int)newFloat); });

// NOLINTEND(misc-definitions-in-headers)

}  // namespace cv

#undef DEFINE_CONVARS
#undef _CV
#undef CONVAR
#undef I18N_LOAD_CB

#endif
