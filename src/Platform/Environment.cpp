// Copyright (c) 2018, PG & 2025, WH, All rights reserved.

#include "Environment.h"
#include "Paths.h"

#include "AsyncPool.h"
#include "Color.h"
#include "ContainerRanges.h"
#include "Engine.h"
#include "KeyBindings.h"
#include "MakeDelegateWrapper.h"
#include "Mouse.h"
#include "NullImage.h"
#include "File.h"
#include "FsPath.h"
#include "RuntimePlatform.h"
#include "SString.h"
#include "Timing.h"
#include "Logging.h"
#include "ConVar.h"
#include "Thread.h"

#include "UniString.h"
#include "LaunchArgs.h"
#include "SingleInstance.h"
#include "TextInput.h"

#include "AppDescriptor.h"
#include "Algorithms.h"

#if defined(MCENGINE_FEATURE_DIRECTX11)
#include "DirectX11Interface.h"
#endif

#if defined(MCENGINE_FEATURE_SDLGPU)
#include "SDLGPUInterface.h"
#endif

#if defined(MCENGINE_PLATFORM_WASM) || defined(MCENGINE_PLATFORM_MACOS)
#include "NullGraphics.h"
#endif

#ifdef MCENGINE_FEATURE_OPENGL
#include "OpenGLInterface.h"
#endif

#ifdef MCENGINE_FEATURE_GLES32
#include "OpenGLES32Interface.h"
#endif

#include <cmath>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <utility>
#include <string>
#include <filesystem>
#include <optional>
#include <string_view>
#include <system_error>
#include <unordered_map>

#if defined(MCENGINE_PLATFORM_WINDOWS)
#include "WinDebloatDefs.h"
#include <windows.h>
#include <objbase.h>   // CoInitializeEx
#include <shellapi.h>  // ShellExecuteExW
#include <lmcons.h>
#include <winnls.h>  // getDefaultLocale
#include <cstdlib>   // _wgetenv_s, _wputenv_s
#elif defined(__APPLE__) || defined(MCENGINE_PLATFORM_LINUX)
#include <pwd.h>
#include <unistd.h>
#ifdef MCENGINE_PLATFORM_LINUX
#include <X11/Xlib.h>
#endif
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>  // getDefaultLocale
#include <IOKit/hidsystem/IOHIDLib.h>       // Input Monitoring
#endif
#elif defined(__EMSCRIPTEN__)
// TODO (?)
#include <emscripten/em_js.h>
#include <emscripten/html5.h>
#endif

#include <SDL3/SDL.h>

using namespace flags::operators;

// sanity check
#define SDL_WF_EQ(fname__) (WinFlags::F_##fname__ == (WinFlags)SDL_WINDOW_##fname__)
static_assert(SDL_WF_EQ(FULLSCREEN) && SDL_WF_EQ(OPENGL) && SDL_WF_EQ(OCCLUDED) && SDL_WF_EQ(HIDDEN) &&
                  SDL_WF_EQ(BORDERLESS) && SDL_WF_EQ(RESIZABLE) && SDL_WF_EQ(MINIMIZED) && SDL_WF_EQ(MAXIMIZED) &&
                  SDL_WF_EQ(MOUSE_GRABBED) && SDL_WF_EQ(INPUT_FOCUS) && SDL_WF_EQ(MOUSE_FOCUS) && SDL_WF_EQ(EXTERNAL) &&
                  SDL_WF_EQ(MODAL) && SDL_WF_EQ(HIGH_PIXEL_DENSITY) && SDL_WF_EQ(MOUSE_CAPTURE) &&
                  SDL_WF_EQ(MOUSE_RELATIVE_MODE) && SDL_WF_EQ(ALWAYS_ON_TOP) && SDL_WF_EQ(UTILITY) &&
                  SDL_WF_EQ(TOOLTIP) && SDL_WF_EQ(POPUP_MENU) && SDL_WF_EQ(KEYBOARD_GRABBED) && SDL_WF_EQ(VULKAN) &&
                  SDL_WF_EQ(METAL) && SDL_WF_EQ(TRANSPARENT) && SDL_WF_EQ(NOT_FOCUSABLE),
              "outdated WinFlags enum");
#undef SDL_WF_EQ

Environment *env{nullptr};

SDL_Environment *Environment::s_sdlenv{nullptr};

void Mc::initEnvBlock() { Environment::s_sdlenv = SDL_GetEnvironment(); }

// see Environment.h, these are pimpl'd so including TUs don't pay to instantiate the unordered_maps
struct Environment::EnvironmentImpl {
    // mutable due to lazy init (with initMonitors)
    mutable std::unordered_map<unsigned int, McRect> monitors{};
};

Environment::Environment(const Mc::AppDescriptor &appDesc)
    : m_interop(appDesc.createInterop ? static_cast<Interop *>(appDesc.createInterop(this)) : new Interop()),
      m_appDesc(appDesc),
      m_impl(),
      m_cursorIcons(/*lazy init*/) {
    env = this;
    using Mc::LaunchArgs::has_arg;
    using enum Mc::LaunchArgs::ArgSwitch;

    if(!s_sdlenv) {
        s_sdlenv = SDL_GetEnvironment();
    }

    m_engine = nullptr;  // will be initialized by the mainloop once setup is complete
    m_window = nullptr;  // ditto
    m_windowID = 0;      // ditto

    m_bRunning = true;
    m_bIsRestartScheduled = false;
    m_bHeadless = has_arg(REND_HEADLESS).has_value();

    const auto operands = Mc::LaunchArgs::get_operands();
    m_vOpenRequests.assign(operands.begin(), operands.end());

    m_fDisplayHz = 360.0f;
    m_fDisplayHzSecs = 1.0f / m_fDisplayHz;

    // make env->getDPI() always return 96
    // the hint set in main.cpp, before SDL_Init, will do the rest of the dirty work
    m_bDPIOverride = !Mc::Startup::get().highDPI;

    m_bEnvDebug = false;

    m_bRestoreFullscreen = false;  // if minimizing, whether we need to restore fullscreen state on restore
    m_bMinimizeSupported =
        !Env::cfg(OS::WASM);  // will set to false if our minimize request didn't actually result in minimizing

    m_sUsername = {};
    m_sAppDataPath = {};

    m_bIsCursorInsideWindow = true;
    m_bCursorClipped = false;
    m_cursorType = CURSORTYPE::CURSOR_NORMAL;

    m_sCurrClipboardText = {};

    // create cached text input properties
    for(auto type : {TextInputType::TEXT, TextInputType::PASSWORD, TextInputType::NUMBER}) {
        static_assert((int)TextInputType::TEXT == 0 && (int)TextInputType::PASSWORD == 1 &&
                      (int)TextInputType::NUMBER == 2);
        const SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_TYPE_NUMBER,
                              type == TextInputType::PASSWORD ? SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_HIDDEN
                              : type == TextInputType::NUMBER ? SDL_TEXTINPUT_TYPE_NUMBER
                                                              : SDL_TEXTINPUT_TYPE_TEXT);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER, SDL_CAPITALIZE_NONE);
        SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_AUTOCORRECT_BOOLEAN, false);
        SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_MULTILINE_BOOLEAN, false);
        m_textInputProps[(int)type] = props;
    }

    // lazy init (with initMonitors)
    m_fullDesktopBoundingBox = McRect{};

    m_sdldriver = SDL_GetCurrentVideoDriver();
    m_bIsX11 = (m_sdldriver == "x11");
    m_bIsKMSDRM = (m_sdldriver == "kmsdrm");
    m_bIsWayland = (m_sdldriver == "wayland");

    m_bRawKB = SDL_GetHintBoolean(SDL_HINT_WINDOWS_RAW_KEYBOARD, false);
    // the hints might already be set from the startup environment, so respect that here (1)
    m_bWinKeyDisabled = m_bRawKB ? SDL_GetHintBoolean(SDL_HINT_WINDOWS_RAW_KEYBOARD_EXCLUDE_HOTKEYS, false) : false;

    // the first renderer to try (see SDLMain::initialize())
    m_renderer = Mc::Startup::get().renderers.front();

    // setup callbacks
    cv::debug_env.setCallback(SA::MakeDelegate<&Environment::onLogLevelChange>(this));
    cv::monitor.setCallback(SA::MakeDelegate<&Environment::onMonitorChange>(this));
    cv::keyboard_raw_input.setValue(m_bRawKB);  // (2)
    cv::keyboard_raw_input.setCallback(SA::MakeDelegate<&Environment::onRawKeyboardChange>(this));
    cv::debug_draw_hardware_cursor.setCallback(SA::MakeDelegate<&Environment::onDebugDrawHardwareCursorChange>(this));
    cv::setenv.setCallback([](std::string_view args) -> void {
        SString::trim_inplace(args);
        if(args.empty()) return;
        std::string first;
        std::string rest;
        if(auto spacePos = args.find(' '); spacePos != std::string::npos) {
            first = args.substr(0, spacePos);
            rest = args.substr(spacePos + 1);
        } else {
            first = args;
        }
        cv::setenv.setValue("", false);
        Environment::setEnvVariable(first, rest);
    });
    cv::getenv.setCallback([](std::string_view args) -> void {
        SString::trim_inplace(args);
        for(auto var : SString::split(args, ' ')) {
            bool unset = false;
            const std::string value = Environment::getEnvVariable(std::string{var}, &unset);
            if(unset) {
                logRaw("[getenv] {:s} is not set", var);
            } else {
                logRaw("{:s}={:s}", var, value);
            }
        }
        cv::getenv.setValue("", false);
    });

    // set high priority right away
    McThread::set_current_thread_prio(cv::win_processpriority.getVal<McThread::Priority>());
}

Environment::~Environment() {
    cv::debug_env.removeAllCallbacks();
    cv::monitor.removeAllCallbacks();
    cv::keyboard_raw_input.removeAllCallbacks();
    cv::debug_draw_hardware_cursor.removeAllCallbacks();
    cv::setenv.removeAllCallbacks();
    cv::getenv.removeAllCallbacks();

    for(auto &sdl_cur : m_cursorIcons) {
        if(sdl_cur) {
            SDL_DestroyCursor(sdl_cur);
            sdl_cur = nullptr;
        }
    }
    m_cursorIcons = {};
    if(m_normalCursorImage) SDL_DestroyCursor(m_normalCursorImage);

    for(auto &prop : m_textInputProps) {
        if(prop) SDL_DestroyProperties(prop);
        prop = 0;
    }

    env = nullptr;
}

// called at the end of engine->onUpdate
void Environment::update() {
    // should be handled by the event loop
    // m_bIsCursorInsideWindow = winFocused() && m_engine->getScreenRect().contains(getMousePos());

    // another launch of this program wants us instead, maybe just to come to the front
    if(auto forwarded = Mc::SingleInstance::take_forwarded(); !forwarded.empty()) {
        for(auto &launch : forwarded) {
            m_vOpenRequests.insert(m_vOpenRequests.end(), std::make_move_iterator(launch.begin()),
                                   std::make_move_iterator(launch.end()));
        }
        restoreWindow();
    }
}

std::vector<std::string> Environment::takeOpenRequests() { return std::exchange(m_vOpenRequests, {}); }

