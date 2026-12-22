// Copyright (c) 2026, WH, All rights reserved.
#pragma once
#include "Registration.h"
#include "UIScreen.h"
#include "Vectors_fwd.h"
#include "noinclude.h"
#include "UniquePtr.h"

#include <vector>

class ConVar;
class Image;

// scenes for looking at how frames reach the screen (tearing, motion, input latency, pixel scaling), a readout of the
// frame times split by profiler group, and a panel for the convars that pace and present frames. the scene settings
// are pt_* convars, so scripts can drive it too (pt_report logs the readout)
class PresentTestScreen final : public UIScreen {
    NOCOPY_NOMOVE(PresentTestScreen)
   public:
    PresentTestScreen();
    ~PresentTestScreen() override;

    CBaseUIContainer *setVisible(bool visible) override;
    void draw() override;
    void tick() override;
    void onKeyDown(KeyboardEvent &e) override;
    void onKeyUp(KeyboardEvent &e) override;
    void onResolutionChange(vec2 newResolution) override;
    [[nodiscard]] bool usesOSCursor() const override;

    // shows it, which goes back to the screen shown before when it's left
    void enter();
    // resets the scene settings and the ones only its panel sets (the options reset the others)
    void resetSettings();

   private:
    struct Stats;

    void drawTearing();
    void drawMotion();
    void drawLatency();
    void drawPixels();
    void drawGPULoad();
    void drawHUD();

    void report();
    void onBack();

    Mc::unique_ptr<Stats> m_stats;    // while shown
    CBaseUIElement *m_dock{nullptr};  // places the panel
    CBaseUIElement *m_panel{nullptr};
    CBaseUIElement *m_popups{nullptr};
    std::vector<ConVar *> m_settings;  // what resetSettings() resets
    Image *m_patterns{nullptr};        // 1:1 pixel patterns for the pixel scene, while shown
    UIScreen *m_returnTo{nullptr};     // where Back goes (the main menu without one)
    Mc::Registration m_music;          // holds the game music track while shown
    bool m_resumeMusic{false};         // ...which played (or was loading to) when it was taken
    bool m_flash{false};               // Space is held (latency scene)
};
