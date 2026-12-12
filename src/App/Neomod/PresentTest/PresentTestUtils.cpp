// Copyright (c) 2026, WH, All rights reserved.
#include "config.h"

#include "PresentTestUtils.h"

#include "ConVar.h"
#include "Environment.h"
#include "Graphics.h"
#include "Timing.h"
#include "types.h"

#include "fmt/format.h"

#include <iterator>
#include <string>
#include <string_view>

#if defined(MCENGINE_PLATFORM_WINDOWS)
#include "SString.h"
#include "UniString.h"
#include "dynutils.h"

#include "WinDebloatDefs.h"
// dwmapi.h needs the gdi types
#undef NOGDI
#undef NOTEXTMETRIC
#include <windows.h>
#include <dwmapi.h>
#include <dxgi1_6.h>
#elif defined(MCENGINE_PLATFORM_MACOS)
#include <CoreGraphics/CGGeometry.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include "Algorithms.h"

#include <array>
#elif defined(MCENGINE_PLATFORM_LINUX)
#include <SDL3/SDL_video.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>

#include "dynutils.h"

#include <functional>
#include <optional>
#include <utility>
#include <vector>
#if __has_include(<wayland-client-core.h>)
#include <wayland-client-core.h>
#define PRESENTTEST_WAYLAND
#endif
#endif

namespace {
// seconds since the call before (0 for the first), for turning counters into rates
struct Interval {
    u64 lastNS{0};
    f64 next() {
        const u64 now = Timing::getTicksNS();
        const f64 seconds = this->lastNS != 0 ? (f64)(now - this->lastNS) / (f64)Timing::NS_PER_SECOND : 0.;
        this->lastNS = now;
        return seconds;
    }
};
}  // namespace

#if defined(MCENGINE_PLATFORM_WINDOWS)

namespace {
// a com object, released when it goes
template <typename T>
class Com {
    NOCOPY_NOMOVE(Com)
   public:
    Com() = default;
    ~Com() { this->reset(); }
    void reset() {
        if(this->p) this->p->Release();
        this->p = nullptr;
    }
    // for the functions that hand one out
    T **put() {
        this->reset();
        return &this->p;
    }
    void **putVoid() { return reinterpret_cast<void **>(this->put()); }
    T *operator->() const { return this->p; }

   private:
    T *p{nullptr};
};
}  // namespace

// the dxgi swapchain (DirectX11, or SDL_gpu on D3D12), how often the desktop window manager composes, and the output
// the window is on
struct PresentTestUtils::Impl {
    NOCOPY_NOMOVE(Impl)
   public:
    Impl() {
        if(this->dwmapi) {
            this->getTimingInfo =
                dynutils::load_func<decltype(DwmGetCompositionTimingInfo)>(this->dwmapi, "DwmGetCompositionTimingInfo");
        }
        if(this->dxgi) {
            this->createFactory = dynutils::load_func<decltype(CreateDXGIFactory1)>(this->dxgi, "CreateDXGIFactory1");
        }
    }
    ~Impl() {
        dynutils::unload_lib(this->dwmapi);
        dynutils::unload_lib(this->dxgi);
    }

    void onFrame() {}

    void describe(const Row &row) {
        const f64 seconds = this->interval.next();
        if(auto *swapChain = static_cast<IDXGISwapChain1 *>(env->getSwapChain()))
            this->describeSwapChain(row, swapChain);

        // the desktop window manager composes when anything it shows changes. frames it doesn't compose (independent
        // flip, exclusive fullscreen) don't make it compose, so then it composes far less often than the screen
        // refreshes, unless something else on the screen changes
        DWM_TIMING_INFO info{};
        info.cbSize = sizeof(info);
        if(this->getTimingInfo && SUCCEEDED(this->getTimingInfo(nullptr, &info))) {
            if(seconds > 0. && this->lastComposed != 0) {
                const f64 rate = (f64)(info.cFrame - this->lastComposed) / seconds;
                row("dwm", fmt::format("{:.0f} compositions/s", rate),
                    rate < 0.1 * env->getDisplayRefreshRate() ? Rating::GOOD : Rating::FAIR);
            }
            this->lastComposed = info.cFrame;
        }

        if(const HMONITOR monitor = MonitorFromWindow(this->hwnd, MONITOR_DEFAULTTONEAREST); monitor != this->monitor) {
            this->monitor = monitor;
            this->findOutput();
        }
        if(!this->output.empty()) row("output", this->output, Rating::NONE);
        // more than one gpu: the frames are copied over to the one the screen is on if that isn't the renderer one
        if(!this->displayGPU.empty()) {
            const bool copied = !SString::contains_ncase(g->getModel(), this->displayGPU) &&
                                !SString::contains_ncase(this->displayGPU, g->getModel());
            row("display gpu", this->displayGPU, copied ? Rating::BAD : Rating::NONE);
        }
    }