bool Environment::startRenderer() {
    // started once it is `g`, since starting may already go through it
    g = this->createRenderer();
    if(g->init()) return true;
    SAFE_DELETE(g);
    return false;
}

std::string_view Environment::getGraphicsAPI() const {
#ifdef MCENGINE_FEATURE_SDLGPU
    if(usingSDLGPU()) return static_cast<const SDLGPUInterface *>(g)->getDriver();
#endif
    return Mc::Startup::rendererValue(m_renderer, {});
}

Graphics *Environment::createRenderer() {
#if defined(MCENGINE_PLATFORM_WASM)
    if(m_bHeadless) return new NullGraphics();
#endif
#ifdef MCENGINE_FEATURE_DIRECTX11
    if(usingDX11())
        return new DirectX11Interface(Env::cfg(OS::WINDOWS) ? getHwnd() : reinterpret_cast<HWND>(m_window));
    else {
#endif
#ifdef MCENGINE_FEATURE_SDLGPU
        if(usingSDLGPU())
            return new SDLGPUInterface(m_window);
        else {
#endif
#ifdef MCENGINE_FEATURE_OPENGL
            return new OpenGLInterface(m_window);
#endif
#ifdef MCENGINE_FEATURE_GLES32
            return new OpenGLES32Interface(m_window);
#endif

#ifdef MCENGINE_FEATURE_SDLGPU
            // unreachable, but compiler complains
            return new SDLGPUInterface(m_window);
        }
#endif

#ifdef MCENGINE_FEATURE_DIRECTX11
        // same, but for dx11 only
        return new DirectX11Interface(Env::cfg(OS::WINDOWS) ? getHwnd() : reinterpret_cast<HWND>(m_window));
    }
#endif
}

void Environment::shutdown() {
    if(!isRunning()) return;

    releaseCursor();

    SDL_Event event{};
    event.quit = {.type = SDL_EVENT_QUIT, .reserved = {}, .timestamp = Timing::getTicksNS()};

    SDL_PushEvent(&event);
}

void Environment::restart() {
    m_bIsRestartScheduled = true;
    shutdown();
}

void Environment::openURLInDefaultBrowser(std::string_view url, bool /*preventFocusSteal*/ /*(TODO)*/) noexcept {
    // TODO: focus-stealing prevention
    auto open = [url = std::string{url}]() {
        if(!SDL_OpenURL(url.c_str())) debugLog("Failed to open URL: {:s}", SDL_GetError());
    };
    // wasm workers have no window.open
    if constexpr(Env::cfg(OS::WASM)) {
        open();
    } else {
        Async::dispatch(std::move(open), Lane::Background);
    }
}

#ifdef MCENGINE_PLATFORM_WASM
// the object URL is never revoked, the new tab needs it for saving or reloading and it dies with this page anyways.
// the slice copies out of the wasm heap, since Blob doesn't take views into a SharedArrayBuffer
// clang-format off
EM_JS(int, js_open_data_in_new_tab, (const void *data, size_t size, const char *mime, size_t mimeLen), {
    var url = URL.createObjectURL(new Blob([HEAPU8.slice(data, data + size)], {type: UTF8ToString(mime, mimeLen)}));
    if(window.open(url, "_blank")) return 1;
    URL.revokeObjectURL(url);
    return 0;
});

// FS.readFile copies the file out of the emscripten fs, which only the main thread has.
// the object URL is revoked once the download had a while to read it
EM_JS(int, js_download_file, (const char *path, const char *name), {
    try {
        var url = URL.createObjectURL(new Blob([FS.readFile(UTF8ToString(path))]));
        var link = document.createElement("a");
        link.href = url;
        link.download = UTF8ToString(name);
        link.click();
        setTimeout(function() { URL.revokeObjectURL(url); }, 60000);
        return 1;
    } catch(e) {
        return 0;
    }
});

// EM_JS takes the parameter names from the text, which a function pointer declarator would garble
using PageEndFn = void (*)();

// beforeunload asks first while leave guards count, and the page end shuts the game down (`shutdown`), unless the
// browser keeps the page for coming back to it. an ended guard counts until autoPersist has stored what was written by
// then: the next autoPersist run is due a moment after each write, and ends after any write made during it
EM_JS_DEPS(neomod_page_leave, "$getWasmTableEntry,$IDBFS");
EM_JS(void, js_handle_page_leave, (PageEndFn shutdown), {
    var leave = Module.neomodLeave = {guards: 0, persisting: false, stored: []};
    IDBFS.onAutoPersistStateChanged = function(active) {
        leave.persisting = active;
        if(!active) leave.stored.splice(0).forEach(function(done) { done(); });
    };
    window.addEventListener("beforeunload", function(e) {
        if(leave.guards > 0) {
            e.preventDefault();
            e.returnValue = true;
        }
    });
    window.addEventListener("pagehide", function(e) {
        if(!e.persisted) getWasmTableEntry(shutdown)();
    });
});

// headless runs have no window, so nothing handles the page end and there's nothing to guard
EM_JS(void, js_leave_guard_begin, (), {
    var leave = Module.neomodLeave;
    if(!leave) return;
    leave.guards++;
    Module.neomodKeepStorage();
});

// autoPersist queues its run with a timer of 0 ms when a file is written, which runs before this one
EM_JS(void, js_leave_guard_end, (), {
    var leave = Module.neomodLeave;
    if(!leave) return;
    setTimeout(function() {
        var done = function() { leave.guards--; };
        if(leave.persisting) leave.stored.push(done); else done();
    }, 0);
});
// clang-format on
#endif

Mc::Registration Environment::guardLeave() noexcept {
#ifdef MCENGINE_PLATFORM_WASM
    assert(McThread::is_main_thread());
    js_leave_guard_begin();
    return {[](void *, u64, Mc::Registration::End) { js_leave_guard_end(); }, nullptr, 0};
#else
    return {};
#endif
}

void Environment::handlePageLeave() {
#ifdef MCENGINE_PLATFORM_WASM
    // the beforeunload handler of SDL shuts the game down, which staying on the page couldn't take back
    emscripten_set_beforeunload_callback(nullptr, nullptr);
    js_handle_page_leave([] {
        if(!env) return;
        env->shutdown();
        SDL_OnApplicationWillTerminate();
    });
#endif
}

bool Environment::openDataInDefaultBrowser([[maybe_unused]] std::span<const u8> data,
                                           [[maybe_unused]] std::string_view mimeType) noexcept {
#ifdef MCENGINE_PLATFORM_WASM
    return js_open_data_in_new_tab(data.data(), data.size(), mimeType.data(), mimeType.size());
#else
    return false;
#endif
}

std::string_view Environment::getUsername() const noexcept {
    if(!m_sUsername.empty()) return m_sUsername;
#if defined(MCENGINE_PLATFORM_WINDOWS)
    DWORD username_len = UNLEN + 1;
    std::array<wchar_t, UNLEN + 1> username{};

    if(GetUserNameW(username.data(), &username_len)) {
        m_sUsername = UniString::to_utf8(std::wstring_view{username.data(), (size_t)Mc::max(0, (int)username_len - 1)});
    }
#elif defined(__APPLE__) || defined(MCENGINE_PLATFORM_LINUX) || defined(MCENGINE_PLATFORM_WASM)
    std::string user = getEnvVariable("USER");
    if(!user.empty()) m_sUsername = {user};
#ifndef MCENGINE_PLATFORM_WASM
    else if(struct passwd *pwd = getpwuid(getuid())) {
        m_sUsername = std::string{pwd->pw_name};
    }
#endif
#endif
    // fallback
    if(m_sUsername.empty()) m_sUsername = std::string{PACKAGE_NAME "-user"};
    return m_sUsername;
}

std::string Environment::getDefaultLocale() noexcept {
#if defined(MCENGINE_PLATFORM_WINDOWS)

#if defined(_WIN32_WINNT) && _WIN32_WINNT >= 0x0600
    std::array<wchar_t, LOCALE_NAME_MAX_LENGTH> wlocale{};
    GetUserDefaultLocaleName(wlocale.data(), LOCALE_NAME_MAX_LENGTH);
    return UniString::to_utf8(wlocale.data());
#else
    // GetUserDefaultLocaleName is Windows Vista and later, this is fallback for Windows XP
    // This will give something like "en", not "en-US", but who cares
    // We could concat with LOCALE_SISO639TRYNAME if we ever add Traditional English
    char locale_name[10]{};  // 9 is max according to ms docs
    GetLocaleInfoA(GetUserDefaultLCID(), LOCALE_SISO639LANGNAME, &locale_name[0], 9);
    return &locale_name[0];
#endif

#else  // !MCENGINE_PLATFORM_WINDOWS

#if defined(MCENGINE_PLATFORM_MACOS)
    // CFLocaleGetIdentifier returns identifiers like "ja_JP" or "en_US"; i18n::load()
    // already splits on '_' so we can return it verbatim. macOS doesn't set $LANG by default,
    // so we have to ask Core Foundation directly instead of falling into the POSIX chain below.
    if(CFLocaleRef cflocale = CFLocaleCopyCurrent()) {
        CFStringRef cfid = static_cast<CFStringRef>(CFLocaleGetIdentifier(cflocale));
        char buf[64]{};
        const bool ok = CFStringGetCString(cfid, &buf[0], sizeof(buf), kCFStringEncodingUTF8);
        CFRelease(cflocale);
        if(ok && buf[0] != '\0') return &buf[0];
    }
#endif

    // Linux/POSIX (and macOS fallback if Core Foundation didn't return anything).
    // Order matches the gettext lookup chain: LANGUAGE is the user override, then
    // the standard POSIX locale variables. LANGUAGE may be a colon-separated priority
    // list ("de:en:fr"); we keep the highest-priority entry.
    for(const char *var : {"LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"}) {
        auto locale = getEnvVariable(var);
        if(locale.empty()) continue;
        if(const auto colon = locale.find(':'); colon != std::string::npos) locale.resize(colon);
        return locale;
    }
    return "en";
#endif
}

// i.e. toplevel appdata path (or ~/.local/share/)
const std::string &Environment::getUserDataPath() const noexcept {
    if(!m_sAppDataPath.empty()) return m_sAppDataPath;

    m_sAppDataPath =
        Mc::Paths::data() + "/";  // set it to non-empty to avoid endlessly failing if SDL_GetPrefPath fails once

    if(std::unique_ptr<char[], decltype(&SDL_free)> path{SDL_GetPrefPath("", ""), &SDL_free}) {
        m_sAppDataPath = path.get();

        // since this is kind of an abuse of SDL_GetPrefPath, we remove the extra slashes at the end
        File::normalizeSlashes(m_sAppDataPath, '\\', '/');
    }

    return m_sAppDataPath;
}

// TODO: clean up redundant passthroughs between here and File

// modifies the input filename! (checks case insensitively past the last slash)
bool Environment::fileExists(std::string &filename) noexcept {
    return File::existsCaseInsensitive(filename) == File::FILETYPE::FILE;
}

// modifies the input directoryName! (checks case insensitively past the last slash)
bool Environment::directoryExists(std::string &directoryName) noexcept {
    return File::existsCaseInsensitive(directoryName) == File::FILETYPE::FOLDER;
}

