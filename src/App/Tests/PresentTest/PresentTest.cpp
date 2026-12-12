// Copyright (c) 2026, WH, All rights reserved.
#include "PresentTest.h"

#include "Algorithms.h"
#include "CBaseUIBox.h"
#include "CBaseUIButton.h"
#include "CBaseUIContainer.h"
#include "CBaseUIDispatch.h"
#include "CBaseUIDropdown.h"
#include "CBaseUIEventCtx.h"
#include "CBaseUINumberField.h"
#include "CBaseUIPopupLayer.h"
#include "CBaseUIStyledButton.h"
#include "CBaseUIStyledLabel.h"
#include "ConVar.h"
#include "ConVarHandler.h"
#include "Console.h"
#include "ContainerRanges.h"
#include "Engine.h"
#include "Environment.h"
#include "File.h"
#include "Font.h"
#include "Graphics.h"
#include "Image.h"
#include "KeyBindings.h"
#include "KeyboardEvent.h"
#include "Logging.h"
#include "MakeDelegateWrapper.h"
#include "Mouse.h"
#include "Paths.h"
#include "Profiler.h"
#include "ResourceManager.h"
#include "SString.h"
#include "Timing.h"
#include "UIStyle.h"
#include "VertexArrayObject.h"

#include "fmt/format.h"

#include <array>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Mc::Tests {

using std::string_view_literals::operator""sv;

namespace {
// keeps the scene convars out of the game config and console suggestions (presenttest.cfg has them)
constexpr u8 TESTONLY = cv::HIDDEN | cv::NOSAVE;

enum class Scene : u8 { TEARING, MOTION, LATENCY, PIXELS, COUNT };
constexpr std::array<std::string_view, (uSz)Scene::COUNT> SCENE_NAMES{"Tearing", "Motion", "Latency", "Pixel grid"};

ConVar pt_scene("pt_scene", 0, cv::CLIENT | TESTONLY, "0 = tearing, 1 = motion, 2 = input latency, 3 = pixel grid",
                cv::Range{0., (f64)Scene::COUNT - 1.});
ConVar pt_speed("pt_speed", 1200.f, cv::CLIENT | TESTONLY, "how fast the tearing bars and the motion scene move (px/s)",
                cv::Range{0., 20000.});
ConVar pt_step("pt_step", 0.f, cv::CLIENT | TESTONLY,
               "move this many px every frame instead of by time (0 = by time, at pt_speed)", cv::Range{0., 1000.});
ConVar pt_bars("pt_bars", 3, cv::CLIENT | TESTONLY, "how many bars the tearing scene scrolls", cv::Range{1., 64.});
ConVar pt_bar_width("pt_bar_width", 24.f, cv::CLIENT | TESTONLY, "the width of the tearing bars (px)",
                    cv::Range{1., 2000.});
ConVar pt_cpu_load("pt_cpu_load", 0.f, cv::CLIENT | TESTONLY, "busy-wait this many ms in every update",
                   cv::Range{0., 100.});
ConVar pt_gpu_load("pt_gpu_load", 0, cv::CLIENT | TESTONLY,
                   "draw this many invisible quads over the whole screen every frame", cv::Range{0., 10000.});
ConVar pt_soft_cursor("pt_soft_cursor", false, cv::CLIENT | TESTONLY,
                      "hide the os cursor over the window and draw one in the frame instead");
ConVar pt_hud("pt_hud", true, cv::CLIENT | TESTONLY, "show the frame time readout and graph");
ConVar pt_panel("pt_panel", true, cv::CLIENT | TESTONLY, "show the settings panel");
ConVar pt_graph_ms("pt_graph_ms", 0.f, cv::CLIENT | TESTONLY,
                   "the frame time graph shows up to this many ms (0 = two refresh periods)", cv::Range{0., 1000.});
ConVar pt_report("pt_report", cv::CLIENT | TESTONLY);  // logs the readout

// cfg/presenttest.cfg: loaded when it starts, what the panel sets is written back when it closes
constexpr std::string_view CONFIG{"presenttest"};

// units
constexpr f32 LABEL_WIDTH{155.f};
constexpr f32 HUD_WIDTH{660.f};
constexpr f32 COLUMN_WIDTH{300.f};

// the convar that makes the renderer wait for the swapchain right after presenting, if it has one
ConVar *blockImmediateConVar() {
    if(env->usingGL()) return cvars().getConVarByName("r_gl_block_immediate");
    if(env->usingSDLGPU()) return cvars().getConVarByName("r_gpu_block_immediate");
    return nullptr;
}

// the frame limiter setting SDLMain::iterate() paces by right now (always the gameplay one while focused, see
// isInGameplay()), and when it applies
struct Limiter {
    const ConVar *fps;
    std::string_view when;
};
Limiter currentLimiter() {
    if(!env->winFocused() || env->winMinimized()) return {&cv::fps_max_background, " (unfocused)"};
    return {&cv::fps_max, " (precise sleeps)"};
}

// how far moving things have gone (px), at `multiplier` times pt_speed
f64 travel(f64 multiplier) {
    if(const f64 step = pt_step.getDouble(); step > 0.) return (f64)engine->getFrameCount() * step * multiplier;
    return engine->getTime() * pt_speed.getDouble() * multiplier;
}

void addRect(VertexArrayObject &vao, f32 x, f32 y, f32 w, f32 h, Color color) {
    for(const vec2 corner :
        {vec2{x, y}, vec2{x + w, y}, vec2{x + w, y + h}, vec2{x, y}, vec2{x + w, y + h}, vec2{x, y + h}}) {
        vao.addVertex(corner);
        vao.addColor(color);
    }
}

void drawText(McFont *font, std::string_view text, f32 x, f32 y, Color color) {
    g->setColor(color);
    g->pushTransform();
    {
        g->translate(std::round(x), std::round(y + font->getHeight()));
        g->drawString(font, text);
    }
    g->popTransform();
}

Color groupColor(std::string_view group) {
    if(group == VPROF_BUDGETGROUP_SLEEP) return rgb(0x5555bb);
    if(group == VPROF_BUDGETGROUP_BETWEENFRAMES) return rgb(0x7777bb);
    if(group == VPROF_BUDGETGROUP_EVENTS) return rgb(0xdddd00);
    if(group == VPROF_BUDGETGROUP_UPDATE) return rgb(0x00bb00);
    if(group == VPROF_BUDGETGROUP_DRAW) return rgb(0xbf6500);
    if(group == VPROF_BUDGETGROUP_DRAW_SWAPBUFFERS) return rgb(0xdd2222);
    if(group == VPROF_BUDGETGROUP_ROOT) return rgb(0x888888);
    return rgb(0x00cccc);
}

// how the style draws `element` (see UIStyle::ControlState)
UIStyle::ControlState controlState(CBaseUIElement &element) {
    using enum UIStyle::ControlState;
    return !element.isEnabled()                            ? DISABLED
           : element.isActive() && element.isMouseInside() ? PRESSED
           : element.isMouseInside()                       ? HOVERED
                                                           : NORMAL;
}

// red, since it undoes every change to the settings, from any session before too
class ResetButton final : public CBaseUIStyledButton {
    NOCOPY_NOMOVE(ResetButton)
   public:
    using CBaseUIStyledButton::CBaseUIStyledButton;
    ~ResetButton() override = default;