   private:
    void describeSwapChain(const Row &row, IDXGISwapChain1 *swapChain) {
        if(swapChain != this->lastSwapChain) {
            this->lastSwapChain = swapChain;
            this->lastStats = {};  // a new one counts from 0
        }

        if(DXGI_SWAP_CHAIN_DESC1 desc{}; SUCCEEDED(swapChain->GetDesc1(&desc))) {
            BOOL exclusive = FALSE;
            swapChain->GetFullscreenState(&exclusive, nullptr);
            const bool flip =
                desc.SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD || desc.SwapEffect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            const std::string_view effect = desc.SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD      ? "flip discard"
                                            : desc.SwapEffect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL ? "flip sequential"
                                            : desc.SwapEffect == DXGI_SWAP_EFFECT_DISCARD         ? "blit discard"
                                                                                                  : "blit sequential";
            // exclusive fullscreen goes straight to the screen, the desktop window manager copies every blit model
            // frame, and what it does with flip model frames is the composition
            row("swapchain",
                fmt::format("{}, {} buffers{}{}", effect, desc.BufferCount,
                            desc.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING ? ", tearing allowed" : "",
                            exclusive ? ", exclusive fullscreen" : ""),
                exclusive ? Rating::GOOD
                : flip    ? Rating::NONE
                          : Rating::BAD);
        }

        // what the desktop window manager does with the frames (flip model only)
        if(Com<IDXGISwapChainMedia> media;
           SUCCEEDED(swapChain->QueryInterface(__uuidof(IDXGISwapChainMedia), media.putVoid()))) {
            if(DXGI_FRAME_STATISTICS_MEDIA stats{}; SUCCEEDED(media->GetFrameStatisticsMedia(&stats))) {
                switch(stats.CompositionMode) {
                    case DXGI_FRAME_PRESENTATION_MODE_OVERLAY:
                        row("composition", "overlay, not composed", Rating::GOOD);
                        break;
                    case DXGI_FRAME_PRESENTATION_MODE_COMPOSED:
                        row("composition", "composed by DWM", Rating::FAIR);
                        break;
                    case DXGI_FRAME_PRESENTATION_MODE_COMPOSITION_FAILURE:
                        row("composition", "composition failed", Rating::BAD);
                        break;
                    default:
                        row("composition", "none", Rating::NONE);
                        break;
                }
            }
        }

        // the last frame that reached the screen, against the last one presented: the ones between are queued
        DXGI_FRAME_STATISTICS stats{};
        UINT presented = 0;
        if(FAILED(swapChain->GetFrameStatistics(&stats)) || FAILED(swapChain->GetLastPresentCount(&presented))) {
            this->lastStats = {};
            return;
        }
        if(LARGE_INTEGER frequency; this->lastStats.SyncQPCTime.QuadPart != 0 &&
                                    stats.SyncQPCTime.QuadPart > this->lastStats.SyncQPCTime.QuadPart &&
                                    QueryPerformanceFrequency(&frequency)) {
            const f64 seconds =
                (f64)(stats.SyncQPCTime.QuadPart - this->lastStats.SyncQPCTime.QuadPart) / (f64)frequency.QuadPart;
            std::string shown =
                fmt::format("{:.0f}/s", (f64)(stats.PresentCount - this->lastStats.PresentCount) / seconds);
            if(const UINT refreshes = stats.SyncRefreshCount - this->lastStats.SyncRefreshCount; refreshes > 0) {
                fmt::format_to(std::back_inserter(shown), " over {:.0f} refreshes/s", (f64)refreshes / seconds);
            }
            fmt::format_to(std::back_inserter(shown), ", {} queued", presented - stats.PresentCount);
            row("frames shown", std::move(shown), Rating::NONE);
        }
        this->lastStats = stats;
    }