// same as the above, but for string literals (so we can't check insensitively and modify the input)
bool Environment::fileExists(std::string_view filename) noexcept {
    return File::exists(filename) == File::FILETYPE::FILE;
}

bool Environment::directoryExists(std::string_view directoryName) noexcept {
    return File::exists(directoryName) == File::FILETYPE::FOLDER;
}

bool Environment::createDirectory(std::string_view directoryName) noexcept {
    return File::createDirectoryRecursive(directoryName);
}

bool Environment::deletePathsRecursive(const std::string &path, int maxRecursionLevels) noexcept {
    // pointless
    if(!directoryExists(path)) {
        return false;
    }

    // canonical absolute form with a trailing slash (safe now that we know the directory exists)
    const std::string curFolder = getFolderFromFilePath(path);

    // never allow deleting the folder the executable or the bundled assets live in, or any ancestor of either
    for(const auto &protectedFolder :
        {getFolderFromFilePath(Mc::Paths::exe_dir()), getFolderFromFilePath(Mc::Paths::assets())}) {
        if(!protectedFolder.empty() && protectedFolder.starts_with(curFolder)) {
            fubar_abort();
        }
    }

    for(const auto &file : getFilesInFolder(curFolder)) {
        deleteFile(curFolder + file);
    }

    if(--maxRecursionLevels > 0) {
        for(const auto &folder : getFoldersInFolder(curFolder)) {
            deletePathsRecursive(curFolder + folder, maxRecursionLevels);
        }
    }

    // remove the (now hopefully empty) directory itself, fails if anything survived above,
    // e.g. a subdirectory tree deeper than maxRecursionLevels
    return SDL_RemovePath(curFolder.c_str());
}

bool Environment::renameFile(Mc::cstr_view oldFileName, Mc::cstr_view newFileName) noexcept {
    if(oldFileName == newFileName) {
        return true;
    }
    if(!SDL_RenamePath(oldFileName.c_str(), newFileName.c_str())) {
        // a move between filesystems, copied and removed; never one file under two names (a name in other case where
        // case doesn't count), whose removal would take the copy with it
        if(std::error_code ec;
           std::filesystem::equivalent(Mc::getFsPath(oldFileName), Mc::getFsPath(newFileName), ec)) {
            return false;
        }
        const std::string tempFile = std::string{newFileName}.append(".tmp");
        if(!SDL_CopyFile(oldFileName.c_str(), tempFile.c_str())) {
            return false;
        }
        if(!SDL_RenamePath(tempFile.c_str(), newFileName.c_str())) {
            return false;
        }
        // return true if we were able to copy the path (and the file exists in the end), even if removing the old file
        // didn't work
        SDL_RemovePath(oldFileName.c_str());
    }
    return Environment::fileExists(newFileName);
}

bool Environment::deleteFile(Mc::cstr_view filePath) noexcept { return SDL_RemovePath(filePath.c_str()); }

namespace {
// make sure we have a valid path for enumeration (ends with the right separator, and handles long paths on windows)
std::string manualDirectoryFixup(std::string_view input) {
    assert(!input.empty());

    auto fsPath = Mc::getFsPath(input);
    // std::filesystem bogus (will crash if you try to get the wrong type of string from what you constructed it with)
    std::string ret;
    if constexpr(Env::cfg(OS::WINDOWS)) {
        ret = UniString::to_utf8(fsPath.wstring());
    } else {
        ret = fsPath.string();
    }
    std::string endSep{"/"};

    if constexpr(Env::cfg(OS::WINDOWS)) {
        // for UNC/long paths, make sure we use a backslash as the last separator
        if(ret.starts_with(R"(\\?\)") || ret.starts_with(R"(\\.\)")) {
            endSep = "\\";
        }
    }

    if(!ret.ends_with(endSep)) {
        ret.append(endSep);
    }

    return ret;
}

}  // namespace

// passthroughs, with some extra validation
std::vector<std::string> Environment::getFilesInFolder(std::string_view folder) noexcept {
    std::vector<std::string> out;
    File::getDirectoryEntries(manualDirectoryFixup(folder), File::DirContents::FILES, out);
    return out;
}

std::vector<std::string> Environment::getFoldersInFolder(std::string_view folder) noexcept {
    std::vector<std::string> out;
    File::getDirectoryEntries(manualDirectoryFixup(folder), File::DirContents::DIRECTORIES, out);
    return out;
}

std::vector<std::string> Environment::getEntriesInFolder(std::string_view folder) noexcept {
    std::vector<std::string> out;
    File::getDirectoryEntries(manualDirectoryFixup(folder), File::DirContents::ALL, out);
    return out;
}

std::string Environment::normalizeDirectory(std::string dirPath) noexcept {
    SString::trim_inplace(dirPath);
    if(dirPath.empty()) return dirPath;

    // remove drive letter prefix if switching to linux
    if constexpr(!Env::cfg(OS::WINDOWS)) {
        if(dirPath.find(':') == 1) {
            dirPath.erase(0, 2);
        }
    }

    while(dirPath.ends_with('\\') || dirPath.ends_with('/')) {
        dirPath.pop_back();
    }
    dirPath.push_back('/');

    // use std::filesystem lexically_normal to clean up the path (it doesn't make sure it exists, purely transforms it)
    std::filesystem::path fspath{dirPath};
    dirPath = fspath.lexically_normal().generic_string();

    if(dirPath == "./") {
        return "";
    } else {
        return dirPath;
    }
}

bool Environment::isAbsolutePath(std::string_view filePath) noexcept {
    bool is_absolute_path = filePath.starts_with('/');

    if constexpr(Env::cfg(OS::WINDOWS)) {
        // On Wine, linux paths are also valid, hence the OR
        is_absolute_path |=
            ((filePath.find(':') == 1) || (filePath.starts_with(R"(\\?\)") || filePath.starts_with(R"(\\.\)")));
    }

    return is_absolute_path;
}

std::string Environment::getFileNameFromFilePath(std::string_view filepath) noexcept {
    return getThingFromPathHelper(filepath, false);
}

std::string Environment::getFolderFromFilePath(std::string_view filepath) noexcept {
    return getThingFromPathHelper(filepath, true);
}

std::string Environment::getFileExtensionFromFilePath(std::string_view filepath) noexcept {
    const auto extIdx = filepath.find_last_of('.');
    if(extIdx != std::string::npos) {
        return std::string{filepath.substr(extIdx + 1)};
    } else {
        return "";
    }
}

// sadly, sdl doesn't give a way to do this
std::vector<std::string> Environment::getLogicalDrives() noexcept {
    std::vector<std::string> drives{};

    if constexpr(!Env::cfg(OS::WINDOWS)) {
        drives.emplace_back("/");
    } else {
#if defined(MCENGINE_PLATFORM_WINDOWS)
        DWORD dwDrives = GetLogicalDrives();
        for(int i = 0; i < 26; i++)  // A-Z
        {
            if(dwDrives & (1 << i)) {
                char driveLetter = 'A' + i;
                std::string drivePath = fmt::format("{:c}:/", driveLetter);

                SDL_PathInfo info;
                std::string testPath = fmt::format("{:c}:\\", driveLetter);

                if(SDL_GetPathInfo(testPath.c_str(), &info)) {
                    drives.emplace_back(drivePath);
                }
            }
        }
#endif
    }

    return drives;
}

std::string Environment::getEnvVariable(Mc::cstr_view varToQuery, bool *isUnset) noexcept {
    bool wasUnset = false;
    std::string ret;
    if(s_sdlenv && !varToQuery.empty()) {
        if(const char *varVal = SDL_GetEnvironmentVariable(s_sdlenv, varToQuery.c_str())) {
            ret = varVal;
        } else {
            wasUnset = true;
        }
    }
    if(!!isUnset) {
        *isUnset = wasUnset;
    }
    return ret;
}

bool Environment::setEnvVariable(Mc::cstr_view varToSet, Mc::cstr_view varValue, bool overwrite) noexcept {
    if(varToSet.empty()) return false;
    assert(McThread::is_main_thread());
    bool ret = SDL_setenv_unsafe(varToSet.c_str(), varValue.c_str(), overwrite) == 0;
#ifdef MCENGINE_PLATFORM_WINDOWS
    // SDL only sets the win32 environment here, the C runtime keeps its own copy (what getenv() reads)
    const std::wstring wideVar = UniString::to_wide(varToSet);
    size_t existing = 0;
    if(overwrite || (_wgetenv_s(&existing, nullptr, 0, wideVar.c_str()) == 0 && existing == 0)) {
        ret = _wputenv_s(wideVar.c_str(), UniString::to_wide(varValue).c_str()) == 0 && ret;
    }
#endif
    if(s_sdlenv) {
        // also set SDL environment (which is decoupled from C runtime environment)
        ret = SDL_SetEnvironmentVariable(s_sdlenv, varToSet.c_str(), varValue.c_str(), overwrite) && ret;
    }
    return ret;
}

bool Environment::unsetEnvVariable(Mc::cstr_view varToUnset) noexcept {
    if(varToUnset.empty()) return false;
    assert(McThread::is_main_thread());
    bool ret = SDL_unsetenv_unsafe(varToUnset.c_str()) == 0;
#ifdef MCENGINE_PLATFORM_WINDOWS
    // an empty value removes it from the C runtime copy (see setEnvVariable)
    ret = _wputenv_s(UniString::to_wide(varToUnset).c_str(), L"") == 0 && ret;
#endif
    if(s_sdlenv) {
        // also unset SDL environment (which is decoupled from C runtime environment)
        ret = SDL_UnsetEnvironmentVariable(s_sdlenv, varToUnset.c_str()) && ret;
    }
    return ret;
}

std::string Environment::encodeStringToURI(std::string_view unencodedString) noexcept {
    constexpr std::string_view hex = "0123456789ABCDEF";
    std::string escaped;
    escaped.reserve(unencodedString.size());

    for(const char c : unencodedString) {
        const auto uc = static_cast<unsigned char>(c);
        // keep alphanumerics and other accepted characters intact
        if(std::isalnum(uc) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
            escaped += c;
        } else {
            // any other characters are percent-encoded
            escaped += '%';
            escaped += hex[uc >> 4];
            escaped += hex[uc & 0xF];
        }
    }

    return escaped;
}

// internal path conversion helper, SDL_URLOpen needs a URL-encoded URI on Unix (because it goes to xdg-open)
[[maybe_unused]] static std::string filesystemPathToURI(const std::filesystem::path &path) noexcept {
    namespace fs = std::filesystem;
    // convert to absolute path and normalize
    auto abs_path = fs::absolute(path);
    // convert to path with forward slashes
    const std::string path_str =
        Env::cfg(OS::WINDOWS) ? UniString::to_utf8(abs_path.generic_wstring()) : abs_path.generic_string();
    // URI encode the path
    std::string uri = Environment::encodeStringToURI(path_str);

    // prepend with file:///
    if(uri[0] == '/')
        uri = fmt::format("file://{}", uri);
    else
        uri = fmt::format("file:///{}", uri);

    // add trailing slash if it's a directory
    std::error_code ec{};
    if(fs::is_directory(abs_path, ec) && !ec && !uri.ends_with('/')) {
        uri += '/';
    }
    return uri;
}

