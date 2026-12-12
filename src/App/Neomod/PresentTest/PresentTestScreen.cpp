// Copyright (c) 2026, WH, All rights reserved.
#include "PresentTestScreen.h"
#include "PresentTestUtils.h"

#include "Algorithms.h"
#include "CBaseUIBox.h"
#include "CBaseUIButton.h"
#include "CBaseUIContainer.h"
#include "CBaseUIDispatch.h"
#include "CBaseUIDropdown.h"
#include "CBaseUINumberField.h"
#include "CBaseUIPopupLayer.h"
#include "CBaseUIStyledButton.h"
#include "CBaseUIStyledLabel.h"
#include "ConVar.h"
#include "ConVarHandler.h"
#include "ContainerRanges.h"
#include "Engine.h"
#include "Environment.h"
#include "Font.h"
#include "Graphics.h"
#include "Image.h"
#include "KeyBindings.h"
#include "KeyboardEvent.h"
#include "Logging.h"
#include "MakeDelegateWrapper.h"
#include "Mouse.h"
#include "MusicTrack.h"
#include "Osu.h"
#include "OsuConVars.h"
#include "OsuKeyBinds.h"
#include "Profiler.h"
#include "ResourceManager.h"
#include "Skin.h"
#include "SoundEngine.h"
#include "Timing.h"
#include "UI.h"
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

namespace {
enum class Scene : u8 { TEARING, MOTION, LATENCY, PIXELS, COUNT };
constexpr std::array<std::string_view, (uSz)Scene::COUNT> SCENE_NAMES{"Tearing", "Motion", "Latency", "Pixel grid"};
}  // namespace
namespace cv {
namespace {
ConVar pt_scene("pt_scene", 0, CLIENT, "0 = tearing, 1 = motion, 2 = input latency, 3 = pixel grid",
                Range{0., (f64)Scene::COUNT - 1.});
ConVar pt_speed("pt_speed", 1200.f, CLIENT, "how fast the tearing bars and the motion scene move (px/s)",
                Range{0., 20000.});
ConVar pt_step("pt_step", 0.f, CLIENT, "move this many px every frame instead of by time (0 = by time, at pt_speed)",
               Range{0., 1000.});
ConVar pt_bars("pt_bars", 3, CLIENT, "how many bars the tearing scene scrolls", Range{1., 64.});
ConVar pt_bar_width("pt_bar_width", 24.f, CLIENT, "the width of the tearing bars (px)", Range{1., 2000.});
ConVar pt_cpu_load("pt_cpu_load", 0.f, CLIENT, "busy-wait this many ms in every update", Range{0., 100.});
ConVar pt_gpu_load("pt_gpu_load", 0, CLIENT, "draw this many invisible quads over the whole screen every frame",
                   Range{0., 10000.});
ConVar pt_game_cursor("pt_game_cursor", false, CLIENT,
                      "show the game cursor instead of the os cursor (drawn in the frame, unless cursor_hardware)");
ConVar pt_hud("pt_hud", true, CLIENT, "show the frame time readout and graph");
ConVar pt_platform("pt_platform", true, CLIENT,
                   "ask the os and the driver how frames reach the screen (present mode, swapchain and display "
                   "statistics) for the readout");
ConVar pt_panel("pt_panel", true, CLIENT | NOSAVE, "show the settings panel");
ConVar pt_graph_ms("pt_graph_ms", 0.f, CLIENT,
                   "the frame time graph shows up to this many ms (0 = two refresh periods)", Range{0., 1000.});
ConVar pt_report("pt_report", CLIENT | NOLOAD | NOSAVE);  // logs the readout
}  // namespace
}  // namespace cv