    // the output on this->monitor and the gpu it's connected to
    void findOutput() {
        this->output.clear();
        this->displayGPU.clear();
        Com<IDXGIFactory1> factory;
        if(!this->createFactory || FAILED(this->createFactory(__uuidof(IDXGIFactory1), factory.putVoid()))) return;

        BOOL tearing = FALSE;
        if(Com<IDXGIFactory5> factory5;
           SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory5), factory5.putVoid()))) {
            if(FAILED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing)))) {
                tearing = FALSE;
            }
        }

        int gpus = 0;
        std::string gpu;
        Com<IDXGIAdapter1> adapter;
        for(UINT a = 0; factory->EnumAdapters1(a, adapter.put()) == S_OK; a++) {
            DXGI_ADAPTER_DESC1 adapterDesc{};
            if(FAILED(adapter->GetDesc1(&adapterDesc)) || (adapterDesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
            gpus++;

            Com<IDXGIOutput> dxgiOutput;
            for(UINT o = 0; adapter->EnumOutputs(o, dxgiOutput.put()) == S_OK; o++) {
                if(DXGI_OUTPUT_DESC desc{}; FAILED(dxgiOutput->GetDesc(&desc)) || desc.Monitor != this->monitor) {
                    continue;
                }
                const std::wstring_view description{adapterDesc.Description, std::size(adapterDesc.Description)};
                gpu = UniString::to_utf8(description.substr(0, description.find(L'\0')));

                std::string value;
                if(Com<IDXGIOutput6> output6;
                   SUCCEEDED(dxgiOutput->QueryInterface(__uuidof(IDXGIOutput6), output6.putVoid()))) {
                    if(DXGI_OUTPUT_DESC1 desc{}; SUCCEEDED(output6->GetDesc1(&desc))) {
                        if(desc.BitsPerColor > 0) value = fmt::format("{} bpc ", desc.BitsPerColor);
                        value += desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ? "HDR, " : "SDR, ";
                    }
                }
                // overlay planes let it show a window's frames without composing them
                BOOL overlays = FALSE;
                if(Com<IDXGIOutput2> output2;
                   SUCCEEDED(dxgiOutput->QueryInterface(__uuidof(IDXGIOutput2), output2.putVoid()))) {
                    overlays = output2->SupportsOverlays();
                }
                fmt::format_to(std::back_inserter(value), "overlays {}, tearing {}", overlays ? "yes" : "no",
                               tearing ? "yes" : "no");
                this->output = std::move(value);
            }
        }
        if(gpus > 1) this->displayGPU = std::move(gpu);
    }

    const HWND hwnd{env->getHwnd()};
    dynutils::lib_obj *dwmapi{dynutils::load_lib_system("dwmapi.dll")};
    dynutils::lib_obj *dxgi{dynutils::load_lib_system("dxgi.dll")};
    decltype(DwmGetCompositionTimingInfo) *getTimingInfo{nullptr};
    decltype(CreateDXGIFactory1) *createFactory{nullptr};

    Interval interval;
    DWM_FRAME_COUNT lastComposed{0};
    const IDXGISwapChain1 *lastSwapChain{nullptr};  // only compared with
    DXGI_FRAME_STATISTICS lastStats{};

    // what findOutput() found
    HMONITOR monitor{nullptr};
    std::string output;
    std::string displayGPU;  // with more than one gpu
};

#elif defined(MCENGINE_PLATFORM_MACOS)

namespace {
// sends an objective-c message, R being what the method returns
template <typename R = id, typename... Args>
R send(id receiver, const char *selector, Args... args) {
    return reinterpret_cast<R (*)(id, SEL, Args...)>(objc_msgSend)(receiver, sel_registerName(selector), args...);
}

// whether it has the method (some are only in newer versions of macOS)
bool responds(id receiver, const char *selector) {
    return receiver && send<BOOL>(receiver, "respondsToSelector:", sel_registerName(selector));
}

std::string utf8(id string) {
    const char *text = string ? send<const char *>(string, "UTF8String") : nullptr;
    return text ? text : "";
}
}  // namespace

// the screen and the window, the metal layer (SDL_gpu), and whether the system slows down
struct PresentTestUtils::Impl {
    NOCOPY_NOMOVE(Impl)
   public:
    Impl() = default;
    ~Impl() = default;

    void onFrame() {}

    void describe(const Row &row) {
        // the objects handed out here are autoreleased
        id pool = send(send(reinterpret_cast<id>(objc_getClass("NSAutoreleasePool")), "alloc"), "init");

        if(this->window) this->describeWindow(row);

        // a hot or low power mac lowers clocks and refresh rates
        id process = send(reinterpret_cast<id>(objc_getClass("NSProcessInfo")), "processInfo");
        constexpr std::array<std::string_view, 4> THERMAL_STATES{"nominal", "fair", "serious", "critical"};
        const long thermal = responds(process, "thermalState") ? send<long>(process, "thermalState") : 0;
        const bool lowPower =
            responds(process, "isLowPowerModeEnabled") && send<BOOL>(process, "isLowPowerModeEnabled");
        row("power",
            fmt::format("thermal state {}{}", THERMAL_STATES[Mc::clamp<long>(thermal, 0, 3)],
                        lowPower ? ", low power mode" : ""),
            thermal >= 2 || lowPower ? Rating::FAIR : Rating::NONE);

        send<void>(pool, "drain");
    }

   private:
    void describeWindow(const Row &row) {
        if(id screen = send(this->window, "screen")) {
            std::string value = responds(screen, "localizedName") ? utf8(send(screen, "localizedName")) : "";
            // a range on adaptive sync (ProMotion) displays
            if(responds(screen, "minimumRefreshInterval")) {
                const auto fastest = send<f64>(screen, "minimumRefreshInterval");
                const auto slowest = send<f64>(screen, "maximumRefreshInterval");
                if(fastest > 0. && slowest > fastest * 1.01) {
                    fmt::format_to(std::back_inserter(value), ", adaptive sync {:.0f}-{:.0f} Hz", 1. / slowest,
                                   1. / fastest);
                }
            }
            row("screen", std::move(value), Rating::NONE);
        }

        // frames only skip the compositor (direct to display) in a fullscreen space, and an occluded window is throttled
        const auto style = send<unsigned long>(this->window, "styleMask");
        const auto occlusion = send<unsigned long>(this->window, "occlusionState");
        constexpr unsigned long FULLSCREEN = 1UL << 14;  // NSWindowStyleMaskFullScreen
        constexpr unsigned long VISIBLE = 1UL << 1;      // NSWindowOcclusionStateVisible
        const bool occluded = !(occlusion & VISIBLE);
        const bool fullscreen = style & FULLSCREEN;
        row("window",
            fmt::format("{}{}", fullscreen ? "in a fullscreen space" : "on the desktop", occluded ? ", occluded" : ""),
            occluded     ? Rating::BAD
            : fullscreen ? Rating::GOOD
                         : Rating::FAIR);

        if(id layer = this->findMetalLayer()) {
            const bool vsync = !responds(layer, "displaySyncEnabled") || send<BOOL>(layer, "displaySyncEnabled");
            const auto drawables =
                responds(layer, "maximumDrawableCount") ? send<unsigned long>(layer, "maximumDrawableCount") : 3;
            const bool opaque = send<BOOL>(layer, "isOpaque");
            const auto drawable = send<CGSize>(layer, "drawableSize");
            const bool scaled =
                (f32)drawable.width != g->getResolution().x || (f32)drawable.height != g->getResolution().y;
            std::string value = fmt::format("vsync {}, {} drawables", vsync ? "on" : "off", drawables);
            if(!opaque) value += ", translucent";
            if(scaled) fmt::format_to(std::back_inserter(value), ", drawable {}x{}", drawable.width, drawable.height);
            // a translucent layer is always composed, a scaled one is blurry too
            row("metal layer", std::move(value), scaled ? Rating::BAD : !opaque ? Rating::FAIR : Rating::NONE);
        }
    }