std::string_view Environment::getClipBoardText() {
    if(m_bHeadless) return m_sCurrClipboardText;
    if(std::unique_ptr<char[], decltype(&SDL_free)> newClip{SDL_GetClipboardText(), &SDL_free};
       newClip && newClip[0] != '\0') {
        m_sCurrClipboardText = newClip.get();
    }
    return m_sCurrClipboardText;
}

void Environment::setClipBoardText(std::string text) {
    m_sCurrClipboardText = std::move(text);
    if(!m_bHeadless) SDL_SetClipboardText(m_sCurrClipboardText.c_str());
}

std::string Environment::getPrimarySelectionText() {
    const std::unique_ptr<char[], decltype(&SDL_free)> text{SDL_GetPrimarySelectionText(), &SDL_free};
    return text ? std::string{text.get()} : std::string{};
}

void Environment::setPrimarySelectionText(Mc::cstr_view text) { SDL_SetPrimarySelectionText(text.c_str()); }

namespace {
struct ClipboardImageState final {
    static constexpr const char *const imageMimeTypes[]{"image/png"};
    static constexpr size_t nbImageMimeTypes = sizeof(imageMimeTypes) / sizeof(imageMimeTypes[0]);
    std::vector<u8> data;

    static void *operator new(size_t sz) noexcept { return SDL_malloc(sz); }
    static void operator delete(void *ptr) noexcept { SDL_free(ptr); }

    static void cleanupData(void *userdata) { delete static_cast<ClipboardImageState *>(userdata); }

    static const void *getData(void *userdata, const char *mime_type, size_t *size) {
        assert(userdata);
        auto *self = static_cast<ClipboardImageState *>(userdata);
        if(mime_type && std::string_view{mime_type} == std::string_view{imageMimeTypes[0]} && !self->data.empty()) {
            *size = self->data.size();
            return self->data.data();
        }
        *size = 0;
        return nullptr;
    }

    static bool setClipboardData(std::vector<u8> pngData) {
        auto *clipState = new ClipboardImageState();
        if(!clipState) return false;
        clipState->data = std::move(pngData);

        const bool success = SDL_SetClipboardData(
            // data callback
            getData,  //
            // cleanup callback
            cleanupData,  //
            clipState, &imageMimeTypes[0], nbImageMimeTypes);
        if(!success) {
            delete clipState;
            debugLog("setting clipboard data failed: {:s}", SDL_GetError());
            return false;
        }
        return true;
    }
};

}  // namespace

bool Environment::setClipBoardImage(std::vector<u8> pngData) {
    if(m_bHeadless) return true;
    // cleanup is handled by SDL internally
    return ClipboardImageState::setClipboardData(std::move(pngData));
}

// static helper for class methods below (defaults to flags = error, modalWindow = null)
void Environment::showDialog(Mc::cstr_view title, Mc::cstr_view message, unsigned int flags, void *modalWindow) {
    // nobody is there to close it in headless mode (the callers log the message)
    if(Mc::LaunchArgs::has_arg(Mc::LaunchArgs::REND_HEADLESS)) return;

    auto *actualWin{static_cast<SDL_Window *>(modalWindow)};

    bool wasFullscreen = false;
    if(actualWin) {
        const SDL_WindowFlags winflags = SDL_GetWindowFlags(actualWin);
        if((winflags & SDL_WINDOW_HIDDEN) == SDL_WINDOW_HIDDEN) {
            // message does not show up for hidden windows
            actualWin = nullptr;
        } else if((winflags & SDL_WINDOW_FULLSCREEN) == SDL_WINDOW_FULLSCREEN) {
            // make sure to exit fullscreen so the dialog box shows up
            SDL_SetWindowFullscreen(actualWin, false);
            // don't allow these synthetic events to reach the event loop
            SDL_PumpEvents();
            SDL_FlushEvents(SDL_EVENT_WINDOW_FIRST, SDL_EVENT_WINDOW_LAST);
            wasFullscreen = true;
        }
    }

    SDL_ShowSimpleMessageBox(flags, title.c_str(), message.c_str(), actualWin);

    // re-enable fullscreen
    if(wasFullscreen) {
        SDL_SetWindowFullscreen(actualWin, true);
        SDL_PumpEvents();
        SDL_FlushEvents(SDL_EVENT_WINDOW_FIRST, SDL_EVENT_WINDOW_LAST);
    }
}

void Environment::showMessageInfo(Mc::cstr_view title, Mc::cstr_view message) const {
    showDialog(title, message, SDL_MESSAGEBOX_INFORMATION, m_window);
}

void Environment::showMessageWarning(Mc::cstr_view title, Mc::cstr_view message) const {
    showDialog(title, message, SDL_MESSAGEBOX_WARNING, m_window);
}

void Environment::showMessageError(Mc::cstr_view title, Mc::cstr_view message) const {
    showDialog(title, message, SDL_MESSAGEBOX_ERROR, m_window);
}

// what is the point of this exactly?
void Environment::showMessageErrorFatal(Mc::cstr_view title, Mc::cstr_view message) const {
    showMessageError(title, message);
}

Mc::Registration Environment::openFileWindow(FileDialogCallback callback, const char *filetypefilters,
                                             std::string_view /*title*/, Mc::cstr_view initialpath) noexcept {
    if(initialpath.length() > 0 && !directoryExists(initialpath)) {
        initialpath = Mc::Paths::data();
    }

    Mc::Registration registration = this->addPendingFileDialog(std::move(callback));
    PendingFileDialog &dialog = this->pendingFileDialogs.back();
    if(filetypefilters) {
        for(const char *name = filetypefilters; *name;) {
            const char *pattern = name + std::strlen(name) + 1;
            if(!*pattern) break;
            const char *next = pattern + std::strlen(pattern) + 1;
            dialog.filterText.insert(dialog.filterText.end(), name, next);
            name = next;
        }
        // (pointed into once it has them all: growing may have moved it)
        for(const char *name = dialog.filterText.data(), *end = name + dialog.filterText.size(); name < end;) {
            const char *pattern = name + std::strlen(name) + 1;
            dialog.filters.push_back({.name = name, .pattern = pattern});
            name = pattern + std::strlen(pattern) + 1;
        }
    }

    // show it
    SDL_ShowOpenFileDialog(sdlFileDialogCallback,
                           reinterpret_cast<void *>(static_cast<uintptr_t>(this->lastFileDialogId)), m_window,
                           dialog.filters.empty() ? nullptr : dialog.filters.data(),
                           static_cast<int>(dialog.filters.size()), initialpath.c_str(), false);
    return registration;
}

Mc::Registration Environment::openFolderWindow(FileDialogCallback callback, Mc::cstr_view initialpath) noexcept {
    if(initialpath.length() > 0 && !directoryExists(initialpath)) {
        initialpath = Mc::Paths::data();
    }

    Mc::Registration registration = this->addPendingFileDialog(std::move(callback));

    SDL_ShowOpenFolderDialog(sdlFileDialogCallback,
                             reinterpret_cast<void *>(static_cast<uintptr_t>(this->lastFileDialogId)), m_window,
                             initialpath.c_str(), false);
    return registration;
}

Mc::Registration Environment::addPendingFileDialog(FileDialogCallback callback) {
    {
        PendingFileDialog dialog;
        dialog.id = ++this->lastFileDialogId;
        dialog.callback = std::move(callback);
        this->pendingFileDialogs.emplace_back(std::move(dialog));
    }
    return {[](void *self, u64 id, Mc::Registration::End how) {
                // a revoked one isn't answered (a detached one is)
                auto &pending = static_cast<Environment *>(self)->pendingFileDialogs;
                if(const auto it = Mc::ranges::find(pending, id, &PendingFileDialog::id);
                   how == Mc::Registration::End::REVOKE && it != pending.end()) {
                    it->callback = nullptr;
                }
            },
            this, this->lastFileDialogId};
}

void Environment::revealFile(std::string_view path) const noexcept {
#ifdef MCENGINE_PLATFORM_WASM
    if(!js_download_file(std::string{path}.c_str(), getFileNameFromFilePath(path).c_str())) {
        debugLog("couldn't download {}", path);
    }
#else
    this->openFileBrowser(path);
#endif
}

// just open the file manager in a certain folder, but not do anything with it
void Environment::openFileBrowser(std::string_view initialpath) const noexcept {
    if constexpr(Env::cfg(OS::WASM)) {  // causes an exception in wasm
        debugLog("TODO: {}", initialpath);
        return;
    }

    // XXX: On windows you can also open a folder while having a file selected
    //      Would be useful for screenshots, for example
    std::string pathToOpen =
        getFolderFromFilePath(initialpath.empty() ? std::string_view{Mc::Paths::data()} : initialpath);

    if(pathToOpen.empty() || pathToOpen == "/") {
        debugLog("Couldn't parse a path to open from {}!", initialpath);
        return;
    }

    std::string encodedPath;
    if constexpr(Env::cfg(OS::WINDOWS)) {
        // Apparently, "file://" URIs don't work with UNC paths on Windows (despite conflicting information from MSDN).
        // getFolderFromFilePath should do whatever cleanup is required anyways. Super deeply nested folders might not work, but that should be rare.
        encodedPath = fmt::format("file://{}", pathToOpen);
        // windows sometimes (?) doesn't like it if it ends with any kind of slash, so strip it
        if(encodedPath.ends_with('/') || encodedPath.ends_with('\\')) encodedPath.pop_back();
    } else {
        // On Linux/Unix, convert to a URI (for xdg-open to work).
        encodedPath = filesystemPathToURI(pathToOpen);
    }

    assert(!encodedPath.empty());
    auto doOpenURL = [initialpath = std::string{initialpath}, encodedPath = std::move(encodedPath)]() mutable {
        bool success = SDL_OpenURL(encodedPath.c_str());
        if(!success && Env::cfg(OS::WINDOWS)) {
            // bullshit
            auto fspath = Mc::getFsPath(initialpath);
            if(!fspath.empty()) {
                namespace fs = std::filesystem;
                std::error_code ec;
                auto status = fs::status(fspath, ec);
                const bool isMaybeAlreadyDir = (ec || initialpath.ends_with('\\') || initialpath.ends_with('/') ||
                                                status.type() == fs::file_type::directory);
                // apparently "replace_filename" can throw, let's hope it doesn't :)
                encodedPath = fmt::format(
                    "file://{}",
                    UniString::to_utf8({isMaybeAlreadyDir ? fspath.wstring() : fspath.replace_filename({}).wstring()}));
                if(encodedPath.ends_with('/') || encodedPath.ends_with('\\')) encodedPath.pop_back();
                success = SDL_OpenURL(encodedPath.c_str());
            }
        }
        if(!success) {
            debugLog("Failed to open file URI {:s}: {:s}", encodedPath, SDL_GetError());
        }
    };

    // wasm workers have no window.open
    if constexpr(Env::cfg(OS::WASM)) {
        doOpenURL();
    } else {
        // this can block for a long time
        Async::dispatch(std::move(doOpenURL), Lane::Background);
    }
}