    void draw() override {
        if(!this->isVisible()) return;
        using enum UIStyle::ControlState;
        const UIStyle::ControlState state = controlState(*this);
        g->setColor(state == PRESSED ? rgb(0x8a2222) : state == HOVERED ? rgb(0xcc3c3c) : rgb(0xaa2e2e));
        g->fillRect(this->getRect());
        uiStyle().drawText(this->getRect(), this->getText(), TEXT_JUSTIFICATION::CENTERED, state);
    }
};

// a column of controls for convars. each control shows the value of its convar (asked every tick while it isn't being
// used, so changes from elsewhere show up) and sets it
class ConVarForm final : public CBaseUIBox {
    NOCOPY_NOMOVE(ConVarForm)
   public:
    explicit ConVarForm(CBaseUIPopupLayer &popups) : CBaseUIBox(Axis::COLUMN), popups(popups) {
        this->setGap(uiStyle().metrics.gap);
    }
    ~ConVarForm() override = default;

    // the controls added after it go under a title bar that shows or hides them (hidden at first)
    void addSection(std::string title) {
        this->section = new CBaseUIBox(Axis::COLUMN);
        this->section->setGap(uiStyle().metrics.gap);
        this->section->setVisible(false);
        this->add(new SectionTitle(std::move(title), *this->section), BoxItem::fit());
        this->add(this->section, BoxItem::fit());
    }

    // a button that's checked while the convar is on
    CBaseUIElement *addToggle(ConVar &cvar, std::string label) {
        auto *button = new CBaseUIStyledButton(std::move(label), fmt::format("pt_panel_{}", cvar.getName()));
        button->setClickCallback([&cvar] { cvar.setValue(!cvar.getBool()); });
        this->section->add(button, BoxItem::fit());
        this->refreshers.emplace_back([button, &cvar] { button->setChecked(cvar.getBool()); });
        this->convars.push_back(&cvar);
        return button;
    }

    // zeroName: what 0 shows as, if it means something else than 0. range: what it can be set to, if the convar
    // has no range of its own
    CBaseUIElement *addNumber(ConVar &cvar, std::string label, f64 step, int decimals = 0, std::string zeroName = {},
                              std::optional<cv::Range> range = {}) {
        auto *field = new CBaseUINumberField(fmt::format("pt_panel_{}", cvar.getName()));
        const cv::Range limits = range.value_or(cvar.getRange());
        field->setRange(limits.min, limits.max)->setStep(step, step / 10.)->setDecimals(decimals);
        if(!zeroName.empty()) field->setNamedValue(0., std::move(zeroName));
        field->setChangeCallback([&cvar](f64 value) { cvar.setValue(value); });
        this->refreshers.emplace_back([field, &cvar] {
            if(!field->isFocused() && !field->isAdjusting()) field->setValue(cvar.getDouble());
        });
        this->convars.push_back(&cvar);
        return this->addRow(std::move(label), field);
    }

    // the convar is the index of the chosen option
    CBaseUIElement *addChoice(ConVar &cvar, std::string label, std::vector<std::string> options) {
        auto *dropdown =
            new CBaseUIDropdown(this->popups, std::move(options), fmt::format("pt_panel_{}", cvar.getName()));
        dropdown->setChangeCallback([&cvar](int index) { cvar.setValue(index); });
        this->refreshers.emplace_back([dropdown, &cvar] { dropdown->setChosen(cvar.getInt()); });
        this->convars.push_back(&cvar);
        return this->addRow(std::move(label), dropdown);
    }

    void addButtons(std::vector<std::pair<std::string, std::function<void()>>> buttons) {
        auto *row = new CBaseUIBox(Axis::ROW);
        row->setGap(uiStyle().metrics.gap);
        for(auto &[text, action] : buttons) {
            auto *button = new CBaseUIStyledButton(std::move(text));
            button->setClickCallback(std::move(action));
            row->add(button, BoxItem::flex());
        }
        this->section->add(row, BoxItem::fit());
    }

    // a row added before only shows while `shown` says so
    void showWhen(CBaseUIElement *row, std::function<bool()> shown) {
        this->refreshers.emplace_back([row, shown = std::move(shown)] { row->setVisible(shown()); });
    }

    // the convars its controls set
    [[nodiscard]] const std::vector<ConVar *> &getConVars() const { return this->convars; }

    void tick() override {
        for(const auto &refresh : this->refreshers) refresh();
        CBaseUIBox::tick();
    }

   private:
    // a click shows or hides the section under it
    class SectionTitle final : public CBaseUIButton {
        NOCOPY_NOMOVE(SectionTitle)
       public:
        SectionTitle(std::string title, CBaseUIElement &section)
            : CBaseUIButton(0, 0, 0, 0, fmt::format("pt_section_{}", title), std::move(title)), section(section) {
            this->setClickCallback([this] { this->section.setVisible(!this->section.isVisible()); });
        }
        ~SectionTitle() override = default;

