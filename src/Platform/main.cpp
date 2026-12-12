// Copyright (c) 2025, WH, All rights reserved.
#include "BaseEnvironment.h"
#include "Logging.h"
#include "build_timestamp.h"

#if defined(MCENGINE_PLATFORM_WASM) || defined(MCENGINE_FEATURE_MAINCALLBACKS)
#define MAIN_FUNC SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
#define SDL_MAIN_USE_CALLBACKS  // this enables the use of SDL_AppInit/AppEvent/AppIterate instead of a traditional
                                // mainloop, needed for wasm (works on desktop too, but it's not necessary)
#else
#define MAIN_FUNC int main(int argc, char *argv[])
#endif

#include <SDL3/SDL_main.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_process.h>

#include "CrashHandler.h"
#include "Profiler.h"

#include "Thread.h"
#include "Engine.h"
#include "DiffCalcTool.h"
#include "File.h"
#include "LaunchArgs.h"
#include "Paths.h"
#include "SingleInstance.h"
#include "Startup.h"

#include "environment_private.h"
#include "AppDescriptor.h"

#include <locale>
#include <clocale>
#include <cstdlib>
#include <string_view>

#ifndef MCENGINE_PLATFORM_WINDOWS
#include <langinfo.h>
#endif
#ifdef MCENGINE_PLATFORM_MACOS
#include "MacOS.h"
#endif

#ifdef MCENGINE_PLATFORM_WASM
#include <emscripten/emscripten.h>

// Our html shell overrides window.alert to display fatal errors properly.
// (we override window.alert so this code also falls back nicely on the default shell)
EM_JS(void, js_fatal_error, (const char *str), { alert(UTF8ToString(str)); });
#endif

#ifdef WITH_LIVEPP
#include "LPP_API_x64_CPP.h"
#endif

//*********************************//
//	SDL CALLBACKS/MAINLOOP BEGINS  //
//*********************************//

// called when the SDL_APP_SUCCESS (normal exit) or SDL_APP_FAILURE (something bad happened) event is returned from
// Init/Iterate/Event
void SDL_AppQuit(void *appstate, SDL_AppResult result) {
    if(!appstate || result == SDL_APP_FAILURE) {
        // NOTE: SDL error may not be relevant here but display it anyways
        const std::string err_msg = fmt::format("Exiting now, a fatal error occurred. (SDL error: {})", SDL_GetError());
        debugLog(err_msg);

#ifdef MCENGINE_PLATFORM_WASM
        // Display the error to the user (as opposed to a black screen)
        js_fatal_error(err_msg.c_str());
#else
        Environment::showDialog("Fatal Error", err_msg);
#endif

        std::exit(-1);
    }

    Mc::Startup::finished();

    auto *fmain = static_cast<SDLMain *>(appstate);

    fmain->releaseCursor();  // release input devices
    fmain->setWindowsKeyDisabled(false);

    const bool restart = fmain->isRestartScheduled();

    // we might be called directly instead of through events, so check this again
    if(fmain->m_bRunning) {
        fmain->m_bRunning = false;
        if(fmain->m_engine && !fmain->m_engine->isShuttingDown()) {
            fmain->m_engine->shutdown();
        }
    }

    if constexpr(Env::cfg(OS::WASM) || Env::cfg(FEAT::MAINCB)) {
        // we allocated it with new
        delete fmain;
    } else {
        // not heap-allocated
        fmain->~SDLMain();
    }

    // flush IDBFS to IndexedDB after config/scores have been saved (only does anything on WASM)
    File::flushToDisk();

    // launches from now on start a new instance instead of being handed to this one
    Mc::SingleInstance::release();

#ifdef MCENGINE_PLATFORM_WASM
    if(restart) {
        emscripten_run_script("location.reload()");
    } else {
        // NOTE: the current wasm shell doesn't detect shutdown, so it just keeps displaying the last drawn frame
        printf("Shutdown success.\n");
    }
#else
    if(restart) {
        SDLMain::restart();
    }
    if constexpr(!Env::cfg(FEAT::MAINCB)) {
        SDL_Quit();
        printf("Shutdown success.\n");
        std::exit(0);
    }
#endif
}

