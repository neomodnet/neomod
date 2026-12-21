#pragma once
// Copyright (c) 2016, PG, All rights reserved.
#include "AnimationHandler.h"
#include "CBaseUIButton.h"

struct Skin;
class SkinImage;
class ModSelector;
class ConVar;

class UIModSelectorModButton final : public CBaseUIButton {
    NOCOPY_NOMOVE(UIModSelectorModButton);

   public:
    UIModSelectorModButton(ModSelector *osuModSelector, float xPos, float yPos, float xSize, float ySize,
                           std::string name);
    ~UIModSelectorModButton() override = default;

    using SkinImageGetter = SA::delegate<const SkinImage *(const Skin *)>;

    void draw() override;
    void updateInput(CBaseUIEventCtx &c) override;
    void onClicked(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override;

    void resetState();

    void setState(int state);
    void setState(unsigned int state, bool initialState, ConVar *cvar, std::string_view tooltipText,
                  SkinImageGetter skinImageGetter);
    void setBaseScale(float xScale, float yScale);
    void setAvailable(bool available) { this->bAvailable = available; }

    [[nodiscard]] inline int getState() const { return this->iState; }
    [[nodiscard]] inline bool isOn() const { return this->bOn; }
    void onFocusStolen() override;

   private:
    friend class ModSelector;  // just for setOn()
    void setOn(bool on, bool silent = false, bool write_cvars = true);

    [[nodiscard]] const SkinImage *getActiveSkinImage() const;
    ModSelector *osuModSelector;

    bool bOn{false};
    bool bAvailable{true};
    int iState{0};
    float fEnabledScaleMultiplier{1.25f};
    float fEnabledRotationDeg{6.0f};
    vec2 vBaseScale{1.f, 1.f};

    struct STATE {
        ConVar *cvar{nullptr};
        std::vector<std::string> tooltipTextLines;
        SkinImageGetter skinImageGetFunc{nullptr};
    };
    std::vector<STATE> states;

    AnimFloat fScaleX{1.f}, fScaleY{1.f};
    AnimFloat fRot;
    SkinImageGetter currentSkinImageGetFunc{nullptr};

    bool bFocusStolenDelay{false};
};
