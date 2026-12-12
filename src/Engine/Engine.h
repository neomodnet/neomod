#pragma once
// Copyright (c) 2012, PG, All rights reserved.

#include "EngineConfig.h"

#include "noinclude.h"
#include "types.h"

#include "Rect.h"
#include "KeyboardListener.h"
#include "Vectors.h"

#include "CStrView.h"

#include <vector>
#include <memory>
#include <string_view>

#ifndef APP_H
class App;
#endif

class Graphics;
class Mouse;
class ConVar;
class Keyboard;
class McFont;
class InputDevice;
class SoundEngine;
class Touch;

namespace Mc {
class ConsoleReader;
namespace Net {
class NetworkHandler;
}
}  // namespace Mc

using Mc::Net::NetworkHandler;
class ResourceManager;
class AsyncIOHandler;
class DirectoryWatcher;

class CBaseUIContainer;
struct CBaseUIEventCtx;
namespace CBaseUIDispatch {
class MouseSink;
}
class VisualProfiler;
class ConsoleBox;
class ConsoleWindow;
class Image;

class Engine final : public KeyboardListener {
    NOCOPY_NOMOVE(Engine)
   public:
    Engine();
    ~Engine() override;

    // app
    bool loadApp();

    // render/update
    void onPaint();
    void onUpdate();

    // window messages
    void onFocusGained();
    void onFocusLost();
    void onMinimized();
    void onMaximized();
    void onRestored();
    void onDPIChange();
    void onShutdown();

    // primary keyboard messages
    void onKeyDown(KeyboardEvent &e) override;
    void onKeyUp(KeyboardEvent & /**/) override {}

    // convenience functions (passthroughs)
    inline void shutdown() { this->onShutdown(); }
    void restart();
    void focus();
    void center();
    void toggleFullscreen();
    void disableFullscreen();

    void showMessageInfo(Mc::cstr_view title, Mc::cstr_view message);
    void showMessageWarning(Mc::cstr_view title, Mc::cstr_view message);
    void showMessageError(Mc::cstr_view title, Mc::cstr_view message);
    void showMessageErrorFatal(Mc::cstr_view title, Mc::cstr_view message);

    // engine specifics
    [[nodiscard]] inline bool isShuttingDown() const { return this->bShuttingDown; }

    // interfaces
   public:
    [[nodiscard]] inline const std::vector<Mouse *> &getMice() const { return this->mice; }
    [[nodiscard]] inline const std::vector<Keyboard *> &getKeyboards() const { return this->keyboards; }

    // screen
    void requestResolutionChange(vec2 newResolution);
    [[nodiscard]] inline McRect getScreenRect() const { return this->screenRect; }
    [[nodiscard]] inline vec2 getScreenSize() const { return this->screenRect.getSize(); }
    [[nodiscard]] inline int getScreenWidth() const { return (int)this->screenRect.getWidth(); }
    [[nodiscard]] inline int getScreenHeight() const { return (int)this->screenRect.getHeight(); }

    // vars
    [[nodiscard]] constexpr double getTime() const { return this->dTime; }
    [[nodiscard]] constexpr double getFrameTime() const { return this->dFrameTime; }
    [[nodiscard]] constexpr u64 getFrameCount() const { return this->iFrameCount; }
    [[nodiscard]] double getSimulatedVsyncFrameDelta() const;  // 0 on non-vsync frames

    // clang-format off
    // NOTE: if engine_throttle cvar is off, this will always return true
    [[nodiscard]] inline bool throttledShouldRun(unsigned int howManyVsyncFramesToWaitBetweenExecutions) {
        return howManyVsyncFramesToWaitBetweenExecutions == 0 ||
               ((this->fVsyncFrameCounterTime == 0.) && !(this->iVsyncFrameCount % howManyVsyncFramesToWaitBetweenExecutions));
    }
    // clang-format on

    [[nodiscard]] constexpr bool isDrawing() const { return this->bDrawing; }

    // debugging/console
    [[nodiscard]] constexpr CBaseUIContainer *getGUI() const { return this->guiContainer; }
    // the stdin script reader (headless and -console only)
    [[nodiscard]] Mc::ConsoleReader *getConsoleReader() const { return this->consoleReader.get(); }

    [[nodiscard]] constexpr McFont *getDefaultFont() const { return this->defaultFont; }
    [[nodiscard]] constexpr McFont *getConsoleFont() const { return this->consoleFont; }

   private:
    void onResolutionChange(vec2 newResolution);

    void runtime_assert(bool cond, Mc::cstr_view reason);

    // input devices
    std::vector<Mouse *> mice;
    std::vector<Keyboard *> keyboards;
    std::vector<InputDevice *> inputDevices;

    // timing
    f64 dTime;
    u64 iFrameCount;
    double dFrameTime;

    // this will wrap quickly, and that's fine, it should be used as a dividend in a modular expression anyways
    double fVsyncFrameCounterTime;
    uint8_t iVsyncFrameCount;
    bool bEngineThrottle;

    void onEngineThrottleChanged(float newVal);

    // primary screen
    McRect screenRect;
    vec2 vNewScreenSize{0.f};
    bool bResolutionChange;

    // engine gui, mostly for debugging
    CBaseUIContainer *guiContainer;
    std::unique_ptr<CBaseUIEventCtx> guiEventCtx{nullptr};  // kept across frames for its buffers
    VisualProfiler *visualProfiler;

    // both console styles exist side by side, cv::console_style picks the one that opens
    ConsoleBox *consoleBox{nullptr};
    ConsoleWindow *consoleWindow{nullptr};
    [[nodiscard]] bool isConsoleOpen() const;  // either style
    void toggleConsole();
    void showConsole();
    void onConsoleStyleChanged(float newVal);

    // UI mouse routing sink
    std::unique_ptr<CBaseUIDispatch::MouseSink> uiMouseSink{nullptr};

    McFont *consoleFont{nullptr};
    McFont *defaultFont{nullptr};

    // custom
    bool bShuttingDown;
    bool bDrawing;

    // stdin input for headless/console mode
    // (might stay null if we don't want console input)
    std::unique_ptr<Mc::ConsoleReader> consoleReader{nullptr};
};

// engine-owned subsystems, exposed as globals for less annoying access
extern Mouse *mouse;
extern Touch *touch;
extern Keyboard *keyboard;
extern App *app;
extern Graphics *g;
extern SoundEngine *soundEngine;
extern ResourceManager *resourceManager;
extern NetworkHandler *networkHandler;
extern AsyncIOHandler *io;
extern DirectoryWatcher *directoryWatcher;

// owned by initialization layer (Environment)
extern Engine *engine;

void _restart();
void _printsize();
void _fullscreen();
void _borderless();
void _minimize();
void _maximize();
void _toggleresizable();
void _focus();
void _center();
void _errortest();
void _dpiinfo();

// black and purple placeholder texture, valid from engine startup to shutdown
extern Image *MISSING_TEXTURE;