// we can just call handleEvent and iterate directly if we're not using main callbacks
#if defined(MCENGINE_PLATFORM_WASM) || defined(MCENGINE_FEATURE_MAINCALLBACKS)
// (event queue processing) serialized with SDL_AppIterate
SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event) {
    return static_cast<SDLMain *>(appstate)->handleEvent(event);
}

// (update tick) serialized with SDL_AppEvent
SDL_AppResult SDL_AppIterate(void *appstate) {
    // exit sleep/event scope
    VPROF_EXIT_SCOPE();

    SDL_AppResult ret = static_cast<SDLMain *>(appstate)->iterate();

    // exit previous main scope
    VPROF_EXIT_SCOPE();

    // re-enter main+events scope
    g_profCurrentProfile.mainprof();
    VPROF_ENTER_SCOPE("Main", VPROF_BUDGETGROUP_ROOT);
    VPROF_ENTER_SCOPE("SDL", VPROF_BUDGETGROUP_BETWEENFRAMES);

    return ret;
}
#endif

// actual main/init, called once
MAIN_FUNC /* int argc, char *argv[] */
{
// set locale for e.g. fmt::format("{:L}") to work as expected without explicitly setting it
#if (defined(__MINGW32__) || defined(__MINGW64__)) && defined(__GLIBCXX__)
    // MinGW's libstdc++ locale support is broken (only "C" locale works).
    // just set the C locale for things like strtod(), but don't touch std::locale.
    std::setlocale(LC_ALL, "");
#else
    if(!!std::setlocale(LC_ALL, "")) {
        std::locale::global(std::locale{""});
    }
#endif

#ifndef MCENGINE_PLATFORM_WINDOWS
    // without LANG/LC_* set (e.g. apps launched from Finder) the charset is US-ASCII, which breaks
    // anything converting UTF-8 through the locale (libarchive can't write non-ASCII entry names)
    if(std::string_view codeset{nl_langinfo(CODESET)}; codeset != "UTF-8" && codeset != "utf8") {
        for(const char *name : {"C.UTF-8", "C.utf8", "en_US.UTF-8", "UTF-8"}) {
            if(std::setlocale(LC_CTYPE, name)) break;
        }
    }
#endif

#ifdef WITH_LIVEPP
    debugLog("Starting Live++");
    lpp::LppSynchronizedAgent lppAgent = lpp::LppCreateSynchronizedAgent(nullptr, L"../../../LivePP");
    if(!lpp::LppIsValidSynchronizedAgent(&lppAgent)) {
        return 1;
    }

    lppAgent.EnableModule(lpp::LppGetCurrentModulePath(), lpp::LPP_MODULES_OPTION_NONE, nullptr, nullptr);
#endif

    // parse initial cmdline args
    Mc::LaunchArgs::detail::init(argc, argv);

    using Mc::LaunchArgs::has_arg;
    using enum Mc::LaunchArgs::ArgSwitch;

    if(has_arg(MODE_DIFFCALC)) {
        return (SDL_AppResult)NEOMOD_run_diffcalc(argc, argv);
    }

    // if we have an "existing window handler", let it run very early
    // use the handler for the desired app-to-launch, so we don't collide with a running instance of a different kind of app
    const Mc::AppDescriptor *appDesc{nullptr};
    if constexpr(Env::cfg(FEAT::TESTS)) {
        if(const auto testappName = has_arg(MODE_TESTAPP); testappName && !testappName->empty()) {
            for(const auto &entry : Mc::getAllAppDescriptors()) {
                if(*testappName == entry.name) {
                    appDesc = &entry;
                    break;
                }
            }
        }
    }
    const bool crashReport = has_arg(MODE_CRASHREPORT).has_value();
    if(crashReport) {
        appDesc = &Mc::getCrashReporterAppDescriptor();
    }
    if(!appDesc) {
        appDesc = &Mc::getDefaultAppDescriptor();
    }

    assert(appDesc);

    // explicitly initialize environment block before SDL tries to
    Mc::initEnvBlock();

    // if an instance of this app is already running, hand it our arguments and quit (-multi starts another one)
    if(appDesc->singleInstance &&
       Mc::SingleInstance::claim(appDesc->name, Mc::LaunchArgs::get_operands(), !has_arg(MODE_MULTI)) ==
           Mc::SingleInstance::Claim::FORWARDED) {
        std::exit(0);
    }

    // resolve the path to the executable, switch the working directory to its folder and resolve the asset/data
    // directory layout
    Mc::Paths::detail::init();

    // improve floating point perf in case this isn't already enabled by the compiler
    // -nofpu to disable (debug)
    if(has_arg(MISC_NO_FPU)) {
        McThread::debug_disable_thread_init_changes();
    } else {
        // this is also run at the start of each new thread (since the state is thread-local)
        McThread::on_thread_init();
    }

    const bool headless = has_arg(REND_HEADLESS).has_value();

    // now set up spdlog logging
    const bool keepCrashedGameLog = crashReport;
    Logger::init(headless || has_arg(MODE_CONSOLE), !keepCrashedGameLog);
    atexit(Logger::shutdown);

    if((Env::cfg(OS::WINDOWS) || !Env::cfg(BUILD::DEBUG)) && !crashReport) {
        CrashHandler::init();
    }

#if defined(MCENGINE_PLATFORM_WINDOWS)
    {
        constexpr int CS_BYTEALIGNCLIENT_ = 0x1000;
        constexpr int CS_BYTEALIGNWINDOW_ = 0x2000;

        SDL_RegisterApp(PACKAGE_NAME, CS_BYTEALIGNCLIENT_ | CS_BYTEALIGNWINDOW_, nullptr);
    }
#endif

    // set up some common app metadata (SDL says these should be called as early as possible)
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING, PACKAGE_NAME);
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_VERSION_STRING, PACKAGE_VERSION_UNCACHED);
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING, "net.neomodnet." PACKAGE_NAME);
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_CREATOR_STRING, "kiwec/spectator/McKay");
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_COPYRIGHT_STRING, "MIT/GPL3");  // neomod is gpl3, mcengine is mit
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_URL_STRING, PACKAGE_URL);
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_TYPE_STRING, "game");

    // what the engine reads while it starts (engine.cfg), and what this launch makes of it
    if(!Mc::Startup::detail::init()) {
        // the player quit from the startup settings dialog
        Mc::SingleInstance::release();
        std::exit(0);
    }

    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DOUBLE_BUFFER, "1", SDL_HINT_NORMAL);
    SDL_SetHintWithPriority(SDL_HINT_INVALID_PARAM_CHECKS, Env::cfg(BUILD::DEBUG) ? "2" : "1", SDL_HINT_NORMAL);