        void draw() override {
            if(!this->isVisible()) return;
            using enum UIStyle::ControlState;
            const UIStyle::ControlState state = controlState(*this);
            const UIStyle &style = uiStyle();
            const McRect &rect = this->getRect();
            g->setColor(state == PRESSED   ? style.palette.accent
                        : state == HOVERED ? style.palette.controlHovered
                                           : style.palette.border);
            g->fillRect(rect);

            const float inset = style.px(style.metrics.fieldPadding);
            const float mark = style.px(style.metrics.markWidth);
            style.drawMark({rect.getX() + inset, rect.getY(), mark, rect.getHeight()},
                           this->section.isVisible() ? UIStyle::Mark::DROPDOWN : UIStyle::Mark::SUBMENU, state);
            style.drawText({rect.getX() + inset + mark, rect.getY(), rect.getWidth() - inset - mark, rect.getHeight()},
                           this->getText(), TEXT_JUSTIFICATION::LEFT, state);
        }

        vec2 getNaturalSize() override {
            const UIStyle &style = uiStyle();
            return {style.px(style.metrics.fieldPadding + style.metrics.markWidth + style.metrics.controlPadding) +
                        style.font()->getStringWidth(this->getText()),
                    style.px(style.metrics.controlHeight)};
        }

       private:
        CBaseUIElement &section;
    };

    CBaseUIElement *addRow(std::string label, CBaseUIElement *control) {
        auto *row = new CBaseUIBox(Axis::ROW);
        row->setGap(uiStyle().metrics.gap);
        row->add(new CBaseUIStyledLabel(std::move(label)), BoxItem::fixed(LABEL_WIDTH))->add(control, BoxItem::flex());
        this->section->add(row, BoxItem::fit());
        return row;
    }

    CBaseUIPopupLayer &popups;
    CBaseUIBox *section{nullptr};  // what's added goes here
    std::vector<std::function<void()>> refreshers;
    std::vector<ConVar *> convars;
};
}  // namespace

// the recent frames, and the readout made from them
struct PresentTest::Stats {
    static constexpr uSz HISTORY{1024};
    static constexpr uSz GROUPS{8};  // profiler groups past these aren't shown (there are 6)
    static constexpr u64 READOUT_INTERVAL_NS{250 * Timing::NS_PER_MS};

    struct Frame {
        f64 interval;                    // seconds since the update before
        std::array<f32, GROUPS> groups;  // seconds of the frame before, by profiler group (see getGroupTimes())
        vec2 cursor;
    };

    struct Row {
        std::string label;
        std::string value;
        std::optional<Color> swatch;
        bool warn{false};
    };

    std::array<Frame, HISTORY> frames{};
    uSz count{0};  // how many of them are recorded
    uSz next{0};
    u64 lastUpdateNS{0};

    std::vector<Row> rows;
    u64 lastReadoutNS{0};
    std::vector<f64> scratch;

    // the frame `age` frames ago, 0 being the latest
    [[nodiscard]] const Frame &ago(uSz age) const { return this->frames[(this->next + HISTORY - 1 - age) % HISTORY]; }

    void record(u64 now) {
        if(this->lastUpdateNS != 0) {
            Frame &frame = this->frames[this->next];
            frame.interval = (f64)(now - this->lastUpdateNS) / (f64)Timing::NS_PER_SECOND;
            std::array<f64, GROUPS> groups{};
            g_profCurrentProfile.getGroupTimes(groups);
            for(uSz i = 0; i < GROUPS; i++) frame.groups[i] = (f32)groups[i];
            frame.cursor = mouse->getPos();
            this->next = (this->next + 1) % HISTORY;
            this->count = Mc::min(this->count + 1, HISTORY);
        }
        this->lastUpdateNS = now;

        if(now - this->lastReadoutNS >= READOUT_INTERVAL_NS) {
            this->lastReadoutNS = now;
            this->describe();
        }
    }

    void describe() {
        this->rows.clear();
        const auto row = [this](std::string label, std::string value, bool warn = false) {
            this->rows.push_back({.label = std::move(label), .value = std::move(value), .swatch = {}, .warn = warn});
        };

        row("renderer", std::string{g->getName()});
        std::string present = fmt::format("vsync {}, frames in flight {}", cv::vsync.getBool() ? "on" : "off",
                                          cv::r_sync_max_frames.getInt());
        if(const ConVar *blockImmediate = blockImmediateConVar()) {
            fmt::format_to(std::back_inserter(present), ", block after present {}",
                           blockImmediate->getBool() ? "on" : "off");
        }
        row("present", std::move(present));

        const Limiter limiter = currentLimiter();
        row("limiter", fmt::format("{} {}{}", limiter.fps->getName(), limiter.fps->getInt(), limiter.when));

        const f64 refresh = env->getDisplayRefreshTime();
        row("display", fmt::format("{:.2f} Hz ({:.2f} ms){}", env->getDisplayRefreshRate(), refresh * 1000.,
                                   env->winFullscreened() ? ", fullscreen" : ""));

        // the engine resolution is what the app lays out for, the renderer has to draw at exactly that size
        const vec2 screen = engine->getScreenSize();
        const vec2 backbuffer = g->getResolution();
        const vec2 window = env->getWindowSize();
        row("size",
            fmt::format("{:g}x{:g}, renderer {:g}x{:g}, window {:g}x{:g}", screen.x, screen.y, backbuffer.x,
                        backbuffer.y, window.x, window.y),
            screen != backbuffer || screen != window);
        row("dpi", fmt::format("{} ({:.2f}x), pixel density {:.2f}", env->getDPI(), env->getDPIScale(),
                               env->getPixelDensity()));

        // the last second
        uSz frames = 0;
        f64 seconds = 0.;
        f64 longest = 0.;
        std::array<uSz, 4> perRefresh{};  // < 0.5, ~1, ~2, 2.5+ refresh periods
        std::array<f64, GROUPS> groups{};
        this->scratch.clear();
        for(; frames < this->count && seconds < 1.; frames++) {
            const Frame &frame = this->ago(frames);
            seconds += frame.interval;
            longest = Mc::max(longest, frame.interval);
            this->scratch.push_back(frame.interval);
            perRefresh[Mc::min((uSz)std::floor(frame.interval / refresh + 0.5), (uSz)3)]++;
            for(uSz i = 0; i < GROUPS; i++) groups[i] += frame.groups[i];
        }
        if(frames == 0) return;

        const f64 mean = seconds / (f64)frames;
        f64 variance = 0.;
        for(const f64 interval : this->scratch) variance += (interval - mean) * (interval - mean);
        const auto p99 = this->scratch.begin() + (std::ptrdiff_t)((f64)(frames - 1) * 0.99);
        Mc::nth_element(this->scratch.begin(), p99, this->scratch.end());

        row("fps", fmt::format("{:.1f}", (f64)frames / seconds));
        row("frame time", fmt::format("avg {:.2f}, p99 {:.2f}, max {:.2f}, sd {:.3f} ms", mean * 1000., *p99 * 1000.,
                                      longest * 1000., std::sqrt(variance / (f64)frames) * 1000.));
        const auto percent = [&](uSz n) { return 100. * (f64)n / (f64)frames; };
        row("refreshes", fmt::format("<1: {:.1f}%, 1: {:.1f}%, 2: {:.1f}%, 3+: {:.1f}%", percent(perRefresh[0]),
                                     percent(perRefresh[1]), percent(perRefresh[2]), percent(perRefresh[3])));

        const int numGroups = Mc::min(g_profCurrentProfile.getNumGroups(), (int)GROUPS);
        for(int i = 1; i <= numGroups; i++) {
            const int id = i % numGroups;  // the root group (what no scope covers) last
            const std::string_view name = g_profCurrentProfile.getGroupName(id);
            this->rows.push_back({.label = std::string{id == 0 ? "Other" : name},
                                  .value = fmt::format("{:.3f} ms", groups[id] / (f64)frames * 1000.),
                                  .swatch = groupColor(name),
                                  .warn = false});
        }
    }
};