namespace {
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
// Osu::isInGameplay()), and when it applies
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
    if(const f64 step = cv::pt_step.getDouble(); step > 0.) return (f64)engine->getFrameCount() * step * multiplier;
    return engine->getTime() * cv::pt_speed.getDouble() * multiplier;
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

using Rating = PresentTestUtils::Rating;

Color ratingColor(Rating rating) {
    switch(rating) {
        case Rating::GOOD:
            return rgb(0x60e080);
        case Rating::FAIR:
            return rgb(0xf0c040);
        case Rating::BAD:
            return rgb(0xff5050);
        case Rating::NONE:
            break;
    }
    return rgb(0xe8e8f0);
}

// how the style draws `element` (see UIStyle::ControlState)
UIStyle::ControlState controlState(CBaseUIElement &element) {
    using enum UIStyle::ControlState;
    return !element.isEnabled()                            ? DISABLED
           : element.isActive() && element.isMouseInside() ? PRESSED
           : element.isMouseInside()                       ? HOVERED
                                                           : NORMAL;
}

// red, since it undoes every change to its settings, from any session before too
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
struct PresentTestScreen::Stats {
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
        Rating rating{Rating::NONE};
    };

    // the time a profiler group took per frame, in the colour the graph shows it in
    struct Group {
        std::string name;
        std::string time;
        Color color;
    };

    std::array<Frame, HISTORY> frames{};
    uSz count{0};  // how many of them are recorded
    uSz next{0};
    u64 lastUpdateNS{0};

    std::vector<Row> rows;
    std::vector<Group> legend;
    u64 lastReadoutNS{0};
    std::vector<f64> scratch;
    std::optional<PresentTestUtils> platform;  // what the os and the driver tell, while pt_platform asks them

    // the frame `age` frames ago, 0 being the latest
    [[nodiscard]] const Frame &ago(uSz age) const { return this->frames[(this->next + HISTORY - 1 - age) % HISTORY]; }

    void record(u64 now) {
        if(cv::pt_platform.getBool() != this->platform.has_value()) {
            if(this->platform) {
                this->platform.reset();
            } else {
                this->platform.emplace();
            }
        }
        if(this->platform) this->platform->onFrame();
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
        this->legend.clear();
        const auto row = [this](std::string label, std::string value, Rating rating = Rating::NONE) {
            this->rows.push_back({.label = std::move(label), .value = std::move(value), .rating = rating});
        };

        row("renderer", fmt::format("{}, {}", g->getName(), g->getModel()));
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

        // the engine resolution is what the app lays out for, the renderer has to draw at exactly that size. a game
        // resolution other than the renderer one (letterboxing) is drawn into a buffer that gets scaled to it
        const vec2 screen = engine->getScreenSize();
        const vec2 backbuffer = g->getResolution();
        const vec2 window = env->getWindowSize();
        const vec2 game = osu->getVirtScreenSize();
        std::string size = fmt::format("{:g}x{:g}, renderer {:g}x{:g}, window {:g}x{:g}", screen.x, screen.y,
                                       backbuffer.x, backbuffer.y, window.x, window.y);
        if(game != backbuffer) fmt::format_to(std::back_inserter(size), ", game {:g}x{:g} (scaled)", game.x, game.y);
        row("size", std::move(size),
            screen != backbuffer || screen != window || game != backbuffer ? Rating::BAD : Rating::NONE);
        row("dpi", fmt::format("{} ({:.2f}x), pixel density {:.2f}", env->getDPI(), env->getDPIScale(),
                               env->getPixelDensity()));
        if(this->platform) this->platform->describe(row);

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
            this->legend.push_back({.name = std::string{id == 0 ? "Other" : name},
                                    .time = fmt::format("{:.3f} ms", groups[id] / (f64)frames * 1000.),
                                    .color = groupColor(name)});
        }
    }
};