#if defined(MCENGINE_PLATFORM_WINDOWS)
    // this hint needs to be set before SDL_Init
    if(!Mc::Startup::get().highDPI) {
        // it's not even defined anywhere...
        SDL_SetHintWithPriority("SDL_WINDOWS_DPI_AWARENESS", "unaware", SDL_HINT_NORMAL);
    }
#endif

    // use IOHID mouse input on macOS (not headless: its input is injected, and opening the HID devices is slow).
    // it needs Input Monitoring (see Environment::requestHIDMouseAccess), GCMouse gives raw motion without it
    if(!headless) {
        SDL_SetHintWithPriority(SDL_HINT_MAC_USE_GCMOUSE, "1", SDL_HINT_NORMAL);
        SDL_SetHintWithPriority("SDL_MAC_MOUSE_RAW_HID", "1", SDL_HINT_NORMAL);
    }

    // text fields draw the IME composition themselves, the os draws the candidate list (read at window creation on x11)
    SDL_SetHintWithPriority(SDL_HINT_IME_IMPLEMENTED_UI, "composition", SDL_HINT_NORMAL);

    if(headless) {
        // use a video driver that doesn't need a real display
        if constexpr(Env::cfg(OS::WASM)) {
            SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
        } else {
            // don't use offscreen for SDL_gpu headless, that would attempt to initialize a bunch of
            // offscreen openGL stuff we don't want
            const auto &startup = Mc::Startup::get();
            const bool using_opengl = (startup.renderers.front() == Mc::Startup::Renderer::GL ||
                                       startup.renderers.front() == Mc::Startup::Renderer::GLES) &&
                                      (startup.rendererSwitched || !Env::cfg(REND::SDLGPU | REND::DX11));
            if(using_opengl) {
                SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "offscreen", SDL_HINT_OVERRIDE);
            }
        }
        // nothing could show a file dialog: one asked for answers at once with nothing chosen (no driver of that name),
        // instead of a panel nobody sees that never answers (macOS)
        SDL_SetHintWithPriority(SDL_HINT_FILE_DIALOG_DRIVER, "none", SDL_HINT_NORMAL);