void Environment::openInTextEditor(std::string_view path) const noexcept {
    std::string file{path};
#if defined(MCENGINE_PLATFORM_WASM)
    std::vector<u8> text;
    File{file}.readToVector(text);
    constexpr std::string_view mime{"text/plain;charset=utf-8"};
    if(text.empty() || !js_open_data_in_new_tab(text.data(), text.size(), mime.data(), mime.size())) {
        debugLog("Failed to show {:s} in a new tab", path);
    }
#elif defined(MCENGINE_PLATFORM_WINDOWS)
    File::normalizeSlashes(file, '/', '\\');
    std::error_code ec;
    std::wstring wide = UniString::to_wide(file);
    std::wstring absolute = std::filesystem::absolute(wide, ec).wstring();
    // as a .txt file, since its own type may open in something other than an editor
    auto doOpen = [file = ec ? std::move(wide) : std::move(absolute)]() {
        // shell extensions may need COM
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        SHELLEXECUTEINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_CLASSNAME | SEE_MASK_NOASYNC;
        info.lpFile = file.c_str();
        info.nShow = SW_SHOWNORMAL;
        info.lpClass = L".txt";
        if(!ShellExecuteExW(&info)) {
            debugLog("Failed to open {:s} in a text editor: error {:d}", UniString::to_utf8(file), GetLastError());
        }
        if(SUCCEEDED(com)) CoUninitialize();
    };
    // this can block for a long time
    Async::dispatch(std::move(doOpen), Lane::Background);
#else
    std::array<const char *, 4> args = Env::cfg(OS::MAC)
                                           ? std::array<const char *, 4>{"open", "-t", file.c_str(), nullptr}
                                           : std::array<const char *, 4>{"xdg-open", file.c_str(), nullptr, nullptr};
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void *>(args.data()));
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
    SDL_Process *process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if(!process) {
        debugLog("Failed to open {:s} in a text editor: {:s}", path, SDL_GetError());
        return;
    }
    // it goes on by itself
    SDL_DestroyProcess(process);
#endif
}

void Environment::restoreWindow() {
    if(!SDL_RestoreWindow(m_window)) {
        debugLog("Failed to restore window: {:s}", SDL_GetError());
    }
    if(!SDL_RaiseWindow(m_window)) {
        debugLog("Failed to focus window: {:s}", SDL_GetError());
    }
    syncWindow();
}

void Environment::centerWindow() {
    syncWindow();
    const SDL_DisplayID di = SDL_GetDisplayForWindow(m_window);
    if(!di) {
        debugLog("Failed to obtain SDL_DisplayID for window: {:s}", SDL_GetError());
        return;
    }
    setWindowPos(SDL_WINDOWPOS_CENTERED_DISPLAY(di), SDL_WINDOWPOS_CENTERED_DISPLAY(di));
}

bool Environment::minimizeWindow() {
    // see SDL3/test/testautomation_video.c
    // if SDL is hardcoding not running tests on certain setups then i give up

    // TODO: use SDL's built-in minimize on fullscreen alt tab behavior instead of this mess

    // also somehow disableFullscreen seems to go into an "infinite loop" on i3wm? so really try to avoid it...
    // on KDE Wayland, calling disableFullscreen() before SDL_MinimizeWindow() makes the window unrestorable
    static bool once{false};
    static bool skipDisableFullscreenOnMinimize{false};
    if(m_bMinimizeSupported &&                                       //
       !once &&                                                      //
       (                                                             //
           (m_bIsWayland || m_bIsX11) ||                             //
           (RuntimePlatform::current() & RuntimePlatform::WIN_WINE)  //
           )                                                         //
    ) {
        once = true;

        auto desktop = getEnvVariable("XDG_CURRENT_DESKTOP");
        if(desktop.empty() && (RuntimePlatform::current() & RuntimePlatform::WIN_WINE)) {
            desktop = getEnvVariable("WINE_HOST_XDG_CURRENT_DESKTOP");
        }
        if(!desktop.empty() && (desktop == "sway" || desktop == "i3" || desktop == "i3wm")) {
            logIf(m_bEnvDebug, "Disabled minimize support due to XDG_CURRENT_DESKTOP: {}", desktop);
            m_bMinimizeSupported = false;
        }
        if(!getEnvVariable("I3SOCK").empty() || !getEnvVariable("SWAYSOCK").empty() ||
           !getEnvVariable("WINE_HOST_I3SOCK").empty() || !getEnvVariable("WINE_HOST_SWAYSOCK").empty()) {
            logIf(m_bEnvDebug, "Disabled minimize support due to being on sway/i3 (desktop: {})", desktop);
            m_bMinimizeSupported = false;
        }
        if(m_bIsWayland && !desktop.empty() && desktop == "KDE") {
            logIf(m_bEnvDebug, "Skipping disableFullscreen before minimize on KDE Wayland: {}", desktop);
            skipDisableFullscreenOnMinimize = true;
        }
    }

    static int brokenMinimizeRepeatedSpamWorkaroundCounter{0};
    // a (harmless but wasteful of CPU) feedback loop can occur when alt tabbing for the first time and
    // calling SDL_SetWindowFullscreen(false)/SDL_SetWindowBordered(false), if they don't do anything
    // catch that here so it doesn't endlessly repeat
    if(brokenMinimizeRepeatedSpamWorkaroundCounter > 100) {
        m_bMinimizeSupported = false;
    }

    if(!m_bMinimizeSupported) {
        logIf(m_bEnvDebug, "Minimizing is unsupported, ignoring request.");
        return false;
    }

    if(winFullscreened()) {
        if(m_bRestoreFullscreen == true) {  // only increment the check if we're being called redundantly
            brokenMinimizeRepeatedSpamWorkaroundCounter++;
        }
        m_bRestoreFullscreen = true;
        if(!skipDisableFullscreenOnMinimize) {
            disableFullscreen();
        }
    } else {
        brokenMinimizeRepeatedSpamWorkaroundCounter = 0;
    }

    if(!SDL_MinimizeWindow(m_window)) {
        debugLog("Failed to minimize window: {:s}", SDL_GetError());
    }
    return true;
}

void Environment::maximizeWindow() {
    if(!SDL_MaximizeWindow(m_window)) {
        debugLog("Failed to maximize window: {:s}", SDL_GetError());
    }
}

void Environment::enableFullscreen() {
    // NOTE: "fake" fullscreen since we don't want a videomode change
    if constexpr(Env::cfg(OS::WASM)) {
        SDL_SetWindowFillDocument(m_window, true);
    }

    // somehow doing this in the "correct" order on windows fails to properly restore fullscreen (?)
    constexpr bool changeBorderlessBeforeFullscreen = !Env::cfg(OS::WINDOWS);
    if(changeBorderlessBeforeFullscreen) {
        SDL_SetWindowBordered(m_window, false);
    }
    // some weird hack that apparently makes this behave better on macos?
    SDL_SetWindowFullscreenMode(m_window, nullptr);

    if(!SDL_SetWindowFullscreen(m_window, true)) {
        debugLog("Failed to enable fullscreen: {:s}", SDL_GetError());
        SDL_SetWindowBordered(m_window, true);
    } else {
        if(!changeBorderlessBeforeFullscreen) {
            SDL_SetWindowBordered(m_window, false);
        }
    }
}

void Environment::disableFullscreen() {
    if(!SDL_SetWindowFullscreen(m_window, false)) {
        debugLog("Failed to disable fullscreen: {:s}", SDL_GetError());
    } else {
        SDL_SetWindowBordered(m_window, true);
    }

    if constexpr(Env::cfg(OS::WASM)) {
        SDL_SetWindowFillDocument(m_window, false);
    }
}

void Environment::setWindowTitle(Mc::cstr_view title) { SDL_SetWindowTitle(m_window, title.c_str()); }

void Environment::syncWindow() { SDL_SyncWindow(m_window); }

bool Environment::setWindowPos(int x, int y) { return SDL_SetWindowPosition(m_window, x, y); }

bool Environment::setWindowSize(int width, int height) {
    int realWidth = width;
    int realHeight = height;
    if(!m_bDPIOverride) {
        realHeight = static_cast<int>(static_cast<float>(realHeight) / m_fPixelDensity);
        realWidth = static_cast<int>(static_cast<float>(realWidth) / m_fPixelDensity);
    }
    return SDL_SetWindowSize(m_window, realWidth, realHeight);
}

// NOTE: the SDL header states:
// "You can't change the resizable state of a fullscreen window."
void Environment::setWindowResizable(bool resizable) {
    if(m_bIsKMSDRM) {
        return;
    }
    if(!SDL_SetWindowResizable(m_window, resizable)) {
        debugLog("Failed to set window {:s} (currently {:s}): {:s}", resizable ? "resizable" : "non-resizable",
                 winResizable() ? "resizable" : "non-resizable", SDL_GetError());
    }
}

void Environment::setMonitor(int monitor) {
    if(monitor == 0 || monitor == getMonitor()) return centerWindow();

    bool success = false;

    if(!m_impl->monitors.contains(monitor))  // try force reinit to check for new monitors
        initMonitors(true);
    if(m_impl->monitors.contains(monitor)) {
        // SDL: "If the window is in an exclusive fullscreen or maximized state, this request has no effect."
        if(winFullscreened()) {
            disableFullscreen();
            syncWindow();
            success = setWindowPos(SDL_WINDOWPOS_CENTERED_DISPLAY(monitor), SDL_WINDOWPOS_CENTERED_DISPLAY(monitor));
            syncWindow();
            enableFullscreen();
        } else
            success = setWindowPos(SDL_WINDOWPOS_CENTERED_DISPLAY(monitor), SDL_WINDOWPOS_CENTERED_DISPLAY(monitor));

        if(!success)
            debugLog("WARNING: failed to setMonitor({:d}), centering instead. SDL error: {:s}", monitor,
                     SDL_GetError());
        else if(!(success = (monitor == getMonitor())))
            debugLog("WARNING: setMonitor({:d}) didn't actually change the monitor, centering instead.", monitor);
    } else
        debugLog("WARNING: tried to setMonitor({:d}) to invalid monitor, centering instead", monitor);

    if(!success) centerWindow();

    cv::monitor.setValue(getMonitor(), false);
}