PresentTestScreen::PresentTestScreen() {
    cv::pt_report.setCallback(SA::MakeDelegate<&PresentTestScreen::report>(this));

    const UIStyle &style = uiStyle();

    // the panel: scene settings and load on the left, presentation and pacing on the right
    auto *popups = new CBaseUIPopupLayer("pt_popups");
    m_popups = popups;

    auto *scene = new ConVarForm(*popups);
    scene->addSection("Scene");
    scene->addChoice(cv::pt_scene, "Show", {SCENE_NAMES.begin(), SCENE_NAMES.end()});
    const auto moving = [] {
        return (Scene)cv::pt_scene.getInt() == Scene::TEARING || (Scene)cv::pt_scene.getInt() == Scene::MOTION;
    };
    const auto tearing = [] { return (Scene)cv::pt_scene.getInt() == Scene::TEARING; };
    scene->showWhen(scene->addNumber(cv::pt_speed, "Speed (px/s)", 60.), moving);
    scene->showWhen(scene->addNumber(cv::pt_step, "Step (px/frame)", 1., 1, "by time"), moving);
    scene->showWhen(scene->addNumber(cv::pt_bars, "Bars", 1.), tearing);
    scene->showWhen(scene->addNumber(cv::pt_bar_width, "Bar width (px)", 1.), tearing);
    scene->addSection("Load");
    scene->addNumber(cv::pt_cpu_load, "CPU (ms/frame)", 0.5, 2, "none");
    scene->addNumber(cv::pt_gpu_load, "GPU (quads)", 10., 0, "none");
    scene->addSection("Readout");
    scene->addToggle(cv::pt_hud, "Show readout");
    scene->addToggle(cv::pt_platform, "Platform details");
    scene->addNumber(cv::pt_graph_ms, "Graph top (ms)", 1., 1, "auto");
    // in the units the os sizes windows in (points on macOS), the readout has the pixels
    scene->addSection("Window size");
    const auto resize = [](f32 width, f32 height) {
        return [width, height] {
            if(env->winFullscreened()) return;
            cv::windowed_resolution.setValue(
                fmt::format("{}x{}", (int)(width * env->getPixelDensity()), (int)(height * env->getPixelDensity())));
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
    present->addToggle(cv::pt_game_cursor, "Game cursor");
    present->addSection("Frame limiter");
    constexpr cv::Range FPS{0., std::numeric_limits<f64>::infinity()};
    present->addNumber(cv::fps_max, "FPS limit", 10., 0, "unlimited", FPS);
    present->addNumber(cv::fps_max_background, "Unfocused FPS", 10., 0, "unlimited", FPS);
    present->addToggle(cv::fps_limiter_nobusywait, "No busy-wait (1 ms sleeps)");
    present->addToggle(cv::fps_max_yield, "Yield every frame");
    present->addToggle(cv::fps_unlimited_yield, "Yield while unlimited");
    if constexpr(Env::cfg(OS::WINDOWS)) present->addToggle(cv::alt_sleep, "NtDelayExecution sleeps (alt_sleep)");

    // the options have these, with their own reset
    const std::array<const ConVar *, 4> inOptions{&cv::vsync, &cv::r_sync_max_frames, &cv::fps_max, &cv::fullscreen};
    for(const ConVarForm *form : {scene, present}) {
        for(ConVar *cvar : form->getConVars()) {
            if(!Mc::ranges::contains(inOptions, cvar)) m_settings.push_back(cvar);
        }
    }

    auto *columns = new CBaseUIBox(CBaseUIBox::Axis::ROW);
    columns->setGap(style.metrics.padding * 2.f);
    columns->add(scene, BoxItem::fixed(COLUMN_WIDTH, BoxItem::Align::START))
        ->add(present, BoxItem::fixed(COLUMN_WIDTH, BoxItem::Align::START));
    auto *reset = new ResetButton("Reset settings", "pt_reset");
    reset->setClickCallback([this] { this->resetSettings(); });

    auto *panel = new CBaseUIBox(CBaseUIBox::Axis::COLUMN, "pt_panel");
    panel->setPadding(style.metrics.padding)->setGap(style.metrics.gap);
    panel->add(columns, BoxItem::fit())->add(reset, BoxItem::fit(BoxItem::Align::END));
    m_panel = panel;

    // top right, as large as it is: it grows and shrinks with its sections
    auto *dock = new CBaseUIBox(CBaseUIBox::Axis::COLUMN, "pt_dock");
    dock->add(panel, BoxItem::fit(BoxItem::Align::END));
    m_dock = dock;

    this->addBaseUIElement(dock);
    this->addBaseUIElement(popups);  // last, over the panel
    this->onResolutionChange(osu->getVirtScreenSize());
}

PresentTestScreen::~PresentTestScreen() {
    cv::pt_report.removeAllCallbacks();
    // shown until the game closed
    if(m_stats) {
        g_profCurrentProfile.stop();
        resourceManager->destroyResource(m_patterns);
    }
}

CBaseUIContainer *PresentTestScreen::setVisible(bool visible) {
    MusicTrack *music = osu->getMusicTrack();
    if(visible && !this->isVisible()) {
        osu->setShouldPauseBGThreads(true);

        // the game music waits while it's shown, and nothing starts it or changes its selection
        m_music = music->hold();
        m_resumeMusic = music->isPlaying() || music->isLoading();
        music->pause();

        m_stats = std::make_unique<Stats>();
        g_profCurrentProfile.start();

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

        debugLog("{} at {:g}x{:g}, {:.2f} Hz", g->getName(), this->getSize().x, this->getSize().y,
                 env->getDisplayRefreshRate());
    } else if(!visible && this->isVisible()) {
        g_profCurrentProfile.stop();
        m_stats.reset();
        resourceManager->destroyResource(m_patterns);
        m_patterns = nullptr;
        m_flash = false;

        // and plays on once it's left if it played, unless for a play
        m_music.reset();
        if(std::exchange(m_resumeMusic, false) && !osu->isInPlayMode()) music->play();
        if(!osu->isInPlayMode()) osu->setShouldPauseBGThreads(false);
    }
    UIScreen::setVisible(visible);
    return this;
}

bool PresentTestScreen::usesOSCursor() const { return !cv::pt_game_cursor.getBool(); }

void PresentTestScreen::enter() {
    if(UIScreen *active = ui->getActiveScreen(); active != this) m_returnTo = active;
    ui->setScreen(this);
}

void PresentTestScreen::resetSettings() {
    for(ConVar *cvar : m_settings) cvar->clearValue(CvarEditor::CLIENT);
}

void PresentTestScreen::onBack() {
    soundEngine->play(osu->getSkin()->s_menu_back);
    ui->setScreen(m_returnTo ? m_returnTo : ui->getMainMenuBase());
}

void PresentTestScreen::tick() {
    if(this->isVisible()) {
        m_stats->record(Timing::getTicksNS());

        if(const f64 ms = cv::pt_cpu_load.getDouble(); ms > 0.) {
            const u64 until = Timing::getTicksNS() + (u64)(ms * (f64)Timing::NS_PER_MS);
            while(Timing::getTicksNS() < until) {
            }
        }

        m_panel->setVisible(cv::pt_panel.getBool());
    }
    UIScreen::tick();
}

void PresentTestScreen::draw() {
    if(!this->isVisible()) return;

    switch((Scene)cv::pt_scene.getInt()) {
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

    if(cv::pt_hud.getBool()) this->drawHUD();
    if(m_panel->isVisible()) uiStyle().drawPanel(m_panel->getRect());
    UIScreen::draw();
}

void PresentTestScreen::drawTearing() {
    const vec2 screen = this->getSize();
    g->setColor(Colors::BLACK);
    g->fillRectf(0.f, 0.f, screen.x, screen.y);

    // bars a tear cuts show a sideways step
    const int bars = cv::pt_bars.getInt();
    const f32 spacing = screen.x / (f32)bars;
    const f32 offset = (f32)std::fmod(travel(1.), (f64)spacing);
    g->setColor(Colors::WHITE);
    for(int i = -1; i < bars; i++) {
        g->fillRectf(offset + (f32)i * spacing, 0.f, cv::pt_bar_width.getFloat(), screen.y);
    }

    // a strip that changes colour every frame: every colour boundary in it is a tear
    constexpr std::array STRIP{rgb(0xff3030), rgb(0x30ff30), rgb(0x3060ff),
                               rgb(0xffff30), rgb(0x30ffff), rgb(0xff30ff)};
    g->setColor(STRIP[engine->getFrameCount() % STRIP.size()]);
    g->fillRectf(0.f, 0.f, std::round(48.f * Osu::getUIScale()), screen.y);
}

void PresentTestScreen::drawMotion() {
    const vec2 screen = this->getSize();
    const f32 scale = Osu::getUIScale();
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
        if(const f64 step = cv::pt_step.getDouble() * MULTIPLIERS[lane]; step > 0.) {
            label = fmt::format("{:.2f} px/frame", step);
        } else {
            const f64 speed = cv::pt_speed.getDouble() * MULTIPLIERS[lane];
            label = fmt::format("{:.0f} px/s, {:.2f} px per refresh", speed, speed / hz);
        }
        drawText(font, label, (screen.x - font->getStringWidth(label)) / 2.f, top - font->getHeight() * 1.6f,
                 rgb(0xa0a0a0));
    }
}

void PresentTestScreen::drawLatency() {
    const vec2 screen = this->getSize();
    const f32 scale = Osu::getUIScale();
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

void PresentTestScreen::drawPixels() {
    const vec2 screen = this->getSize();
    const f32 scale = Osu::getUIScale();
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
    const f32 inch = std::round(96.f * env->getDPIScale());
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

void PresentTestScreen::drawGPULoad() {
    const int quads = cv::pt_gpu_load.getInt();
    if(quads <= 0) return;

    // black added to the screen changes nothing but still has to be blended over every pixel
    const vec2 screen = this->getSize();
    auto vao = VertexArrayObject::temp(DrawPrimitive::TRIANGLES);
    vao->reserve((uSz)quads * 6);
    for(int i = 0; i < quads; i++) addRect(*vao, 0.f, 0.f, screen.x, screen.y, Colors::BLACK);
    g->setBlendMode(DrawBlendMode::ADDITIVE);
    g->setColor(Colors::BLACK);
    g->drawVAO(vao.get());
    g->setBlendMode(DrawBlendMode::ALPHA);
}

void PresentTestScreen::drawHUD() {
    const f32 scale = Osu::getUIScale();
    McFont *font = engine->getDefaultFont();
    const f32 lineHeight = std::round(font->getHeight() * 1.6f);
    const f32 margin = std::round(12.f * scale);
    const f32 gap = std::round(12.f * scale);
    const f32 swatch = std::round(font->getHeight());
    const f32 swatchGap = std::round(6.f * scale);

    // live, unlike the readout below them (the frame counter is for cameras)
    const Stats &stats = *m_stats;
    const std::array<Stats::Row, 2> live{{
        {.label = "scene", .value = std::string{SCENE_NAMES[cv::pt_scene.getInt()]}, .rating = Rating::NONE},
        {.label = "frame", .value = fmt::format("{}", engine->getFrameCount()), .rating = Rating::NONE},
    }};
    f32 labelWidth = 0.f;
    for(const auto &rows : {std::span<const Stats::Row>{live}, std::span<const Stats::Row>{stats.rows}}) {
        for(const Stats::Row &row : rows) labelWidth = Mc::max(labelWidth, font->getStringWidth(row.label));
    }
    const f32 valueX = margin + labelWidth + gap;

    // the legend goes right of the graph
    f32 nameWidth = 0.f;
    f32 timeWidth = 0.f;
    for(const Stats::Group &group : stats.legend) {
        nameWidth = Mc::max(nameWidth, swatch + swatchGap + font->getStringWidth(group.name));
        timeWidth = Mc::max(timeWidth, font->getStringWidth(group.time));
    }

    // one bar per frame, its profiler groups stacked
    const f32 width = std::round(HUD_WIDTH * scale);
    const f32 barWidth = Mc::max(1.f, std::round(2.f * scale));
    const f32 graphWidth = width - 2.f * margin - (stats.legend.empty() ? 0.f : 2.f * gap + nameWidth + timeWidth);
    const f32 graphHeight = Mc::max(std::round(160.f * scale), lineHeight * (f32)stats.legend.size());
    const f32 graphX = margin;
    const f32 graphY = margin + lineHeight * (f32)(1 + live.size() + stats.rows.size()) + margin;
    const f64 refresh = env->getDisplayRefreshTime();
    const f64 range = cv::pt_graph_ms.getDouble() > 0. ? cv::pt_graph_ms.getDouble() / 1000. : 2. * refresh;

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

    const f32 legendX = graphX + graphWidth + gap;
    for(uSz i = 0; i < stats.legend.size(); i++) {
        addRect(*vao, legendX, graphY + (f32)i * lineHeight + (lineHeight - swatch) / 2.f - 1.f, swatch, swatch,
                stats.legend[i].color);
    }

    g->setColor(Colors::WHITE);
    g->drawVAO(vao.get());

    drawText(font, "[1-4] scene   [Tab] settings   [H] readout   [P] log   [Esc] back", margin, margin, rgb(0x9090a0));
    f32 y = margin + lineHeight;
    for(const auto &rows : {std::span<const Stats::Row>{live}, std::span<const Stats::Row>{stats.rows}}) {
        for(const Stats::Row &row : rows) {
            drawText(font, row.label, margin, y, rgb(0x9090a0));
            drawText(font, row.value, valueX, y, ratingColor(row.rating));
            y += lineHeight;
        }
    }
    y = graphY;
    for(const Stats::Group &group : stats.legend) {
        drawText(font, group.name, legendX + swatch + swatchGap, y, rgb(0x9090a0));
        drawText(font, group.time, legendX + nameWidth + gap, y, rgb(0xe8e8f0));
        y += lineHeight;
    }
    drawText(font,
             fmt::format("{:.1f} ms   green: refresh period   blue: frame limiter   white: off the top", range * 1000.),
             graphX, graphY + graphHeight + std::round(4.f * scale), rgb(0x9090a0));
}

void PresentTestScreen::report() {
    if(!m_stats) {
        logRaw("[PresentTest] not shown");
        return;
    }
    m_stats->describe();
    logRaw("[PresentTest] {:<12} {}", "scene", SCENE_NAMES[cv::pt_scene.getInt()]);
    for(const Stats::Row &row : m_stats->rows) logRaw("[PresentTest] {:<12} {}", row.label, row.value);
    for(const Stats::Group &group : m_stats->legend) logRaw("[PresentTest] {:<12} {}", group.name, group.time);
}

void PresentTestScreen::onKeyDown(KeyboardEvent &e) {
    if(!this->isVisible()) return;
    UIScreen::onKeyDown(e);
    // something is typed into
    if(e.isConsumed() || CBaseUIDispatch::locateFocus(this) != nullptr) return;

    if(e == KEY_ESCAPE || e == binds::GAME_PAUSE) {
        this->onBack();
        e.consume();
        return;
    }

    switch(e.getScanCode()) {
        case KEY_1:
        case KEY_2:
        case KEY_3:
        case KEY_4:
            cv::pt_scene.setValue(e.getScanCode() - KEY_1);
            break;
        case KEY_TAB:
            cv::pt_panel.setValue(!cv::pt_panel.getBool());
            break;
        case KEY_H:
            cv::pt_hud.setValue(!cv::pt_hud.getBool());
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

void PresentTestScreen::onKeyUp(KeyboardEvent &e) {
    UIScreen::onKeyUp(e);
    if(e.getScanCode() == KEY_SPACE) m_flash = false;
}

void PresentTestScreen::onResolutionChange(vec2 newResolution) {
    this->setSize(newResolution);
    m_dock->setSize(newResolution);
    m_popups->setSize(newResolution);
    if(this->isVisible()) {
        debugLog("resolution {:g}x{:g}, renderer {:g}x{:g}, window {:g}x{:g}", newResolution.x, newResolution.y,
                 g->getResolution().x, g->getResolution().y, env->getWindowSize().x, env->getWindowSize().y);
    }
}