PresentTest::PresentTest() : m_stats(std::make_unique<Stats>()) {
    Console::execConfigFile(CONFIG);
    g_profCurrentProfile.start();
    pt_report.setCallback(SA::MakeDelegate<&PresentTest::report>(this));

    UIStyle &style = uiStyle();
    style.setScale(env->getDPIScale());

    // the panel: scene settings and load on the left, presentation and pacing on the right
    m_ui = std::make_unique<CBaseUIContainer>(0.f, 0.f, 0.f, 0.f, "pt_ui");
    auto *popups = new CBaseUIPopupLayer("pt_popups");
    m_popups = popups;

    auto *scene = new ConVarForm(*popups);
    scene->addSection("Scene");
    scene->addChoice(pt_scene, "Show", {SCENE_NAMES.begin(), SCENE_NAMES.end()});
    const auto moving = [] {
        return (Scene)pt_scene.getInt() == Scene::TEARING || (Scene)pt_scene.getInt() == Scene::MOTION;
    };
    const auto tearing = [] { return (Scene)pt_scene.getInt() == Scene::TEARING; };
    scene->showWhen(scene->addNumber(pt_speed, "Speed (px/s)", 60.), moving);
    scene->showWhen(scene->addNumber(pt_step, "Step (px/frame)", 1., 1, "by time"), moving);
    scene->showWhen(scene->addNumber(pt_bars, "Bars", 1.), tearing);
    scene->showWhen(scene->addNumber(pt_bar_width, "Bar width (px)", 1.), tearing);
    scene->addSection("Load");
    scene->addNumber(pt_cpu_load, "CPU (ms/frame)", 0.5, 2, "none");
    scene->addNumber(pt_gpu_load, "GPU (quads)", 10., 0, "none");
    scene->addSection("Readout");
    scene->addToggle(pt_hud, "Show readout");
    scene->addNumber(pt_graph_ms, "Graph top (ms)", 1., 1, "auto");
    // in the units the os sizes windows in (points on macOS), the readout has the pixels
    scene->addSection("Window size");
    const auto resize = [](f32 width, f32 height) {
        return [width, height] {
            if(env->winFullscreened()) return;
            env->setWindowSize((int)(width * env->getPixelDensity()), (int)(height * env->getPixelDensity()));
            env->centerWindow();
        };
    };
    scene->addButtons({{"960x540", resize(960, 540)}, {"1280x720", resize(1280, 720)}});
    scene->addButtons({{"1600x900", resize(1600, 900)}, {"1920x1080", resize(1920, 1080)}});

    auto *present = new ConVarForm(*popups);
    present->addSection("Presentation");
    present->addToggle(cv::vsync, "VSync");
    present->addNumber(cv::r_sync_max_frames, "Frames in flight", 1., 0, {}, cv::Range{1., env->usingGL() ? 8. : 3.});
    if(ConVar *blockImmediate = blockImmediateConVar()) {
        present->addToggle(*blockImmediate, "Block right after present");
    }
    if(env->usingGL() || env->usingDX11()) present->addToggle(cv::r_sync_enabled, "Limit frames in flight");
    present->addToggle(cv::fullscreen, "Fullscreen");
    present->addToggle(cv::fullscreen_windowed_borderless, "Borderless fullscreen");
    present->addToggle(pt_soft_cursor, "Software cursor");
    present->addSection("Frame limiter");
    constexpr cv::Range FPS{0., std::numeric_limits<f64>::infinity()};
    present->addNumber(cv::fps_max, "FPS limit", 10., 0, "unlimited", FPS);
    present->addNumber(cv::fps_max_background, "Unfocused FPS", 10., 0, "unlimited", FPS);
    present->addToggle(cv::fps_limiter_nobusywait, "No busy-wait (1 ms sleeps)");
    present->addToggle(cv::fps_max_yield, "Yield every frame");
    present->addToggle(cv::fps_unlimited_yield, "Yield while unlimited");
    if constexpr(Env::cfg(OS::WINDOWS)) present->addToggle(cv::alt_sleep, "NtDelayExecution sleeps (alt_sleep)");

    for(const ConVarForm *form : {scene, present}) {
        m_saved.insert(m_saved.end(), form->getConVars().begin(), form->getConVars().end());
    }

    auto *columns = new CBaseUIBox(CBaseUIBox::Axis::ROW);
    columns->setGap(style.metrics.padding * 2.f);
    columns->add(scene, BoxItem::fixed(COLUMN_WIDTH, BoxItem::Align::START))
        ->add(present, BoxItem::fixed(COLUMN_WIDTH, BoxItem::Align::START));
    auto *reset = new ResetButton("Reset settings", "pt_reset");
    reset->setClickCallback([this] {
        for(ConVar *var : m_saved) var->clearValue(CvarEditor::CLIENT);
    });

    auto *panel = new CBaseUIBox(CBaseUIBox::Axis::COLUMN, "pt_panel");
    panel->setPadding(style.metrics.padding)->setGap(style.metrics.gap);
    panel->add(columns, BoxItem::fit())->add(reset, BoxItem::fit(BoxItem::Align::END));
    m_panel = panel;

    // top right, as large as it is: it grows and shrinks with its sections
    auto *dock = new CBaseUIBox(CBaseUIBox::Axis::COLUMN, "pt_dock");
    dock->add(panel, BoxItem::fit(BoxItem::Align::END));
    m_dock = dock;

    m_ui->addBaseUIElement(dock);
    m_ui->addBaseUIElement(popups);  // last, over the panel
    this->layoutUI();

    m_cursor = resourceManager->loadImage("default/cursor@2x.png", "PT_CURSOR", true);

    // 1:1 patterns (64x64 each): 1px checkerboard, 2px checkerboard, 1px columns, 1px rows
    m_patterns = resourceManager->createImage(256, 64);
    for(i32 y = 0; y < 64; y++) {
        for(i32 x = 0; x < 256; x++) {
            const i32 tx = x % 64;
            bool on = false;
            switch(x / 64) {
                case 0:
                    on = (tx + y) % 2 == 0;
                    break;
                case 1:
                    on = (tx / 2 + y / 2) % 2 == 0;
                    break;
                case 2:
                    on = tx % 2 == 0;
                    break;
                default:
                    on = y % 2 == 0;
                    break;
            }
            m_patterns->setPixel(x, y, on ? Colors::WHITE : Colors::BLACK);
        }
    }
    m_patterns->loadAsync();
    m_patterns->load();
    m_patterns->setFilterMode(TextureFilterMode::NONE);

    debugLog("PresentTest: {} at {:g}x{:g}, {:.2f} Hz", g->getName(), engine->getScreenSize().x,
             engine->getScreenSize().y, env->getDisplayRefreshRate());
}