    // the layer SDL_gpu presents to, on a view of its own over the content view
    [[nodiscard]] id findMetalLayer() const {
        auto metalLayer = objc_getClass("CAMetalLayer");
        id content = send(this->window, "contentView");
        if(!metalLayer || !content) return nullptr;
        id subviews = send(content, "subviews");
        const auto count = send<unsigned long>(subviews, "count");
        for(unsigned long i = 0; i < count; i++) {
            id layer = send(send(subviews, "objectAtIndex:", i), "layer");
            if(layer && send<BOOL>(layer, "isKindOfClass:", metalLayer)) return layer;
        }
        return nullptr;
    }

    id window{reinterpret_cast<id>(env->getHwnd())};  // NSWindow
};

#elif defined(MCENGINE_PLATFORM_LINUX)

namespace {
using Rating = PresentTestUtils::Rating;

// whether a space separated extension list has it
bool hasExtension(const char *extensions, std::string_view name) {
    for(std::string_view rest = extensions ? extensions : ""; !rest.empty();) {
        const uSz end = rest.find(' ');
        if(rest.substr(0, end) == name) return true;
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
    }
    return false;
}

// the window manager and the compositor, asked over the connection the window is on
class X11Session {
    NOCOPY_NOMOVE(X11Session)
   public:
    explicit X11Session(Display *display) {
        if(!this->lib || !display) return;
        this->internAtom = dynutils::load_func<decltype(XInternAtom)>(this->lib, "XInternAtom");
        this->getSelectionOwner = dynutils::load_func<decltype(XGetSelectionOwner)>(this->lib, "XGetSelectionOwner");
        this->getWindowProperty = dynutils::load_func<decltype(XGetWindowProperty)>(this->lib, "XGetWindowProperty");
        this->xFree = dynutils::load_func<decltype(XFree)>(this->lib, "XFree");
        this->setErrorHandler = dynutils::load_func<decltype(XSetErrorHandler)>(this->lib, "XSetErrorHandler");
        if(this->internAtom && this->getSelectionOwner && this->getWindowProperty && this->xFree &&
           this->setErrorHandler) {
            this->display = display;
        }
    }
    ~X11Session() { dynutils::unload_lib(this->lib); }

    // e.g. "KWin, compositor running, asks to bypass it", rated by whether the compositor composes the window
    [[nodiscard]] std::pair<std::string, Rating> describe(Window window) const {
        using enum Rating;
        if(!this->display) return {{}, NONE};
        // a window gone between the calls is an x error, which would end the process
        XErrorHandler previous = this->setErrorHandler([](Display *, XErrorEvent *) { return 0; });

        const int screen = DefaultScreen(this->display);
        std::string value;
        // the window manager names itself on a window the root window points to
        if(const auto check =
               this->longProperty(RootWindow(this->display, screen), "_NET_SUPPORTING_WM_CHECK", XA_WINDOW)) {
            value = this->utf8Property(*check, "_NET_WM_NAME");
        }
        if(value.empty()) value = "no window manager name";

        const Atom compositor = this->internAtom(this->display, fmt::format("_NET_WM_CM_S{}", screen).c_str(), False);
        const bool composited = this->getSelectionOwner(this->display, compositor) != None;
        value += composited ? ", compositor running" : ", no compositor";
        // 1: asks the compositor to leave it alone (SDL does by default, honoured in fullscreen at most), 2: asks to
        // be composed
        const auto bypass = this->longProperty(window, "_NET_WM_BYPASS_COMPOSITOR", XA_CARDINAL);
        if(composited) value += bypass == 1 ? ", asks to bypass it" : bypass == 2 ? ", asks to be composed" : "";

        this->setErrorHandler(previous);
        return {std::move(value), !composited ? GOOD : bypass == 1 ? NONE : FAIR};
    }