#ifdef MCENGINE_PLATFORM_MACOS
        // no dock icon (the bundle would make it a regular app), which SDL then leaves as it is
        Mc::MacOS::startAsUIElement();
        SDL_SetHintWithPriority(SDL_HINT_MAC_BACKGROUND_APP, "1", SDL_HINT_NORMAL);
#endif
        if(Env::cfg(OS::WASM) || !has_arg(REND_HEADLESS_AUDIO)) {
            // silence audio output in headless unless -headless-audio is passed
            // (or we are running in headless WASM, since node.js doesn't have audio)
            // TODO: another cleaner solution that works with SoLoud ASIO and BASS
            // (this is just the easiest override for default config headless testing)
            SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_NORMAL);
            Environment::setEnvVariable("SOLOUD_MINIAUDIO_DRIVER", "null", false);
        }
    }

    if(!SDL_Init(SDL_INIT_VIDEO)) {  // other subsystems can be init later
        debugLog("Couldn't SDL_Init(): {}", SDL_GetError());
        return SDL_APP_FAILURE;
    }

#if defined(MCENGINE_PLATFORM_WASM) || defined(MCENGINE_FEATURE_MAINCALLBACKS)
    // need to manually scope profiler nodes in main callbacks,
    // since we are called from SDL externally
    // start it here so we can exit/re-enter in each iterate() call afterwards
    g_profCurrentProfile.mainprof();
    VPROF_ENTER_SCOPE("Main", VPROF_BUDGETGROUP_ROOT);
    VPROF_ENTER_SCOPE("SDL", VPROF_BUDGETGROUP_BETWEENFRAMES);

    auto *fmain = new SDLMain(*appDesc);  // need to allocate dynamically
    *appstate = fmain;
    return !fmain ? SDL_APP_FAILURE : fmain->initialize();
#else

    // otherwise just put it on the stack
    SDLMain fmain{*appDesc};
    if(fmain.initialize() == SDL_APP_FAILURE) {
        SDL_AppQuit(&fmain, SDL_APP_FAILURE);
    }

    constexpr int SIZE_EVENTS = 64;
    std::array<SDL_Event, SIZE_EVENTS> events{};

    int eventCount = 0;

    while(fmain.isRunning()) {
        VPROF_MAIN();
        {
            // event collection
            VPROF_BUDGET("SDL", VPROF_BUDGETGROUP_EVENTS);
            eventCount = 0;

            {
                VPROF_BUDGET("SDL_PumpEvents", VPROF_BUDGETGROUP_EVENTS);
                SDL_PumpEvents();
            }
            do {
                {
                    VPROF_BUDGET("SDL_PeepEvents", VPROF_BUDGETGROUP_EVENTS);
                    eventCount = SDL_PeepEvents(&events[0], SIZE_EVENTS, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST);
                }
                {
                    VPROF_BUDGET("handleEvent", VPROF_BUDGETGROUP_EVENTS);
                    for(int i = 0; i < eventCount; ++i) fmain.handleEvent(&events[i]);
                }
            } while(eventCount == SIZE_EVENTS);
        }
        {
#ifdef WITH_LIVEPP
            if(lppAgent.WantsReload(lpp::LPP_RELOAD_OPTION_SYNCHRONIZE_WITH_RELOAD)) {
                // XXX: Should pause/restart threads here instead of just yoloing
                lppAgent.Reload(lpp::LPP_RELOAD_BEHAVIOUR_WAIT_UNTIL_CHANGES_ARE_APPLIED);
            }

            if(lppAgent.WantsRestart()) {
                // XXX: Not sure if this works, but I don't think I'll be using live++ restart
                SDLMain::restart();
                lppAgent.Restart(lpp::LPP_RESTART_BEHAVIOUR_INSTANT_TERMINATION, 0u, nullptr);
            }
#endif

            // engine update + draw + fps limiter
            fmain.iterate();
        }
    }

    // i don't think this is reachable, but whatever
    // (we should hit SDL_AppQuit before this)
    if(fmain.isRestartScheduled()) {
        SDLMain::restart();
    }

#ifdef WITH_LIVEPP
    lpp::LppDestroySynchronizedAgent(&lppAgent);
#endif

    return 0;
#endif  // SDL_MAIN_USE_CALLBACKS
}