HWND Environment::getHwnd() const {
    HWND hwnd = nullptr;
#if defined(MCENGINE_PLATFORM_WINDOWS)
    hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(m_window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    if(!hwnd) debugLog("(Windows) hwnd is null! SDL: {:s}", SDL_GetError());
#elif defined(__APPLE__)
    hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(m_window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    if(!hwnd) debugLog("(OSX) hwnd is null! SDL: {:s}", SDL_GetError());
#elif defined(MCENGINE_PLATFORM_LINUX)
    if(SDL_strcmp(SDL_GetCurrentVideoDriver(), "x11") == 0) {
        auto *xdisplay = (Display *)SDL_GetPointerProperty(SDL_GetWindowProperties(m_window),
                                                           SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        auto xwindow =
            (Window)SDL_GetNumberProperty(SDL_GetWindowProperties(m_window), SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
        if(xdisplay && xwindow)
            hwnd = (HWND)xwindow;
        else
            debugLog("(X11) no display/no surface! SDL: {:s}", SDL_GetError());
    } else if(SDL_strcmp(SDL_GetCurrentVideoDriver(), "wayland") == 0) {
        struct wl_display *display = (struct wl_display *)SDL_GetPointerProperty(
            SDL_GetWindowProperties(m_window), SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
        struct wl_surface *surface = (struct wl_surface *)SDL_GetPointerProperty(
            SDL_GetWindowProperties(m_window), SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
        if(display && surface)
            hwnd = (HWND)surface;
        else
            debugLog("(Wayland) no display/no surface! SDL: {:s}", SDL_GetError());
    }
#endif

    return hwnd;
}

void *Environment::getNativeDisplay() const {
#ifdef MCENGINE_PLATFORM_LINUX
    const SDL_PropertiesID props = SDL_GetWindowProperties(m_window);
    if(m_bIsX11) return SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
    if(m_bIsWayland) return SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
#endif
    return nullptr;
}

void *Environment::getSwapChain() const {
#ifdef MCENGINE_FEATURE_DIRECTX11
    if(usingDX11()) return static_cast<DirectX11Interface *>(g)->getSwapChain();
#endif
#ifdef MCENGINE_FEATURE_SDLGPU
    // by name, since only a patched SDL has it (build-aux/misc/SDL3-d3d12-swapchain-property.patch)
    constexpr const char *D3D12_SWAPCHAIN = "SDL.window.d3d12.swap_chain";
    if(usingSDLGPU()) return SDL_GetPointerProperty(SDL_GetWindowProperties(m_window), D3D12_SWAPCHAIN, nullptr);
#endif
    return nullptr;
}

const std::unordered_map<unsigned int, McRect> &Environment::getMonitors() const {
    if(m_impl->monitors.size() < 1)  // lazy init
        initMonitors();
    return m_impl->monitors;
}

int Environment::getMonitor() const {
    const int display = static_cast<int>(SDL_GetDisplayForWindow(m_window));
    return display == 0 ? -1 : display;  // 0 == invalid, according to SDL
}

McRect Environment::getDesktopRect() const { return {{}, getNativeScreenSize()}; }

McRect Environment::getWindowRect() const { return {getWindowPos(), getWindowSize()}; }

bool Environment::isPointValid(vec2 point) const {  // whether an x,y coordinate lands on an actual display
    if(m_impl->monitors.size() < 1) initMonitors();
    // check for the trivial case first
    const bool withinMinMaxBounds = m_fullDesktopBoundingBox.contains(point);
    if(!withinMinMaxBounds) {
        return false;
    }
    // if it's within the full min/max bounds, make sure it actually lands inside of a display rect within the
    // coordinate space (not in some empty space between/around, like with different monitor orientations)
    for(const auto &[_, dp] : m_impl->monitors) {
        if(dp.contains(point)) return true;
    }
    return false;
}

int Environment::getDPI() const {
    if(m_bDPIOverride) {
        return 96;
    }

    float dpi = m_fDisplayScale * 96;

    return Mc::clamp<int>((int)dpi, 96, 96 * 4);  // sanity clamp
}

float Environment::getPixelDensity() const {
    if(m_bDPIOverride) {
        return 1.f;
    }

    return m_fPixelDensity;
}

void Environment::setCursor(CURSORTYPE cur) {
    if(!m_cursorIcons[0]) initCursors();
    if(m_cursorType != cur && cur >= CURSORTYPE::CURSOR_NORMAL && cur < CURSORTYPE::CURSORTYPE_MAX) {
        m_cursorType = cur;
        SDL_Cursor *icon = (cur == CURSORTYPE::CURSOR_NORMAL && m_normalCursorImage) ? m_normalCursorImage
                                                                                     : m_cursorIcons[(size_t)cur];
        SDL_SetCursor(icon);  // does not make visible if the cursor isn't visible
    }
}

bool Environment::setNormalCursorImage(const std::vector<CursorImageLayer> &layers) {
    if(layers == m_normalCursorLayers) return layers.empty() || m_normalCursorImage;
    m_normalCursorLayers = layers;
    if(!m_cursorIcons[0]) initCursors();

    SDL_Cursor *previous = m_normalCursorImage;
    m_normalCursorImage = nullptr;

    // bounding box of all layers in window pixels, the hotspot is the origin
    McRect bounds;
    for(size_t i = 0; i < layers.size(); i++) {
        bounds = i == 0 ? layers[i].rect : bounds.Union(layers[i].rect);
    }
    const ivec2 size{(int)std::ceil(bounds.getWidth()), (int)std::ceil(bounds.getHeight())};

    SDL_Surface *composite = nullptr;
    if(size.x > 0 && size.y > 0) {
        composite = SDL_CreateSurface(size.x, size.y, SDL_PIXELFORMAT_RGBA32);
        if(composite) SDL_FillSurfaceRect(composite, nullptr, 0);
    }

    bool anyLoaded = false;
    for(const auto &layer : layers) {
        if(!composite) break;

        // TODO: ugly API, should be supported through Image directly
        NullImage loaded(layer.path, false, true);
        loaded.loadAsync();
        if(loaded.failedLoad()) continue;

        SDL_Surface *img = SDL_CreateSurface(loaded.getWidth(), loaded.getHeight(), SDL_PIXELFORMAT_RGBA32);
        if(!img) continue;
        for(int y = 0; y < img->h; y++) {
            auto *row = reinterpret_cast<Color *>(static_cast<u8 *>(img->pixels) + (size_t)y * img->pitch);
            for(int x = 0; x < img->w; x++) row[x] = loaded.getPixel(x, y);
        }

        // compositing onto the transparent surface (and linear filtering) is only correct with premultiplied alpha,
        // straight alpha darkens translucent edges towards the cleared black
        SDL_PremultiplySurfaceAlpha(img, false);
        const vec2 dstMin = layer.rect.getMin() - bounds.getMin();
        SDL_Rect dst{(int)std::round(dstMin.x), (int)std::round(dstMin.y), (int)std::round(layer.rect.getWidth()),
                     (int)std::round(layer.rect.getHeight())};
        SDL_SetSurfaceBlendMode(img, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
        // the premultiplied blend doesn't apply the alpha mod to the colors
        const auto alpha = (Uint8)std::round(Mc::clamp(layer.alpha, 0.f, 1.f) * 255.f);
        SDL_SetSurfaceColorMod(img, alpha, alpha, alpha);
        SDL_SetSurfaceAlphaMod(img, alpha);
        anyLoaded |= SDL_BlitSurfaceScaled(img, nullptr, composite, &dst, SDL_SCALEMODE_LINEAR);
        SDL_DestroySurface(img);
    }

    if(anyLoaded) {
        // sdl takes the cursor surface in points, the full resolution version is the high dpi alternate
        f32 pointScale = 1.f / getPixelDensity();
        if constexpr(Env::cfg(OS::WASM)) {
            // browsers ignore css cursors larger than 128x128
            pointScale = Mc::min(pointScale, 128.f / (f32)Mc::max(size.x, size.y));
        }
        const ivec2 pointSize{Mc::max(1, (int)std::round(size.x * pointScale)),
                              Mc::max(1, (int)std::round(size.y * pointScale))};

        SDL_Surface *base = composite;
        if(pointSize != size) {
            base = SDL_ScaleSurface(composite, pointSize.x, pointSize.y, SDL_SCALEMODE_LINEAR);
            if(base) SDL_AddSurfaceAlternateImage(base, composite);
        }

        // sdl cursors take straight alpha
        const auto unpremultiply = [](SDL_Surface *surface) {
            for(int y = 0; y < surface->h; y++) {
                u8 *px = (u8 *)surface->pixels + (size_t)y * surface->pitch;
                for(int x = 0; x < surface->w; x++, px += 4) {
                    const u32 a = px[3];
                    if(a == 0 || a == 255) continue;
                    for(int c = 0; c < 3; c++) px[c] = (u8)Mc::min<u32>(255, (px[c] * 255 + a / 2) / a);
                }
            }
        };
        unpremultiply(composite);
        if(base && base != composite) unpremultiply(base);

        if(base) {
            const vec2 hotspotPos = -bounds.getMin() * pointScale;
            const ivec2 hotspot{Mc::clamp((int)std::round(hotspotPos.x), 0, pointSize.x - 1),
                                Mc::clamp((int)std::round(hotspotPos.y), 0, pointSize.y - 1)};
            m_normalCursorImage = SDL_CreateColorCursor(base, hotspot.x, hotspot.y);
            m_normalCursorRect = McRect{-vec2{hotspot}, vec2{pointSize}};
            if(!m_normalCursorImage) debugLog("couldn't create cursor: {}", SDL_GetError());
            if(base != composite) SDL_DestroySurface(base);
        }
    }
    if(composite) SDL_DestroySurface(composite);

    if(m_cursorType == CURSORTYPE::CURSOR_NORMAL) {
        SDL_SetCursor(m_normalCursorImage ? m_normalCursorImage : m_cursorIcons[0]);
    }
    if(previous) SDL_DestroyCursor(previous);

    return layers.empty() || m_normalCursorImage;
}

void Environment::setRawKeyboardInput(bool raw) {
    if constexpr(!Env::cfg(OS::WINDOWS)) return;  // does not exist

    m_bRawKB = raw;

    SDL_SetHint(SDL_HINT_WINDOWS_RAW_KEYBOARD, raw ? "1" : "0");

    // different code paths for enabled/disabled, so update that here
    setWindowsKeyDisabled(m_bWinKeyDisabled);
}

bool Environment::isCursorVisible() const { return SDL_CursorVisible(); }

bool Environment::isOSMouseInputRaw() const { return m_window && SDL_GetWindowRelativeMouseMode(m_window); }

bool Environment::isMouseInputGrabbed() const { return m_window && SDL_GetWindowMouseGrab(m_window); }

bool Environment::isHIDMouseAccessMissing() const {
#ifdef MCENGINE_PLATFORM_MACOS
    // main() only asks sdl for it outside headless runs
    return SDL_GetHintBoolean("SDL_MAC_MOUSE_RAW_HID", false) &&
           IOHIDCheckAccess(kIOHIDRequestTypeListenEvent) != kIOHIDAccessTypeGranted;
#else
    return false;
#endif
}

void Environment::requestHIDMouseAccess() {
#ifdef MCENGINE_PLATFORM_MACOS
    // the first request adds the app to the list, switched off. the system also puts up an alert for it, but that one
    // opens behind the active window, so open the page ourselves
    IOHIDRequestAccess(kIOHIDRequestTypeListenEvent);
    openURLInDefaultBrowser("x-apple.systempreferences:com.apple.preference.security?Privacy_ListenEvent");
#endif
}

void Environment::applyCursorState(const CursorState &wanted) {
    m_cursorWanted = wanted;

    SDL_Rect sdlClip{};
    if(wanted.confined) {
        // need to account for window pixel density when setting SDL mouse rect
        const float pxd = getPixelDensity();
        sdlClip = McRectToSDLRect(wanted.confineRect);
        sdlClip.x = (int)std::round((float)sdlClip.x / pxd);
        sdlClip.y = (int)std::round((float)sdlClip.y / pxd);
        sdlClip.w = (int)std::round((float)sdlClip.w / pxd);
        sdlClip.h = (int)std::round((float)sdlClip.h / pxd);
    }
    const bool visible = wanted.visible || !m_bIsCursorInsideWindow;
    const AppliedCursorState next{
        .confineRect = SDLRectToMcRect(sdlClip),
        .confined = wanted.confined,
        .visible = visible,
        .shown = visible || cv::debug_draw_hardware_cursor.getBool(),
        .relative = wanted.raw && !visible && (PENS_SURVIVE_RELATIVE_MODE || m_pensInProximity.empty()),
    };
    if(m_cursorApplied == next) return;
    m_cursorApplied = next;

    if(m_bHeadless) {
        // no os cursor to drive, but the state stays observable (SDL_CursorVisible) for scripted tests
        m_bCursorClipped = next.confined;
        if(m_window) {
            if(next.visible)
                SDL_ShowCursor();
            else
                SDL_HideCursor();
        }
        return;
    }

    if(next.relative != SDL_GetWindowRelativeMouseMode(m_window)) {
        // leaving relative mode: put the os cursor where the virtual one is first (in relative mode the warp only
        // updates sdl's idea of the position, which is where sdl moves the cursor once relative mode ends)
        // NOTE (TODO?): un-applying pixel density scale here to re-convert to desktop coords, see Mouse::update
        if(!next.relative && m_bIsCursorInsideWindow) {
            const vec2 desktopPos = wanted.pos / getPixelDensity();
            SDL_WarpMouseInWindow(m_window, desktopPos.x, desktopPos.y);
        }
        if(!SDL_SetWindowRelativeMouseMode(m_window, next.relative)) {
            debugLog("FIXME (handle error): SDL_SetWindowRelativeMouseMode failed: {:s}", SDL_GetError());
        }
    }

    if(next.confined) {
        m_bCursorClipped = SDL_SetWindowMouseRect(m_window, &sdlClip);
    } else {
        SDL_SetWindowMouseRect(m_window, nullptr);
        m_bCursorClipped = false;
    }
    // we clip manually in relative mode (Mouse::update), which grabs on its own
    SDL_SetWindowMouseGrab(m_window, m_bCursorClipped && !SDL_GetWindowRelativeMouseMode(m_window));

    if(next.shown) {
        SDL_ShowCursor();
    } else {
        SDL_HideCursor();
    }
    // a widget's cursor shape must not come back with the cursor
    if(!next.visible) setCursor(CURSORTYPE::CURSOR_NORMAL);
}

void Environment::releaseCursor() { applyCursorState({.pos = m_cursorWanted.pos}); }

bool Environment::canShowCursorAt(vec2 pos) const {
    if constexpr(!Env::cfg(OS::WASM)) return true;
    if(!m_normalCursorImage || m_cursorType != CURSORTYPE::CURSOR_NORMAL) return true;

    // where the hotspot can go with the whole image inside the window, less a css pixel for rounding
    const float pxd = getPixelDensity();
    const vec2 margin{1.f};
    const McRect hotspotArea{-m_normalCursorRect.getMin() + margin,
                             getWindowSize() / pxd - m_normalCursorRect.getSize() - margin * 2.f};
    return hotspotArea.contains(pos / pxd);
}

std::string Environment::scanCodeToString(SCANCODE scanCode) const {
    switch(scanCode) {
        case KEY_MOUSE_LEFT:
            return "Mouse Left";
        case KEY_MOUSE_RIGHT:
            return "Mouse Right";
        case KEY_MOUSE_MIDDLE:
            return "Mouse Middle";
        case KEY_MOUSE_X1:
            return "Mouse 4";
        case KEY_MOUSE_X2:
            return "Mouse 5";
        default:
            break;
    }
    const char *name = SDL_GetScancodeName((SDL_Scancode)scanCode);
    if(name == nullptr || name[0] == '\0') {
        return fmt::format("{:d}", scanCode);
    } else {
        return name;
    }
}

std::string Environment::keyCodeToString(KEYCODE keyCode) const {
    const char *name = SDL_GetKeyName(keyCode);
    if(name == nullptr || name[0] == '\0') {
        return fmt::format("{:d}", keyCode);
    } else {
        return name;
    }
}

bool Environment::setWindowsKeyDisabled(bool disable) {
    m_bWinKeyDisabled = disable;
    if constexpr(!Env::cfg(OS::WINDOWS)) {
        // grabbing keyboard is the only way to do this outside of windows
        m_bWinKeyDisabled = SDL_SetWindowKeyboardGrab(m_window, disable) && disable;
    } else {
        SDL_SetHint(SDL_HINT_WINDOWS_RAW_KEYBOARD_EXCLUDE_HOTKEYS, disable ? "1" : "0");
        if(m_bRawKB) {
            // always ungrab keyboard if we're using raw keyboard input (causes strange issues and isn't required)
            SDL_SetWindowKeyboardGrab(m_window, false);
        } else {
            // if we're not using raw input, grab the keyboard to disable windows keys
            m_bWinKeyDisabled = SDL_SetWindowKeyboardGrab(m_window, disable) && disable;
        }
    }

    return m_bWinKeyDisabled;
}

void Environment::startTextInput(TextInputType type, bool screenKeyboard) {
    // read on every start (an environment variable still wins over this)
    // TODO: is this expensive?
    if(screenKeyboard)
        SDL_ResetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD);
    else
        SDL_SetHintWithPriority(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "0", SDL_HINT_NORMAL);

    assert((u8)type < m_textInputProps.size());
    assert(m_textInputProps[(u8)type] != 0);
    SDL_StartTextInputWithProperties(m_window, m_textInputProps[(u8)type]);
}

void Environment::stopTextInput() { SDL_StopTextInput(m_window); }

void Environment::setTextInputArea(const McRect &rect, float caretX) {
    // sdl wants window coordinates (points where they aren't pixels)
    const float density = getPixelDensity();
    const SDL_Rect area{.x = (int)std::floor(rect.getX() / density),
                        .y = (int)std::floor(rect.getY() / density),
                        .w = (int)std::ceil(rect.getWidth() / density),
                        .h = (int)std::ceil(rect.getHeight() / density)};
    SDL_SetTextInputArea(m_window, &area, (int)std::lround((caretX - rect.getX()) / density));
}

//******************************//
//	internal helpers/callbacks  //
//******************************//

void Environment::onDebugDrawHardwareCursorChange(float newValue) {
    const bool enable = !!static_cast<int>(newValue);
    SDL_SetHintWithPriority(SDL_HINT_MOUSE_RELATIVE_CURSOR_VISIBLE, enable ? "1" : "0", SDL_HINT_NORMAL);
}

void Environment::onPenInputChange(float newValue) {
    const bool enable = !!static_cast<int>(newValue);
    for(const auto type : {SDL_EVENT_PEN_MOTION, SDL_EVENT_PEN_DOWN, SDL_EVENT_PEN_UP, SDL_EVENT_PEN_BUTTON_DOWN,
                           SDL_EVENT_PEN_BUTTON_UP}) {
        SDL_SetEventEnabled(type, enable);
    }
    if constexpr(!PENS_SURVIVE_RELATIVE_MODE) {
        SDL_SetEventEnabled(SDL_EVENT_PEN_PROXIMITY_IN, enable);
        SDL_SetEventEnabled(SDL_EVENT_PEN_PROXIMITY_OUT, enable);
        if(!enable) m_pensInProximity.clear();
    }
}

// called by event loop on display or window events
void Environment::updateWindowSizeCache() {
    if(!m_window) return;

    int width{320}, height{240};
    auto func = m_bDPIOverride ? SDL_GetWindowSize : SDL_GetWindowSizeInPixels;
    if(!func(m_window, &width, &height)) {
        debugLog("Failed to get window size (returning cached {},{}): {:s}", m_vLastKnownWindowSize.x,
                 m_vLastKnownWindowSize.y, SDL_GetError());
    } else {
        m_vLastKnownWindowSize = vec2{static_cast<float>(width), static_cast<float>(height)};
    }
}

// called by event loop on display or window events
void Environment::updateWindowStateCache() {
    if(!m_window) return;
    // update window flags
    m_winflags = static_cast<WinFlags>(SDL_GetWindowFlags(m_window));
    // a headless window never gets the focus, it acts as the focused one
    if(m_bHeadless) m_winflags |= (WinFlags::F_MOUSE_FOCUS | WinFlags::F_INPUT_FOCUS);

    // update window pos
    {
        int x{0}, y{0};
        if(!SDL_GetWindowPosition(m_window, &x, &y)) {
            debugLog("Failed to get window position (cached {},{}): {:s}", m_vLastKnownWindowPos.x,
                     m_vLastKnownWindowPos.y, SDL_GetError());
        } else {
            m_vLastKnownWindowPos = vec2{static_cast<float>(x), static_cast<float>(y)};
        }
    }

    // update window size (separated out for live resize callback)
    updateWindowSizeCache();

    // macOS puts a fullscreen window below the notch, one point lower than the safe area says (??? weird)
    if(Env::cfg(OS::MAC) && !!(m_winflags & WinFlags::F_FULLSCREEN)) {
        m_vLastKnownNativeScreenSize = getWindowSize();
        return;
    }

    // update display rect
    bool found = false;
    if(const SDL_DisplayID di = SDL_GetDisplayForWindow(m_window)) {
        const float scale = getPixelDensity();
        // this seems to do more harm than good on some platforms, leave it macos/wasm-only for now
        constexpr bool useUsableBounds = Env::cfg(OS::MAC | OS::WASM);  // || winFullscreened();
        if(useUsableBounds) {
            // GetDisplayUsableBounds in windowed
            SDL_Rect bounds{};
            if(SDL_GetDisplayUsableBounds(di, &bounds)) {
                m_vLastKnownNativeScreenSize = vec2{static_cast<float>(bounds.w), static_cast<float>(bounds.h)} * scale;
                found = true;
            }
        }

        // GetDesktopDisplayMode should return the actual, full resolution
        if(!found) {
            if(const SDL_DisplayMode *dm = SDL_GetDesktopDisplayMode(di)) {
                m_vLastKnownNativeScreenSize = vec2{static_cast<float>(dm->w), static_cast<float>(dm->h)} * scale;
                found = true;
            }
        }
    }

    // fallback
    if(!found) {
        m_vLastKnownNativeScreenSize = getWindowSize();
    }
}

std::string Environment::windowFlagsDbgStr() const {
    std::string ret;
    using enum WinFlags;
    if(!!(m_winflags & F_FULLSCREEN)) ret += "FULLSCREEN;";
    if(!!(m_winflags & F_OPENGL)) ret += "OPENGL;";
    if(!!(m_winflags & F_OCCLUDED)) ret += "OCCLUDED;";
    if(!!(m_winflags & F_HIDDEN)) ret += "HIDDEN;";
    if(!!(m_winflags & F_BORDERLESS)) ret += "BORDERLESS;";
    if(!!(m_winflags & F_RESIZABLE)) ret += "RESIZABLE;";
    if(!!(m_winflags & F_MINIMIZED)) ret += "MINIMIZED;";
    if(!!(m_winflags & F_MAXIMIZED)) ret += "MAXIMIZED;";
    if(!!(m_winflags & F_MOUSE_GRABBED)) ret += "MOUSE_GRABBED;";
    if(!!(m_winflags & F_INPUT_FOCUS)) ret += "INPUT_FOCUS;";
    if(!!(m_winflags & F_MOUSE_FOCUS)) ret += "MOUSE_FOCUS;";
    if(!!(m_winflags & F_EXTERNAL)) ret += "EXTERNAL;";
    if(!!(m_winflags & F_MODAL)) ret += "MODAL;";
    if(!!(m_winflags & F_HIGH_PIXEL_DENSITY)) ret += "HIGH_PIXEL_DENSITY;";
    if(!!(m_winflags & F_MOUSE_CAPTURE)) ret += "MOUSE_CAPTURE;";
    if(!!(m_winflags & F_MOUSE_RELATIVE_MODE)) ret += "MOUSE_RELATIVE_MODE;";
    if(!!(m_winflags & F_ALWAYS_ON_TOP)) ret += "ALWAYS_ON_TOP;";
    if(!!(m_winflags & F_UTILITY)) ret += "UTILITY;";
    if(!!(m_winflags & F_TOOLTIP)) ret += "TOOLTIP;";
    if(!!(m_winflags & F_POPUP_MENU)) ret += "POPUP_MENU;";
    if(!!(m_winflags & F_KEYBOARD_GRABBED)) ret += "KEYBOARD_GRABBED;";
    if(!!(m_winflags & F_VULKAN)) ret += "VULKAN;";
    if(!!(m_winflags & F_METAL)) ret += "METAL;";
    if(!!(m_winflags & F_TRANSPARENT)) ret += "TRANSPARENT;";
    if(!!(m_winflags & F_NOT_FOCUSABLE)) ret += "NOT_FOCUSABLE;";
    if(!ret.empty()) ret.pop_back();
    return ret;
}

// convar callback
void Environment::onLogLevelChange(float newval) {
    const bool enable = !!static_cast<int>(newval);
    if(enable && !m_bEnvDebug) {
        envDebug(true);
        SDL_SetLogPriorities(SDL_LOG_PRIORITY_TRACE);
    } else if(!enable && m_bEnvDebug) {
        envDebug(false);
        SDL_ResetLogPriorities();
    }
}

SDL_Rect Environment::McRectToSDLRect(const McRect &mcrect) noexcept {
    return {.x = static_cast<int>(mcrect.getX()),
            .y = static_cast<int>(mcrect.getY()),
            .w = static_cast<int>(mcrect.getWidth()),
            .h = static_cast<int>(mcrect.getHeight())};
}

McRect Environment::SDLRectToMcRect(const SDL_Rect &sdlrect) noexcept {
    return {static_cast<float>(sdlrect.x), static_cast<float>(sdlrect.y), static_cast<float>(sdlrect.w),
            static_cast<float>(sdlrect.h)};
}

MouseButtonFlags Environment::getCurrentlyHeldMouseButtons() const {
    float dummyX{}, dummyY{};
    SDL_MouseButtonFlags sdlFlags = SDL_GetMouseState(&dummyX, &dummyY);
    if(sdlFlags == 0) {
        // try relative mouse state (sanity 1)
        sdlFlags = SDL_GetRelativeMouseState(&dummyX, &dummyY);
    }
    if(sdlFlags == 0) {
        // try global mouse state (sanity 2) (these are only performed on focus in/out, so it's worth trying to check everything)
        sdlFlags = SDL_GetGlobalMouseState(&dummyX, &dummyY);
    }
    if(sdlFlags > 0) {
        return static_cast<MouseButtonFlags>(SDL_BUTTON_MASK(sdlFlags));
    }
    return {};
}

KEYMOD Environment::getCurrentlyHeldKeyModifiers() const { return SDL_GetModState(); }

vec2 Environment::getAsyncMousePos() const {
    float x{}, y{};
    SDL_GetGlobalMouseState(&x, &y);
    return vec2{x, y} - getWindowPos();
}

Environment::CursorPosition Environment::consumeCursorPositionCache() {
    float xRel{0.f}, yRel{0.f};
    float x{0.f}, y{0.f};

    // this gets zeroed on every call to it, which is why this function "consumes" data
    // both of these calls are only updated with the last SDL_PumpEvents call
    SDL_GetRelativeMouseState(&xRel, &yRel);
    SDL_GetMouseState(&x, &y);

    dvec2 newRel = {xRel, yRel};
    dvec2 newAbs = {x, y};

    const bool isRelative = isOSMouseInputRaw();
    if(!isRelative) {
        const float scaleFactor = getPixelDensity();
        newAbs *= scaleFactor;
        newRel *= scaleFactor;
    }
    return CursorPosition{.rel = newRel, .abs = newAbs, .isRelativeMode = isRelative};
}

void Environment::initCursors() {
    m_cursorIcons = {{
        SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT),     /* CURSOR_NORMAL */
        SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_WAIT),        /* CURSOR_WAIT */
        SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE),   /* CURSOR_SIZE_H */
        SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE),   /* CURSOR_SIZE_V */
        SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NESW_RESIZE), /* CURSOR_SIZE_HV */
        SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NWSE_RESIZE), /* CURSOR_SIZE_VH */
        SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT),        /* CURSOR_TEXT */
    }};
}