   private:
    // the first item of a 32 bit property (handed out as longs), if it's set
    [[nodiscard]] std::optional<unsigned long> longProperty(Window window, const char *name, Atom type) const {
        const Atom property = this->internAtom(this->display, name, True);
        Atom actualType = None;
        int format = 0;
        unsigned long items = 0, after = 0;
        unsigned char *data = nullptr;
        std::optional<unsigned long> value;
        if(property != None && this->getWindowProperty(this->display, window, property, 0, 1, False, type, &actualType,
                                                       &format, &items, &after, &data) == Success) {
            if(data && format == 32 && items > 0) value = *reinterpret_cast<unsigned long *>(data);
            if(data) this->xFree(data);
        }
        return value;
    }

    [[nodiscard]] std::string utf8Property(Window window, const char *name) const {
        const Atom property = this->internAtom(this->display, name, True);
        const Atom type = this->internAtom(this->display, "UTF8_STRING", True);
        Atom actualType = None;
        int format = 0;
        unsigned long items = 0, after = 0;
        unsigned char *data = nullptr;
        std::string value;
        if(property != None && type != None &&
           this->getWindowProperty(this->display, window, property, 0, 256, False, type, &actualType, &format, &items,
                                   &after, &data) == Success) {
            if(data && format == 8) value.assign(reinterpret_cast<const char *>(data), items);
            if(data) this->xFree(data);
        }
        return value;
    }

    dynutils::lib_obj *lib{dynutils::load_lib_system("libX11.so.6")};
    decltype(XInternAtom) *internAtom{nullptr};
    decltype(XGetSelectionOwner) *getSelectionOwner{nullptr};
    decltype(XGetWindowProperty) *getWindowProperty{nullptr};
    decltype(XFree) *xFree{nullptr};
    decltype(XSetErrorHandler) *setErrorHandler{nullptr};
    Display *display{nullptr};  // without the functions above, it stays null
};

// the media stream counter (refreshes) and swap buffer counter of the window, from GLX_OML_sync_control or
// EGL_CHROMIUM_sync_control
struct SyncValues {
    i64 ust, msc, sbc;
};

#ifdef PRESENTTEST_WAYLAND
// presentation-time, as wayland-scanner would write it (only what's used here; object arguments only need their
// interface where they're created)
const wl_interface *NO_TYPES[7]{};
const wl_message FEEDBACK_EVENTS[]{
    {.name = "sync_output", .signature = "o", .types = NO_TYPES},
    {.name = "presented", .signature = "uuuuuuu", .types = NO_TYPES},
    {.name = "discarded", .signature = "", .types = NO_TYPES},
};
const wl_interface FEEDBACK_INTERFACE{.name = "wp_presentation_feedback",
                                      .version = 1,
                                      .method_count = 0,
                                      .methods = nullptr,
                                      .event_count = 3,
                                      .events = FEEDBACK_EVENTS};
const wl_interface *FEEDBACK_TYPES[]{nullptr, &FEEDBACK_INTERFACE};
const wl_message PRESENTATION_REQUESTS[]{
    {.name = "destroy", .signature = "", .types = NO_TYPES},
    {.name = "feedback", .signature = "on", .types = FEEDBACK_TYPES},
};
const wl_message PRESENTATION_EVENTS[]{
    {.name = "clock_id", .signature = "u", .types = NO_TYPES},
};
const wl_interface PRESENTATION_INTERFACE{.name = "wp_presentation",
                                          .version = 1,
                                          .method_count = 2,
                                          .methods = PRESENTATION_REQUESTS,
                                          .event_count = 1,
                                          .events = PRESENTATION_EVENTS};

// how the compositor showed every frame: scanned out as it is (zero copy) or composed, synced to the refresh, or
// replaced by a newer one before it got shown (discarded)
class WaylandFeedback {
    NOCOPY_NOMOVE(WaylandFeedback)
   public:
    WaylandFeedback(wl_display *display, wl_proxy *surface) : display(display), surface(surface) {
        if(!this->lib || !display || !surface || !this->load()) return;

        // a queue of its own, which only it dispatches
        this->queue = this->createQueue(display);
        auto *wrapper = static_cast<wl_proxy *>(this->createWrapper(display));
        this->setQueue(wrapper, this->queue);
        constexpr u32 GET_REGISTRY = 1;
        this->registry = this->marshalConstructor(wrapper, GET_REGISTRY, this->registryInterface, nullptr);
        this->destroyWrapper(wrapper);
        if(!this->registry) return;
        static constexpr RegistryListener REGISTRY_LISTENER{.global = &WaylandFeedback::onGlobal,
                                                            .globalRemove = [](void *, wl_proxy *, u32) {}};
        this->addListener(this->registry,
                          reinterpret_cast<void (**)()>(const_cast<RegistryListener *>(&REGISTRY_LISTENER)), this);
        this->roundtrip(display, this->queue);
    }

    ~WaylandFeedback() {
        for(wl_proxy *feedback : this->pending) this->destroyProxy(feedback);
        if(this->presentation) {
            constexpr u32 DESTROY = 0;
            this->marshal(this->presentation, DESTROY);
            this->destroyProxy(this->presentation);
        }
        if(this->registry) this->destroyProxy(this->registry);
        if(this->queue) this->destroyQueue(this->queue);
        dynutils::unload_lib(this->lib);
    }

