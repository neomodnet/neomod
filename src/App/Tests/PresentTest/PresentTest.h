// Copyright (c) 2026, WH, All rights reserved.
#pragma once
#include "App.h"

#include <memory>
#include <vector>

class CBaseUIContainer;
class ConVar;
class CBaseUIElement;
class Image;

namespace Mc::Tests {

// scenes for looking at how frames reach the screen (tearing, motion, input latency, pixel scaling), a readout of the
// frame times split by profiler group, and a panel for the convars that pace and present frames. the scene settings
// are pt_* convars, so scripts can drive it too (pt_report logs the readout). what the panel sets is kept in
// cfg/presenttest.cfg
class PresentTest : public App {
    NOCOPY_NOMOVE(PresentTest)
   public:
    PresentTest();
    ~PresentTest() override;

    void draw() override;
    void update() override;

    // always: the frame limiter paces like in gameplay (fps_max, precise sleeps)
    [[nodiscard]] bool isInGameplay() const override;

    void onKeyDown(KeyboardEvent &e) override;
    void onKeyUp(KeyboardEvent &e) override;

    void onResolutionChanged(vec2 newResolution) override;
    void onDPIChanged() override;

   private:
    struct Stats;

    void drawTearing();
    void drawMotion();
    void drawLatency();
    void drawPixels();
    void drawGPULoad();
    void drawHUD();

    void layoutUI();
    void saveConfig() const;
    void report();

    std::unique_ptr<Stats> m_stats;
    std::unique_ptr<CBaseUIContainer> m_ui;  // the panel and its popups
    CBaseUIElement *m_dock{nullptr};         // places the panel
    CBaseUIElement *m_panel{nullptr};
    CBaseUIElement *m_popups{nullptr};
    std::vector<ConVar *> m_saved;  // what the panel sets, kept in presenttest.cfg
    Image *m_patterns{nullptr};     // 1:1 pixel patterns for the pixel scene
    Image *m_cursor{nullptr};       // pt_soft_cursor
    bool m_flash{false};            // Space is held (latency scene)
};

}  // namespace Mc::Tests