void Environment::initMonitors(bool force) const {
    if(!force && !m_impl->monitors.empty())
        return;
    else if(force)  // refresh
        m_impl->monitors.clear();

    m_fullDesktopBoundingBox = {};  // the min/max coordinates, for "valid point" lookups (checked first before
                                    // iterating through actual monitor rects)

    int count = -1;
    std::unique_ptr<SDL_DisplayID[], decltype(&SDL_free)> displays{SDL_GetDisplays(&count), &SDL_free};

    for(int i = 0; i < count; i++) {
        const SDL_DisplayID di = displays[i];

        if(di == 0) {  // should be impossible, but safeguard it anyways
            count--;
            continue;
        }

        McRect displayRect{};
        vec2 size{0.f};
        SDL_Rect sdlDisplayRect{};

        if(!SDL_GetDisplayBounds(di, &sdlDisplayRect)) {
            // fallback
            if(const SDL_DisplayMode *dm = SDL_GetDesktopDisplayMode(di)) {
                size = vec2{static_cast<float>(dm->w), static_cast<float>(dm->h)};
                displayRect = McRect{{}, size};
                // expand the display bounds, we just have to assume that the displays are placed left-to-right, with Y
                // coordinates at 0 (in this fallback path)
                if(size.y > m_fullDesktopBoundingBox.getHeight()) {
                    m_fullDesktopBoundingBox.setHeight(size.y);
                }
                m_fullDesktopBoundingBox.setWidth(m_fullDesktopBoundingBox.getWidth() + size.x);
            } else {
                // couldn't get anything?
                continue;
            }
        } else {
            displayRect = SDLRectToMcRect(sdlDisplayRect);
            size = displayRect.getSize();
            // otherwise we can get the min/max bounding box accurately
            m_fullDesktopBoundingBox = m_fullDesktopBoundingBox.Union(displayRect);
        }
        m_impl->monitors.try_emplace(di, displayRect);
    }

    if(count < 1) {
        debugLog("WARNING: No monitors found! Adding default monitor ...");
        const vec2 windowSize = getWindowSize();
        m_impl->monitors.try_emplace(1, McRect{{}, windowSize});
    }

    // make sure this is also valid
    if(m_fullDesktopBoundingBox.getSize() == vec2{0, 0}) {
        m_fullDesktopBoundingBox = getWindowRect();
    }
}