    // asks about the next commit, which is the next frame. while frames aren't shown (minimized), only this many
    // questions wait
    void request() {
        if(!this->presentation) return;
        this->dispatchPending(this->display, this->queue);
        if(this->pending.size() >= 64) return;
        constexpr u32 FEEDBACK = 1;
        if(wl_proxy *feedback =
               this->marshalConstructor(this->presentation, FEEDBACK, &FEEDBACK_INTERFACE, this->surface, nullptr)) {
            static constexpr FeedbackListener FEEDBACK_LISTENER{.syncOutput = [](void *, wl_proxy *, wl_proxy *) {},
                                                                .presented = &WaylandFeedback::onPresented,
                                                                .discarded = &WaylandFeedback::onDiscarded};
            this->addListener(feedback,
                              reinterpret_cast<void (**)()>(const_cast<FeedbackListener *>(&FEEDBACK_LISTENER)), this);
            this->pending.push_back(feedback);
        }
    }

    void describe(const PresentTestUtils::Row &row, f64 seconds) {
        if(!this->presentation) return;
        this->dispatchPending(this->display, this->queue);

        const Counts counts = std::exchange(this->counts, {});
        if(seconds <= 0. || counts.presented + counts.discarded == 0) return;

        if(counts.presented > 0) {
            const auto percent = [&](u32 n) { return 100. * (f64)n / (f64)counts.presented; };
            std::string composition = counts.zeroCopy == counts.presented ? "direct scanout (zero copy)"
                                      : counts.zeroCopy == 0
                                          ? "composited"
                                          : fmt::format("direct scanout {:.0f}%", percent(counts.zeroCopy));
            if(counts.synced < counts.presented) {
                fmt::format_to(std::back_inserter(composition), ", {:.0f}% not synced to the refresh",
                               100. - percent(counts.synced));
            }
            // the refresh is only given while it's constant
            if(counts.variable == counts.presented) composition += ", variable refresh";
            row("composition", std::move(composition),
                counts.zeroCopy == counts.presented ? Rating::GOOD : Rating::FAIR);
        }

        std::string shown = fmt::format("{:.0f}/s", (f64)counts.presented / seconds);
        if(this->last.seq != 0 && counts.seq > this->last.seq && counts.ns > this->last.ns) {
            fmt::format_to(
                std::back_inserter(shown), " over {:.0f} refreshes/s",
                (f64)(counts.seq - this->last.seq) * (f64)Timing::NS_PER_SECOND / (f64)(counts.ns - this->last.ns));
        }
        fmt::format_to(std::back_inserter(shown), ", {:.0f}/s discarded", (f64)counts.discarded / seconds);
        row("frames shown", std::move(shown), counts.presented == 0 ? Rating::BAD : Rating::NONE);
        if(counts.seq != 0) this->last = {.seq = counts.seq, .ns = counts.ns};
    }

   private:
    struct RegistryListener {
        void (*global)(void *data, wl_proxy *registry, u32 name, const char *interface, u32 version);
        void (*globalRemove)(void *data, wl_proxy *registry, u32 name);
    };
    struct FeedbackListener {
        void (*syncOutput)(void *data, wl_proxy *feedback, wl_proxy *output);
        void (*presented)(void *data, wl_proxy *feedback, u32 secondsHi, u32 secondsLo, u32 nanoseconds, u32 refresh,
                          u32 seqHi, u32 seqLo, u32 flags);
        void (*discarded)(void *data, wl_proxy *feedback);
    };

    // since the last describe()
    struct Counts {
        u32 presented{0}, discarded{0}, zeroCopy{0}, synced{0}, variable{0};
        u64 seq{0}, ns{0};  // of the last frame shown (no seq without a refresh counter)
    };

    static void onGlobal(void *data, wl_proxy *registry, u32 name, const char *interface, u32 /*version*/) {
        auto *self = static_cast<WaylandFeedback *>(data);
        if(std::string_view{interface} != PRESENTATION_INTERFACE.name || self->presentation) return;
        constexpr u32 BIND = 0;
        self->presentation = self->marshalConstructorVersioned(registry, BIND, &PRESENTATION_INTERFACE, 1, name,
                                                               PRESENTATION_INTERFACE.name, 1, nullptr);
    }

    static void onPresented(void *data, wl_proxy *feedback, u32 secondsHi, u32 secondsLo, u32 nanoseconds, u32 refresh,
                            u32 seqHi, u32 seqLo, u32 flags) {
        constexpr u32 VSYNC = 0x1, ZERO_COPY = 0x8;
        auto *self = static_cast<WaylandFeedback *>(data);
        Counts &counts = self->counts;
        counts.presented++;
        counts.zeroCopy += (flags & ZERO_COPY) != 0;
        counts.synced += (flags & VSYNC) != 0;
        counts.variable += refresh == 0;
        if(const u64 seq = ((u64)seqHi << 32) | seqLo; seq != 0) {
            counts.seq = seq;
            counts.ns = (((u64)secondsHi << 32) | secondsLo) * Timing::NS_PER_SECOND + nanoseconds;
        }
        self->forget(feedback);
    }