PresentTest::~PresentTest() {
    this->saveConfig();
    pt_report.removeAllCallbacks();
    g_profCurrentProfile.stop();
    mouse->setAppCursorHidden(false);
    resourceManager->destroyResource(m_cursor);
    resourceManager->destroyResource(m_patterns);
    uiStyle().setScale(1.f);
}

bool PresentTest::isInGameplay() const { return true; }

void PresentTest::update() {
    m_stats->record(Timing::getTicksNS());

    if(const f64 ms = pt_cpu_load.getDouble(); ms > 0.) {
        const u64 until = Timing::getTicksNS() + (u64)(ms * (f64)Timing::NS_PER_MS);
        while(Timing::getTicksNS() < until) {
        }
    }

    mouse->setAppCursorHidden(pt_soft_cursor.getBool());
    m_panel->setVisible(pt_panel.getBool());
    m_ui->tick();
    CBaseUIEventCtx c;
    c.beginHitGroup();
    m_ui->updateInput(c);
    CBaseUIDispatch::dispatchEvents(c, CBaseUIDispatch::Root::APP);
    CBaseUIDispatch::offerTextTarget(CBaseUIDispatch::locateFocus(m_ui.get()));
}

void PresentTest::draw() {
    switch((Scene)pt_scene.getInt()) {
        case Scene::TEARING:
            this->drawTearing();
            break;
        case Scene::MOTION:
            this->drawMotion();
            break;
        case Scene::LATENCY:
            this->drawLatency();
            break;
        case Scene::PIXELS:
        case Scene::COUNT:
            this->drawPixels();
            break;
    }
    this->drawGPULoad();

    if(pt_hud.getBool()) this->drawHUD();
    if(m_panel->isVisible()) uiStyle().drawPanel(m_panel->getRect());
    m_ui->draw();

    // the os cursor still shows where it's needed (the console, outside the window)
    if(pt_soft_cursor.getBool() && !env->isCursorVisible() && m_cursor->isReady()) {
        const f32 scale = 48.f * env->getDPIScale() / (f32)m_cursor->getWidth();
        g->setColor(Colors::WHITE);
        g->pushTransform();
        {
            g->scale(scale, scale);
            g->translate(mouse->getPos());
            g->drawImage(m_cursor);
        }
        g->popTransform();
    }
}

void PresentTest::drawTearing() {
    const vec2 screen = engine->getScreenSize();
    g->setColor(Colors::BLACK);
    g->fillRectf(0.f, 0.f, screen.x, screen.y);

    // bars a tear cuts show a sideways step
    const int bars = pt_bars.getInt();
    const f32 spacing = screen.x / (f32)bars;
    const f32 offset = (f32)std::fmod(travel(1.), (f64)spacing);
    g->setColor(Colors::WHITE);
    for(int i = -1; i < bars; i++) {
        g->fillRectf(offset + (f32)i * spacing, 0.f, pt_bar_width.getFloat(), screen.y);
    }

    // a strip that changes colour every frame: every colour boundary in it is a tear
    constexpr std::array STRIP{rgb(0xff3030), rgb(0x30ff30), rgb(0x3060ff),
                               rgb(0xffff30), rgb(0x30ffff), rgb(0xff30ff)};
    g->setColor(STRIP[engine->getFrameCount() % STRIP.size()]);
    g->fillRectf(0.f, 0.f, std::round(48.f * env->getDPIScale()), screen.y);
}

