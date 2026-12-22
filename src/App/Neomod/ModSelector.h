#pragma once
// Copyright (c) 2015, PG, All rights reserved.
#include "AnimationHandler.h"
#include "noinclude.h"
#include "ModFlags.h"
#include "UIScreen.h"
#include "UniquePtr.h"
#include "Span.h"

#include <array>

class SongBrowser;

class CBaseUIElement;
class CBaseUIContainer;
class CBaseUIScrollView;
class CBaseUIButton;
class CBaseUILabel;
class CBaseUISlider;
class CBaseUICheckbox;

class UIModSelectorModButton;
class UIButton;

class ConVar;

class ModSelector final : public UIScreen {
    NOCOPY_NOMOVE(ModSelector)
   public:
    ModSelector();
    ~ModSelector() override;

    void draw() override;
    void tick() override;
    void updateInput(CBaseUIEventCtx &c) override;

    void onKeyDown(KeyboardEvent &key) override;
    void onResolutionChange(vec2 newResolution) override;

    CBaseUIContainer *setVisible(bool visible) override;

    void enableAuto();
    void toggleAuto();
    void resetModsUserInitiated();
    void resetMods();
    void useCurrentMods();
    [[nodiscard]] LegacyFlags getModFlags() const;

    // every convar that something in here sets (mod buttons, override sliders and their locks, experimental mods)
    [[nodiscard]] std::vector<ConVar *> getModConVars() const;

    [[nodiscard]] bool isInCompactMode() const;
    [[nodiscard]] bool isCSOverrideSliderActive() const;
    bool isMouseInside() override;

    void updateButtons(bool initial = false);
    void updateExperimentalButtons();
    void updateOverrideSliderLabels();
    void updateScoreMultiplierLabelText();
    void updateLayout();
    void updateExperimentalLayout();

    void close(bool force);

    [[nodiscard]] Mc::span<CBaseUIElement *const> getAllChildren() const override;

   private:
    enum class OvrSliderType : u8 { CS, AR, OD, HP, SPEED };

    // in a room whose mods are only the legacy ones (the server doesn't take more), there is nothing but the mod grid
    [[nodiscard]] bool showsGridOnly() const;
    // (one the player can change: the experimental mods stay in view while one is on)
    [[nodiscard]] bool isExperimentalModEnabled() const;

    struct OVERRIDE_SLIDER {
        CBaseUICheckbox *lock;
        CBaseUIButton *desc;
        CBaseUISlider *slider;
        CBaseUILabel *label;
        ConVar *cvar;
        ConVar *lockCvar;
        OvrSliderType type;
    };

    struct EXPERIMENTAL_MOD {
        CBaseUIElement *element{nullptr};
        ConVar *cvar{nullptr};
    };

    const OVERRIDE_SLIDER addOverrideSlider(OvrSliderType typeEnum, const std::string &text,
                                            const std::string &labelText, ConVar *cvar, float min, float max,
                                            const std::string &tooltipText = {}, ConVar *lockCvar = nullptr);
    void onOverrideSliderChange(CBaseUISlider *slider);
    void onOverrideSliderLockChange(CBaseUICheckbox *checkbox);
    std::string getOverrideSliderLabelText(const OVERRIDE_SLIDER &s, bool active) const;

    void addExperimentalLabel(const std::string &text);
    void addExperimentalCheckbox(const std::string &text, const std::string &tooltipText, ConVar *cvar = nullptr);
    void onCheckboxChange(CBaseUICheckbox *checkbox);

    UIButton *addActionButton(const std::string &text);

   private:
    AnimFloat fAnimation;
    AnimFloat fExperimentalAnimation;
    bool bScheduledHide{false};
    bool bExperimentalVisible{false};
    Mc::unique_ptr<CBaseUIContainer> overrideSliderContainer;
    Mc::unique_ptr<CBaseUIScrollView> experimentalContainer;
    // vElements + the two manual containers above; rebuilt on each getAllChildren() call (not for per-frame use)
    mutable std::vector<CBaseUIElement *> allChildren;

    bool bWaitForCSChangeFinished{false};
    bool bWaitForSpeedChangeFinished{false};
    bool bWaitForHPChangeFinished{false};

    // override sliders
    std::vector<OVERRIDE_SLIDER> overrideSliders;
    bool bShowOverrideSliderALTHint{true};

    // mod grid buttons
    static constexpr int GRID_WIDTH{5};
    static constexpr int GRID_HEIGHT{3};

    std::array<UIModSelectorModButton *, GRID_WIDTH * GRID_HEIGHT> modButtons{};

   public:
    // clang-format off
    static inline ivec2 EZ_POS{0,0}, NF_POS{1,0}, HT_POS{2,0};
    static inline ivec2 HR_POS{0,1}, SDPF_POS{1,1}, DT_POS{2,1}, HD_POS{3,1}, FL_POS{4,1};
    static inline ivec2 RX_POS{0,2}, AP_POS{1,2}, SO_POS{2,2}, AUTO_POS{3,2}, SV2_POS{4,2};
    // clang-format on

   private:
    // experimental mods
    std::vector<EXPERIMENTAL_MOD> experimentalMods;

    // score multiplier info label
    CBaseUILabel *scoreMultiplierLabel;

    // action buttons
    std::vector<UIButton *> actionButtons;
    UIButton *resetModsButton;
    UIButton *closeButton;

    // should not be public
   public:
    [[nodiscard]] inline UIModSelectorModButton *getGridButton(ivec2 pos) const {
        if(likely((pos.x >= 0 && pos.y >= 0) && pos.x <= GRID_WIDTH && pos.y <= GRID_HEIGHT)) {
            const int index = pos.x * GRID_HEIGHT + pos.y;
            return this->modButtons[index];
        } else {
            return nullptr;
        }
    }
    CBaseUILabel *nonSubmittableWarning;

    CBaseUISlider *CSSlider;
    CBaseUISlider *ARSlider;
    CBaseUISlider *ODSlider;
    CBaseUISlider *HPSlider;
    CBaseUISlider *speedSlider{nullptr};
};