    static void onDiscarded(void *data, wl_proxy *feedback) {
        auto *self = static_cast<WaylandFeedback *>(data);
        self->counts.discarded++;
        self->forget(feedback);
    }

    void forget(wl_proxy *feedback) {
        std::erase(this->pending, feedback);
        this->destroyProxy(feedback);
    }

    bool load() {
        const auto get = [this]<typename F>(F *&function, const char *name) {
            function = dynutils::load_func<F>(this->lib, name);
            return function != nullptr;
        };
        return get(this->createQueue, "wl_display_create_queue") && get(this->destroyQueue, "wl_event_queue_destroy") &&
               get(this->createWrapper, "wl_proxy_create_wrapper") &&
               get(this->destroyWrapper, "wl_proxy_wrapper_destroy") && get(this->setQueue, "wl_proxy_set_queue") &&
               get(this->marshal, "wl_proxy_marshal") &&
               get(this->marshalConstructor, "wl_proxy_marshal_constructor") &&
               get(this->marshalConstructorVersioned, "wl_proxy_marshal_constructor_versioned") &&
               get(this->addListener, "wl_proxy_add_listener") && get(this->destroyProxy, "wl_proxy_destroy") &&
               get(this->roundtrip, "wl_display_roundtrip_queue") &&
               get(this->dispatchPending, "wl_display_dispatch_queue_pending") &&
               get(this->registryInterface, "wl_registry_interface");
    }

    // the process has it loaded already when SDL talks to a wayland compositor
    dynutils::lib_obj *lib{dynutils::load_lib_system("libwayland-client.so.0")};
    decltype(wl_display_create_queue) *createQueue{nullptr};
    decltype(wl_event_queue_destroy) *destroyQueue{nullptr};
    decltype(wl_proxy_create_wrapper) *createWrapper{nullptr};
    decltype(wl_proxy_wrapper_destroy) *destroyWrapper{nullptr};
    decltype(wl_proxy_set_queue) *setQueue{nullptr};
    decltype(wl_proxy_marshal) *marshal{nullptr};
    decltype(wl_proxy_marshal_constructor) *marshalConstructor{nullptr};
    decltype(wl_proxy_marshal_constructor_versioned) *marshalConstructorVersioned{nullptr};
    decltype(wl_proxy_add_listener) *addListener{nullptr};
    decltype(wl_proxy_destroy) *destroyProxy{nullptr};
    decltype(wl_display_roundtrip_queue) *roundtrip{nullptr};
    decltype(wl_display_dispatch_queue_pending) *dispatchPending{nullptr};
    const wl_interface *registryInterface{nullptr};

    wl_display *display;
    wl_proxy *surface;
    wl_event_queue *queue{nullptr};
    wl_proxy *registry{nullptr};
    wl_proxy *presentation{nullptr};  // without one, the compositor doesn't tell
    std::vector<wl_proxy *> pending;  // the frames it asked about
    Counts counts;
    struct {
        u64 seq{0}, ns{0};
    } last;  // counts.seq and counts.ns at the describe() before
};
#endif
}  // namespace

// the session and the driver settings in the environment, the swap interval and swap counters (GLX/EGL), and how
// the wayland compositor shows the frames
struct PresentTestUtils::Impl {
    NOCOPY_NOMOVE(Impl)
   public:
    Impl() {
        for(const char *name :
            {"vblank_mode", "__GL_SYNC_TO_VBLANK", "__GL_MaxFramesAllowed", "__GL_GSYNC_ALLOWED", "__GL_VRR_ALLOWED",
             "MESA_VK_WSI_PRESENT_MODE", "mesa_glthread", "__GL_THREADED_OPTIMIZATIONS"}) {
            bool unset = true;
            const std::string value = Environment::getEnvVariable(name, &unset);
            if(!unset) {
                fmt::format_to(std::back_inserter(this->driverEnv), "{}{}={}", this->driverEnv.empty() ? "" : ", ",
                               name, value);
            }
        }

        if(env->isX11()) this->x11.emplace(static_cast<Display *>(env->getNativeDisplay()));
        if(env->usingGL()) this->findSyncValues();
#ifdef PRESENTTEST_WAYLAND
        if(env->isWayland()) {
            this->wayland.emplace(static_cast<wl_display *>(env->getNativeDisplay()),
                                  reinterpret_cast<wl_proxy *>(env->getHwnd()));
        }
#endif
    }
    ~Impl() = default;

    void onFrame() {
#ifdef PRESENTTEST_WAYLAND
        if(this->wayland) this->wayland->request();
#endif
    }