void PresentTest::drawMotion() {
    const vec2 screen = engine->getScreenSize();
    const f32 scale = env->getDPIScale();
    McFont *font = engine->getDefaultFont();
    g->setColor(rgb(0x181818));
    g->fillRectf(0.f, 0.f, screen.x, screen.y);

    // lanes at a quarter, half, once and twice the speed. a stationary stripe pattern behind them is something for the
    // eye to compare against while it follows them
    constexpr std::array MULTIPLIERS{0.25, 0.5, 1., 2.};
    const f32 laneHeight = screen.y / (f32)(MULTIPLIERS.size() + 1);
    const f32 stripe = std::round(64.f * scale);
    auto vao = VertexArrayObject::temp(DrawPrimitive::TRIANGLES);
    for(uSz lane = 0; lane < MULTIPLIERS.size(); lane++) {
        const f32 top = std::round(laneHeight * (0.5f + (f32)lane));
        const f32 height = std::round(laneHeight * 0.8f);
        for(int i = 0; (f32)i * stripe < screen.x; i += 2) {
            addRect(*vao, (f32)i * stripe, top, stripe, height, rgb(0x262626));
        }

        const f32 size = std::round(height * 0.6f);
        const f32 x = (f32)std::fmod(travel(MULTIPLIERS[lane]), (f64)(screen.x + size)) - size;
        addRect(*vao, x, top + (height - size) / 2.f, size, size, rgb(0xe0e0e0));
    }
    g->setColor(Colors::WHITE);
    g->drawVAO(vao.get());

    const f64 hz = env->getDisplayRefreshRate();
    for(uSz lane = 0; lane < MULTIPLIERS.size(); lane++) {
        const f32 top = std::round(laneHeight * (0.5f + (f32)lane));
        std::string label;
        if(const f64 step = pt_step.getDouble() * MULTIPLIERS[lane]; step > 0.) {
            label = fmt::format("{:.2f} px/frame", step);
        } else {
            const f64 speed = pt_speed.getDouble() * MULTIPLIERS[lane];
            label = fmt::format("{:.0f} px/s, {:.2f} px per refresh", speed, speed / hz);
        }
        drawText(font, label, (screen.x - font->getStringWidth(label)) / 2.f, top - font->getHeight() * 1.6f,
                 rgb(0xa0a0a0));
    }
}

void PresentTest::drawLatency() {
    const vec2 screen = engine->getScreenSize();
    const f32 scale = env->getDPIScale();
    McFont *font = engine->getDefaultFont();
    g->setColor(rgb(0x101418));
    g->fillRectf(0.f, 0.f, screen.x, screen.y);

    auto vao = VertexArrayObject::temp(DrawPrimitive::TRIANGLES);

    // where the cursor was in the last frames: the gaps are how far it moves per frame
    const uSz trail = Mc::min(m_stats->count, (uSz)48);
    const f32 dot = std::round(4.f * scale);
    for(uSz age = trail; age-- > 1;) {
        const vec2 pos = m_stats->ago(age).cursor;
        const auto alpha = (u8)(200 - age * 4);
        addRect(*vao, pos.x - dot / 2.f, pos.y - dot / 2.f, dot, dot, argb(alpha, 0x40, 0xa0, 0xff));
    }

    // a crosshair where the app saw the cursor this frame: while moving, the os cursor runs ahead of it by however much
    // later this frame reaches the screen than the cursor does
    const vec2 cursor = mouse->getPos();
    const f32 line = Mc::max(1.f, std::round(scale));
    addRect(*vao, 0.f, std::round(cursor.y), screen.x, line, rgb(0xff4040));
    addRect(*vao, std::round(cursor.x), 0.f, line, screen.y, rgb(0xff4040));

    // a square that lights up while Space or a mouse button is held, for timing it with a camera or photodiode
    const f32 size = std::round(Mc::min(screen.x, screen.y) * 0.25f);
    const McRect flash{screen.x - size - 24.f * scale, screen.y - size - 24.f * scale, size, size};
    const bool overPanel = m_panel->isVisible() && m_panel->getRect().contains(cursor);
    const bool lit = m_flash || (!overPanel && mouse->getHeldButtons() != MouseButtonFlags::MF_NONE);
    addRect(*vao, flash.getX(), flash.getY(), size, size, lit ? Colors::WHITE : rgb(0x202830));

    g->setColor(Colors::WHITE);
    g->drawVAO(vao.get());

    if(env->isCursorVisible()) {
        drawText(font, "the os cursor leads the red crosshair by the input-to-screen time of a frame", 24.f * scale,
                 screen.y - font->getHeight() * 3.f, rgb(0xa0a0a0));
    }
    constexpr std::string_view FLASH_HINT{"hold Space or a mouse button to light the square"};
    drawText(font, FLASH_HINT, flash.getX() + size - font->getStringWidth(FLASH_HINT),
             flash.getY() - font->getHeight() * 1.8f, rgb(0xa0a0a0));
}