// TODO: filter?
void Environment::sdlFileDialogCallback(void *userdata, const char *const *filelist, int /*filter*/) noexcept {
    if(!userdata) return;

    std::vector<std::string> results;

    if(filelist) {
        for(const char *const *curr = filelist; *curr; curr++) {
            results.emplace_back(*curr);
        }
    } else if(strncmp(SDL_GetError(), "dialogg", sizeof("dialogg") - 1) == 0) {
        // expect to be called by fallback path next... weird stuff, seems like an SDL bug? (double calling callback)
        return;
    }

    SDL_SetError("cleared error in file dialog callback");

    // unfortunately, SDL says it might call the callback off of the main thread, so defer it to the main thread
    Async::queue_main([results{std::move(results)}, id = reinterpret_cast<uintptr_t>(userdata)]() {
        auto &pending = env->pendingFileDialogs;
        const auto it = Mc::ranges::find(pending, static_cast<u64>(id), &PendingFileDialog::id);
        if(it == pending.end()) return;
        const FileDialogCallback callback = std::move(it->callback);
        pending.erase(it);
        if(callback) callback(results);  // (none: its Registration was reset meanwhile)
    });
}

// folder = true means return the canonical filesystem path to the folder containing the given path
//			if the path is already a folder, just return it directly
// folder = false means to strip away the file path separators from the given path and return just the filename itself
std::string Environment::getThingFromPathHelper(std::string_view path, bool folder) noexcept {
    if(path.empty()) return std::string{path};
    namespace fs = std::filesystem;

    std::string retPath{path};

    const bool longPath = Env::cfg(OS::WINDOWS) && (retPath.starts_with(R"(\\?\)") || retPath.starts_with(R"(\\.\)"));
    const char prefSep = longPath ? '\\' : '/';
    const char otherSep = longPath ? '/' : '\\';

    // find the last path separator (either / or \)
    auto lastSlash = retPath.find_last_of(prefSep);
    if(lastSlash == std::string::npos) lastSlash = retPath.find_last_of(otherSep);

    if(folder) {
        // if path ends with separator, it's already a directory
        const bool endsWithSeparator = retPath.back() == prefSep || retPath.back() == otherSep;

        std::error_code ec;
        // const auto fsPath = Mc::getFsPath(retPath); // mingw-gcc bugs cause fs::canonical to just go crazy
        auto abs_path =
            Env::cfg(OS::WINDOWS) ? fs::canonical(UniString::to_wide(retPath), ec) : fs::canonical(retPath, ec);

        if(!ec)  // canonical path found
        {
            auto status = fs::status(abs_path, ec);
            // if it's already a directory or it doesn't have a parent path then just return it directly
            if(ec || status.type() == fs::file_type::directory || !abs_path.has_parent_path())
                retPath = Env::cfg(OS::WINDOWS) ? UniString::to_utf8(abs_path.wstring()) : abs_path.string();
            // else return the parent directory for the file
            else if(abs_path.has_parent_path() && !abs_path.parent_path().empty())
                retPath = Env::cfg(OS::WINDOWS) ? UniString::to_utf8(abs_path.parent_path().wstring())
                                                : abs_path.parent_path().string();
        } else if(!endsWithSeparator)  // canonical failed, handle manually (if it's not already a directory)
        {
            if(lastSlash != std::string::npos)  // return parent
                retPath = retPath.substr(0, lastSlash);
            else  // no separators found, just use ./
                retPath = fmt::format(".{}{}", prefSep, retPath);
        }

        // make sure whatever we got now ends with a slash
        if(!retPath.empty() && retPath.back() != prefSep && retPath.back() != otherSep) {
            retPath = retPath + prefSep;
        }
    } else if(lastSlash != std::string::npos)  // just return the file
    {
        retPath = retPath.substr(lastSlash + 1);
    }
    // else: no separators found, entire path is the filename

    return retPath;
}