    void describe(const Row &row) {
        const f64 seconds = this->interval.next();

        std::string session{SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?"};
        Rating composed = Rating::NONE;
        if(this->x11) {
            auto [x11, rating] = this->x11->describe(this->window);
            if(!x11.empty()) session += ", " + x11;
            composed = rating;
        } else if(std::string desktop = Environment::getEnvVariable("XDG_CURRENT_DESKTOP"); !desktop.empty()) {
            session += ", " + desktop;
        }
        row("session", std::move(session), composed);
        if(!this->driverEnv.empty()) row("driver env", this->driverEnv, Rating::FAIR);

        // what the driver does against what vsync asks for
        if(this->swapInterval) {
            const int swap = this->swapInterval();
            row("swap interval", fmt::format("{}", swap),
                (swap != 0) != cv::vsync.getBool() ? Rating::BAD : Rating::NONE);
        }
        if(SyncValues values{}; this->syncValues && this->syncValues(values)) {
            if(seconds > 0. && this->lastSync) {
                row("frames shown",
                    fmt::format("{:.0f}/s over {:.0f} refreshes/s", (f64)(values.sbc - this->lastSync->sbc) / seconds,
                                (f64)(values.msc - this->lastSync->msc) / seconds),
                    Rating::NONE);
            }
            this->lastSync = values;
        }
#ifdef PRESENTTEST_WAYLAND
        if(this->wayland) this->wayland->describe(row, seconds);
#endif
    }

   private:
    // the counters of the drawable the gl context draws to, if the driver has them
    void findSyncValues() {
        if(void *display = SDL_EGL_GetCurrentDisplay()) {
            using QueryString = const char *(*)(void *display, i32 name);
            using GetCurrentSurface = void *(*)(i32 readDraw);
            using GetSyncValues = u32 (*)(void *display, void *surface, i64 *ust, i64 *msc, i64 *sbc);
            constexpr i32 EXTENSIONS = 0x3055, DRAW = 0x3059;
            const auto queryString = reinterpret_cast<QueryString>(SDL_EGL_GetProcAddress("eglQueryString"));
            const auto getCurrentSurface =
                reinterpret_cast<GetCurrentSurface>(SDL_EGL_GetProcAddress("eglGetCurrentSurface"));
            const auto getSyncValues =
                reinterpret_cast<GetSyncValues>(SDL_EGL_GetProcAddress("eglGetSyncValuesCHROMIUM"));
            if(!queryString || !getCurrentSurface || !getSyncValues ||
               !hasExtension(queryString(display, EXTENSIONS), "EGL_CHROMIUM_sync_control")) {
                return;
            }
            this->syncValues = [=](SyncValues &values) {
                return getSyncValues(display, getCurrentSurface(DRAW), &values.ust, &values.msc, &values.sbc) != 0;
            };
            return;
        }

        // GLX: the drawable is the window
        using QueryExtensionsString = const char *(*)(Display *display, int screen);
        using QueryDrawable = void (*)(Display *display, XID drawable, int attribute, unsigned int *value);
        using GetSyncValues = int (*)(Display *display, XID drawable, i64 *ust, i64 *msc, i64 *sbc);
        constexpr int SWAP_INTERVAL = 0x20F1;  // GLX_SWAP_INTERVAL_EXT
        const auto queryExtensions =
            reinterpret_cast<QueryExtensionsString>(SDL_GL_GetProcAddress("glXQueryExtensionsString"));
        auto *display = static_cast<Display *>(env->getNativeDisplay());
        if(!display || !queryExtensions) return;
        const char *extensions = queryExtensions(display, DefaultScreen(display));
        const XID drawable = this->window;

        // glXGetProcAddress hands out something for any name, so the extension list says what's there
        if(hasExtension(extensions, "GLX_EXT_swap_control")) {
            if(const auto queryDrawable = reinterpret_cast<QueryDrawable>(SDL_GL_GetProcAddress("glXQueryDrawable"))) {
                this->swapInterval = [=] {
                    unsigned int interval = 0;
                    queryDrawable(display, drawable, SWAP_INTERVAL, &interval);
                    return (int)interval;
                };
            }
        }
        if(hasExtension(extensions, "GLX_OML_sync_control")) {
            if(const auto getSyncValues =
                   reinterpret_cast<GetSyncValues>(SDL_GL_GetProcAddress("glXGetSyncValuesOML"))) {
                this->syncValues = [=](SyncValues &values) {
                    return getSyncValues(display, drawable, &values.ust, &values.msc, &values.sbc) != 0;
                };
            }
        }
    }

    const Window window{reinterpret_cast<Window>(env->getHwnd())};  // on x11
    Interval interval;
    std::string driverEnv;  // the settings in the environment that change how the driver presents
    std::optional<X11Session> x11;
    std::function<int()> swapInterval;
    std::function<bool(SyncValues &values)> syncValues;
    std::optional<SyncValues> lastSync;
#ifdef PRESENTTEST_WAYLAND
    std::optional<WaylandFeedback> wayland;
#endif
};

#else

struct PresentTestUtils::Impl {
    void onFrame() {}
    void describe(const Row & /*row*/) {}
};

#endif

PresentTestUtils::PresentTestUtils() : m_impl(std::make_unique<Impl>()) {}
PresentTestUtils::~PresentTestUtils() = default;

void PresentTestUtils::onFrame() { m_impl->onFrame(); }
void PresentTestUtils::describe(const Row &row) { m_impl->describe(row); }