void PresentTest::drawPixels() {
    const vec2 screen = engine->getScreenSize();
    const f32 scale = env->getDPIScale();
    McFont *font = engine->getDefaultFont();
    const f32 w = screen.x, h = screen.y;
    g->setColor(rgb(0x202020));
    g->fillRectf(0.f, 0.f, w, h);

    auto vao = VertexArrayObject::temp(DrawPrimitive::TRIANGLES);

    // rulers: a tick every 10 px, longer ones every 50 and 100
    for(int x = 0; (f32)x < w; x += 10) {
        const f32 length = x % 100 == 0 ? 16.f : x % 50 == 0 ? 10.f : 5.f;
        addRect(*vao, (f32)x, 1.f, 1.f, length, rgb(0x909090));
    }
    for(int y = 0; (f32)y < h; y += 10) {
        const f32 length = y % 100 == 0 ? 16.f : y % 50 == 0 ? 10.f : 5.f;
        addRect(*vao, 1.f, (f32)y, length, 1.f, rgb(0x909090));
    }

    // a circle in a square: anything but a round circle touching all four sides is a stretched image
    const vec2 center{std::round(w / 2.f), std::round(h / 2.f)};
    const f32 radius = std::round(Mc::min(w, h) * 0.3f);
    const f32 ring = std::round(3.f * scale);
    constexpr int SEGMENTS = 256;
    for(int i = 0; i < SEGMENTS; i++) {
        const auto a0 = (f32)(i * 2. * PI / SEGMENTS), a1 = (f32)((i + 1) * 2. * PI / SEGMENTS);
        const vec2 p0 = center + vec2{std::cos(a0), std::sin(a0)} * radius;
        const vec2 p1 = center + vec2{std::cos(a1), std::sin(a1)} * (radius - ring);
        const vec2 p2 = center + vec2{std::cos(a1), std::sin(a1)} * radius;
        const vec2 p3 = center + vec2{std::cos(a0), std::sin(a0)} * (radius - ring);
        for(const vec2 p : {p0, p2, p1, p0, p1, p3}) {
            vao->addVertex(p);
            vao->addColor(rgb(0x40c0ff));
        }
    }
    const f32 left = center.x - radius, top = center.y - radius, side = radius * 2.f;
    addRect(*vao, left, top, side, 1.f, rgb(0x707070));
    addRect(*vao, left, top + side - 1.f, side, 1.f, rgb(0x707070));
    addRect(*vao, left, top, 1.f, side, rgb(0x707070));
    addRect(*vao, left + side - 1.f, top, 1.f, side, rgb(0x707070));

    // 96 px at the dpi scale, an inch at the dpi the os reports
    const f32 inch = std::round(96.f * scale);
    addRect(*vao, 24.f * scale, h - inch - 24.f * scale, inch, inch, rgb(0x406040));

    // the outermost pixels on every side: a missing or doubled line means the viewport isn't the drawable
    addRect(*vao, 0.f, 0.f, w, 1.f, rgb(0xff3030));
    addRect(*vao, 0.f, h - 1.f, w, 1.f, rgb(0x30ff30));
    addRect(*vao, 0.f, 0.f, 1.f, h, rgb(0x3080ff));
    addRect(*vao, w - 1.f, 0.f, 1.f, h, rgb(0xffff30));

    g->setColor(Colors::WHITE);
    g->drawVAO(vao.get());

    // a label every 100 px, or every 200 or more where they wouldn't fit
    const int labelStep = 100 * (int)std::ceil((font->getStringWidth("0000") + 12.f) / 100.f);
    for(int x = labelStep; (f32)x < w; x += labelStep) {
        drawText(font, fmt::format("{}", x), (f32)x + 3.f, 18.f, rgb(0x909090));
    }
    for(int y = labelStep; (f32)y < h; y += labelStep) {
        drawText(font, fmt::format("{}", y), 20.f, (f32)y - font->getHeight() / 2.f, rgb(0x909090));
    }

    // drawn 1:1 on whole pixels, any blur or moire means the frame gets scaled on its way to the screen
    const vec2 patterns{center.x - 128.f, center.y - 32.f};
    g->setColor(Colors::WHITE);
    g->pushTransform();
    {
        g->translate(patterns);
        g->drawImage(m_patterns, AnchorPoint::TOP_LEFT);
    }
    g->popTransform();
    f32 y = top + side + std::round(8.f * scale);
    for(const std::string_view line : {"1 px / 2 px checkers, 1 px columns / rows: these blur if the frame is scaled"sv,
                                       "edges: red top, green bottom, blue left, yellow right"sv}) {
        drawText(font, line, center.x - font->getStringWidth(line) / 2.f, y, rgb(0xa0a0a0));
        y += std::round(font->getHeight() * 1.6f);
    }
    drawText(font, fmt::format("{:g} px (96 x dpi scale)", inch), 24.f * scale,
             h - inch - 24.f * scale - font->getHeight() * 1.8f, rgb(0xa0a0a0));
}

void PresentTest::drawGPULoad() {
    const int quads = pt_gpu_load.getInt();
    if(quads <= 0) return;

    // black added to the screen changes nothing but still has to be blended over every pixel
    const vec2 screen = engine->getScreenSize();
    auto vao = VertexArrayObject::temp(DrawPrimitive::TRIANGLES);
    vao->reserve((uSz)quads * 6);
    for(int i = 0; i < quads; i++) addRect(*vao, 0.f, 0.f, screen.x, screen.y, Colors::BLACK);
    g->setBlendMode(DrawBlendMode::ADDITIVE);
    g->setColor(Colors::BLACK);
    g->drawVAO(vao.get());
    g->setBlendMode(DrawBlendMode::ALPHA);
}

void PresentTest::drawHUD() {
    const f32 scale = env->getDPIScale();
    McFont *font = engine->getDefaultFont();
    const f32 lineHeight = std::round(font->getHeight() * 1.6f);
    const f32 margin = std::round(12.f * scale);
    const f32 swatch = std::round(font->getHeight());
    const f32 swatchGap = std::round(6.f * scale);

    // live, unlike the readout below them (the frame counter is for cameras)
    const Stats &stats = *m_stats;
    const std::array<Stats::Row, 2> live{{
        {.label = "scene", .value = std::string{SCENE_NAMES[pt_scene.getInt()]}, .swatch = {}, .warn = false},
        {.label = "frame", .value = fmt::format("{}", engine->getFrameCount()), .swatch = {}, .warn = false},
    }};
    f32 labelWidth = 0.f;
    for(const auto &rows : {std::span<const Stats::Row>{live}, std::span<const Stats::Row>{stats.rows}}) {
        for(const Stats::Row &row : rows) {
            labelWidth = Mc::max(labelWidth, font->getStringWidth(row.label) + (row.swatch ? swatch + swatchGap : 0.f));
        }
    }
    const f32 valueX = margin + labelWidth + std::round(12.f * scale);

    // one bar per frame, its profiler groups stacked
    const f32 width = std::round(HUD_WIDTH * scale);
    const f32 barWidth = Mc::max(1.f, std::round(2.f * scale));
    const f32 graphWidth = width - 2.f * margin;
    const f32 graphHeight = std::round(160.f * scale);
    const f32 graphX = margin;
    const f32 graphY = margin + lineHeight * (f32)(1 + live.size() + stats.rows.size()) + margin;
    const f64 refresh = env->getDisplayRefreshTime();
    const f64 range = pt_graph_ms.getDouble() > 0. ? pt_graph_ms.getDouble() / 1000. : 2. * refresh;

    g->setColor(argb(0xc0, 0, 0, 0));
    g->fillRectf(0.f, 0.f, width, graphY + graphHeight + lineHeight + margin);

    auto vao = VertexArrayObject::temp(DrawPrimitive::TRIANGLES);
    addRect(*vao, graphX, graphY, graphWidth, graphHeight, argb(0x60, 0x30, 0x30, 0x30));

    const int numGroups = Mc::min(g_profCurrentProfile.getNumGroups(), (int)Stats::GROUPS);
    std::array<Color, Stats::GROUPS> colors{};
    for(int id = 0; id < numGroups; id++) colors[id] = groupColor(g_profCurrentProfile.getGroupName(id));

    const uSz bars = Mc::min((uSz)(graphWidth / barWidth), stats.count);
    for(uSz age = 0; age < bars; age++) {
        const Stats::Frame &frame = stats.ago(age);
        const f32 x = graphX + graphWidth - (f32)(age + 1) * barWidth;
        f32 y = graphY + graphHeight;
        for(int i = 1; i <= numGroups; i++) {
            const int id = i % numGroups;
            const f32 height = Mc::min((f32)(frame.groups[id] / range) * graphHeight, y - graphY);
            if(height <= 0.f) continue;
            addRect(*vao, x, y - height, barWidth, height, colors[id]);
            y -= height;
        }
        // went past the top
        if(frame.interval > range) addRect(*vao, x, graphY, barWidth, 3.f * scale, Colors::WHITE);
    }

    // a refresh period, and the frame time the limiter aims for
    const auto mark = [&](f64 seconds, Color color) {
        if(seconds <= 0. || seconds >= range) return;
        addRect(*vao, graphX, std::round(graphY + graphHeight - (f32)(seconds / range) * graphHeight), graphWidth,
                Mc::max(1.f, std::round(scale)), color);
    };
    mark(refresh, argb(0xc0, 0x40, 0xff, 0x40));
    if(const int target = currentLimiter().fps->getInt(); target > 0) mark(1. / target, argb(0xc0, 0x40, 0xc0, 0xff));

    g->setColor(Colors::WHITE);
    g->drawVAO(vao.get());

    drawText(font, "[1-4] scene   [Tab] settings   [H] readout   [P] log", margin, margin, rgb(0x9090a0));
    f32 y = margin + lineHeight;
    for(const auto &rows : {std::span<const Stats::Row>{live}, std::span<const Stats::Row>{stats.rows}}) {
        for(const Stats::Row &row : rows) {
            f32 x = margin;
            if(row.swatch) {
                g->setColor(*row.swatch);
                g->fillRectf(x, y + (lineHeight - swatch) / 2.f - 1.f, swatch, swatch);
                x += swatch + swatchGap;
            }
            drawText(font, row.label, x, y, rgb(0x9090a0));
            drawText(font, row.value, valueX, y, row.warn ? rgb(0xff5050) : rgb(0xe8e8f0));
            y += lineHeight;
        }
    }
    drawText(font,
             fmt::format("{:.1f} ms   green: refresh period   blue: frame limiter   white: off the top", range * 1000.),
             graphX, graphY + graphHeight + std::round(4.f * scale), rgb(0x9090a0));
}

void PresentTest::layoutUI() {
    const vec2 screen = engine->getScreenSize();
    m_ui->setSize(screen);
    m_dock->setSize(screen);
    m_popups->setSize(screen);
}

void PresentTest::saveConfig() const {
    const std::string path = fmt::format("{}/{}.cfg", Mc::Paths::cfg(), CONFIG);

    // what the panel doesn't set this time stays (another renderer's convars, comments, other commands)
    std::string config;
    std::string previous;
    if(File file(path); file.canRead()) previous = file.readToString();
    for(std::string_view line : SString::split(previous, '\n')) {
        SString::trim_inplace(line);
        const std::string_view name = line.substr(0, line.find(' '));
        if(line.empty() || Mc::ranges::any_of(m_saved, [&](const ConVar *var) { return var->getName() == name; })) {
            continue;
        }
        config.append(line).push_back('\n');
    }
    for(const ConVar *var : m_saved) {
        if(!var->isClientDefault()) config.append(fmt::format("{} {}\n", var->getName(), var->getClientString()));
    }

    File::createDirectoryRecursive(Mc::Paths::cfg());
    if(File file(path, File::MODE::WRITE); !file.canWrite() || !file.writeLine(config, false) || !file.commit()) {
        debugLog("PresentTest: couldn't write {}", path);
    }
}

void PresentTest::report() {
    m_stats->describe();
    logRaw("[PresentTest] {:<12} {}", "scene", SCENE_NAMES[pt_scene.getInt()]);
    for(const Stats::Row &row : m_stats->rows) logRaw("[PresentTest] {:<12} {}", row.label, row.value);
}

void PresentTest::onKeyDown(KeyboardEvent &e) {
    m_ui->onKeyDown(e);
    // something is typed into
    if(e.isConsumed() || CBaseUIDispatch::getFocus() != nullptr) return;

    switch(e.getScanCode()) {
        case KEY_1:
        case KEY_2:
        case KEY_3:
        case KEY_4:
            pt_scene.setValue(e.getScanCode() - KEY_1);
            break;
        case KEY_TAB:
            pt_panel.setValue(!pt_panel.getBool());
            break;
        case KEY_H:
            pt_hud.setValue(!pt_hud.getBool());
            break;
        case KEY_P:
            this->report();
            break;
        case KEY_SPACE:
            m_flash = true;
            break;
        default:
            return;
    }
    e.consume();
}

void PresentTest::onKeyUp(KeyboardEvent &e) {
    m_ui->onKeyUp(e);
    if(e.getScanCode() == KEY_SPACE) m_flash = false;
}

void PresentTest::onResolutionChanged(vec2 newResolution) {
    debugLog("PresentTest: resolution {:g}x{:g}, renderer {:g}x{:g}, window {:g}x{:g}", newResolution.x,
             newResolution.y, g->getResolution().x, g->getResolution().y, env->getWindowSize().x,
             env->getWindowSize().y);
    this->layoutUI();
}

void PresentTest::onDPIChanged() {
    debugLog("PresentTest: dpi {} ({:.2f}x), pixel density {:.2f}", env->getDPI(), env->getDPIScale(),
             env->getPixelDensity());
    uiStyle().setScale(env->getDPIScale());
    // the default font is the panel and readout font, at the dpi it had when the engine started
    if(McFont *font = engine->getDefaultFont(); font->getDPI() != env->getDPI()) {
        font->setDPI(env->getDPI());
        resourceManager->reloadResource(font);
    }
}

}  // namespace Mc::Tests
