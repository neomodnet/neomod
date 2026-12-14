// Copyright (c) 2016, PG & 2025-2026 WH, All rights reserved.
#include "OptionsOverlay.h"
#include "Timing.h"

#include "Accounts.h"
#include "UIDropdownTextbox.h"
#include "ContainerRanges.h"
#include "OsuConVars.h"

#include "UniString.h"
#include "crypto.h"
#include "ConVarHandler.h"
#include "Console.h"
#include "CBaseUICheckbox.h"
#include "CBaseUIContainer.h"
#include "CBaseUIScrollView.h"
#include "CBaseUITextbox.h"
#include "Chat.h"
#include "Database.h"
#include "Engine.h"
#include "Environment.h"
#include "Paths.h"
#include "File.h"
#include "HitObjects.h"
#include "PlayfieldView.h"
#include "HUD.h"
#include "i18n.h"
#include "Font.h"
#include "RenderTarget.h"
#include "KeyBindings.h"
#include "OsuKeyBinds.h"
#include "BeatmapInterface.h"
#include "MainMenu.h"
#include "ModSelector.h"
#include "MusicTrack.h"
#include "Osu.h"
#include "PresentTestScreen.h"
#include "Skin.h"
#include "SongBrowser/SongBrowser.h"
#include "UI.h"
#include "UIButton.h"
#include "UIContextMenu.h"
#include "UISearchOverlay.h"
#include "UISlider.h"
#include "UIBackButton.h"
#include "UILabel.h"

#include "VolNormalization.h"
#include "NetworkHandler.h"
#include "Bancho.h"
#include "Mouse.h"
#include "Keyboard.h"
#include "Icons.h"
#include "Logging.h"
#include "SliderRenderer.h"
#include "VertexArrayObject.h"
#include "AnimationHandler.h"
#include "RichPresence.h"
#include "SettingsImporter.h"
#include "UICheckbox.h"
#include "GameRules.h"
#include "SString.h"
#include "TooltipOverlay.h"
#include "AsyncIOHandler.h"
#include "AsyncPool.h"
#include "Parsing.h"

#include "Graphics.h"
#include "Sound.h"
#include "SoundEngine.h"
#include "Startup.h"

#include "Algorithms.h"

#include <atomic>
#include <utility>

#include <atomic>
#include <utility>

namespace {
using namespace neomod;

class SliderPreviewElement;
class SkinPreviewElement;
class CategoryButton;
class KeyBindButton;
class ResetButton;

enum class ElementType : int8_t {
    SPCR = 0,        // spacer
    SECT = 1,        // section
    SUBSECT = 2,     // sub-section
    LABEL = 3,       // ...
    BTN = 4,         // button
    BINDBTN = 5,     // keybind button
    CBX = 6,         // checkbox
    SLDR = 7,        // slider
    TBX = 8,         // textbox
    SKNPRVW = 9,     // skin preview
    SLDRPRVW = 10,   // slider preview
    CBX_BTN = 11,    // checkbox+button
    CBX_GROUP = 12,  // button that opens a menu of checkboxes
    CHOICE = 13      // button that opens a list of values
};
using enum ElementType;
struct OptionsElement;

struct CheckboxGroupItem {
    std::string label;
    std::string tooltip;
    ConVar *cvar;
};
}  // namespace

struct OptionsOverlayImpl final {
    NOCOPY_NOMOVE(OptionsOverlayImpl)
   public:
    OptionsOverlayImpl() = delete;
    OptionsOverlayImpl(OptionsOverlay *parent);
    ~OptionsOverlayImpl();

    void draw();
    void tick();
    void updateInput(CBaseUIEventCtx &c);
    void onKeyDown(KeyboardEvent &e);
    CBaseUIElement *getTextTarget(CBaseUIElement *focus);
    void onResolutionChange(vec2 newResolution);
    CBaseUIContainer *setVisible(bool visible);

    void save();

    void openAndScrollToSkinSection();
    bool isMouseInside();
    bool isBusy();

    void scheduleLayoutUpdate();
    void onSkinSelectOpened();
    void onOutputDeviceChange();
    void updateOsuFolderTextbox(std::string_view newFolder);
    void askForLoginDetails();
    void setServer(std::string_view server);
    void update_login_button(bool loggedIn = false);
    void updateSkinNameLabel();
    UIContextMenu *getContextMenu();

    void updateLayout();
    void onBack();

   private:
    void onSkinSelectFoldersFinished(const std::vector<std::string> &skinFolders);

    void setVisibleInt(bool visible, bool fromOnBack = false);
    void scheduleSearchUpdate();

    void updateFposuDPI();
    void updateFposuCMper360();
    void updateNotelockSelectLabel();

    // options
    void onLanguageSelect();
    void onLanguageSelected(std::string_view newLanguage, int id = -1);
    void onFullscreenChange(CBaseUICheckbox *checkbox);
    void onDPIScalingChange(CBaseUICheckbox *checkbox);
    void openCurrentSkinFolder();
    void onSkinSelect2(std::string_view skinName, int id = -1);
    void onResolutionSelect();
    void onResolutionSelect2(std::string_view resolution, int id = -1);
    void onOutputDeviceResetUpdate();
    void onOutputDeviceSelect();
    void onOutputDeviceSelect2(std::string_view outputDeviceName, int id = -1);
    void onLogInClicked(MouseButtonFlags buttons);
    void onAccountsClicked();
    void onAccountSelected(std::string_view server, int id);
    void applyServerText();
    void onAccountRemoved(std::string_view server, int id);
    void onNotelockSelect();
    void onNotelockSelect2(std::string_view notelockType, int id = -1);
    void onNotelockSelectResetClicked();
    void onNotelockSelectResetUpdate();

    // a startup setting picked from a list: it takes effect at the next start, unless a launch option overrides it
    struct StartupChoice {
        ConVar *cvar;
        std::vector<Mc::Startup::Choice> choices;
        std::string inEffect;    // the value of what is running
        std::string startValue;  // what the setting was when the game started
        bool switched;
        CBaseUIButton *button;
        CBaseUILabel *label;
    };
    std::vector<StartupChoice> startupChoices;
    size_t openStartupChoice{0};               // the one whose list is open
    OptionsElement *openMenuElement{nullptr};  // the checkbox group or choice whose menu is open
    // adds nothing if there is nothing to pick
    void addStartupChoice(const std::string &text, ConVar *cvar, std::vector<Mc::Startup::Choice> choices,
                          std::string_view inEffect, bool switched);
    void onStartupChoiceSelect(CBaseUIButton *button);
    void onStartupChoiceSelected(std::string_view name, int id);
    void updateStartupChoiceLabels();

    void onCheckboxChange(CBaseUICheckbox *checkbox);
    void onCheckboxChangeWithLayoutUpdate(CBaseUICheckbox *checkbox);
    void onCheckboxGroupSelect(CBaseUIButton *button);
    void onCheckboxGroupToggled(int id, bool checked);
    void updateCheckboxGroupLabel(OptionsElement *group);
    void onChoiceSelect(CBaseUIButton *button);
    void onChoiceSelected(std::string_view name, int id);
    void updateChoiceLabel(OptionsElement *element);
    [[nodiscard]] bool isAnyStatisticDrawn() const;
    void onSliderChange(CBaseUISlider *slider);
    void onSliderChangeOneDecimalPlace(CBaseUISlider *slider);
    void onSliderChangeTwoDecimalPlaces(CBaseUISlider *slider);
    void onSliderChangeOneDecimalPlaceMeters(CBaseUISlider *slider);
    void onSliderChangeInt(CBaseUISlider *slider);
    void onSliderChangeIntMS(CBaseUISlider *slider);
    void onSliderChangeFloatMS(CBaseUISlider *slider);
    void onSliderChangePercent(CBaseUISlider *slider);
    void onFPSSliderChange(CBaseUISlider *slider);

    void onKeyBindingButtonPressed(CBaseUIButton *button);
    void onKeyUnbindButtonPressed(CBaseUIButton *button);
    void onKeyBindingsResetAllPressed(CBaseUIButton *button);
    void onSliderChangeSliderQuality(CBaseUISlider *slider);
    void onSliderChangeLetterboxingOffset(CBaseUISlider *slider);
    void onSliderChangeUIScale(CBaseUISlider *slider);

    void onASIOBufferChange(CBaseUISlider *slider);
    void onWASAPIBufferChange(CBaseUISlider *slider);
    void onWASAPIPeriodChange(CBaseUISlider *slider);
    void onLoudnessNormalizationToggle(CBaseUICheckbox *checkbox);
    void onModChangingToggle(CBaseUICheckbox *checkbox);

    void onHighQualitySlidersCheckboxChange(CBaseUICheckbox *checkbox);
    void onHighQualitySlidersConVarChange(float newValue);

    // categories
    void onCategoryClicked(CategoryButton *button);

    void resetSearch();

    // reset
    void onResetUpdate(ResetButton *button);
    void onResetClicked(ResetButton *button);
    void onResetEverythingClicked(CBaseUIButton *button);

    // server/skin-forced cvar locking
    void applyForcedCvarLocks();
    void pushForcedCvarTooltipIfHovered();

    // categories
    CategoryButton *addCategory(CBaseUIElement *section, char32_t icon);

    // elements
    void addSpacer();
    CBaseUILabel *addSection(const std::string &text);
    CBaseUILabel *addSubSection(const std::string &text, const std::string &searchTags = {});
    CBaseUILabel *addLabel(const std::string &text);
    UIButton *addButton(const std::string &text, ConVar *cvar = nullptr);
    OptionsElement *addButton(const std::string &text, const std::string &labelText, bool withResetButton = false,
                              ConVar *cvar = nullptr);
    OptionsElement *addButtonButton(const std::string &text1, const std::string &text2, ConVar *cvar = nullptr);
    OptionsElement *addButtonButtonLabel(const std::string &text1, const std::string &text2,
                                         const std::string &labelText, bool withResetButton = false,
                                         ConVar *cvar = nullptr);
    KeyBindButton *addKeyBindButton(const std::string &text, OsuKeyBinds::Bind *bind);
    CBaseUICheckbox *addCheckbox(const std::string &text, ConVar *cvar);
    CBaseUICheckbox *addCheckbox(const std::string &text, const std::string &tooltipText = {}, ConVar *cvar = nullptr);
    // a row for related checkboxes: its button opens them in a menu, its label lists the checked ones
    OptionsElement *addCheckboxGroup(const std::string &text, const std::string &tooltipText,
                                     std::vector<CheckboxGroupItem> items);
    // a row for a string convar with a fixed set of values
    void addChoice(const std::string &text, const std::string &tooltipText, ConVar *cvar,
                   std::vector<Mc::Startup::Choice> choices);
    OptionsElement *addButtonCheckbox(const std::string &buttontext, const std::string &cbxtooltip);
    UISlider *addSlider(const std::string &text, float min = 0.0f, float max = 1.0f, ConVar *cvar = nullptr,
                        float label1Width = 0.0f, bool allowOverscale = false, bool allowUnderscale = false);
    CBaseUITextbox *addTextbox(const std::string &text, ConVar *cvar = nullptr);
    template <typename Textbox = CBaseUITextbox>
    Textbox *addTextbox(const std::string &text, const std::string &labelText, ConVar *cvar = nullptr);

    SkinPreviewElement *addSkinPreview();
    SliderPreviewElement *addSliderPreview();

    // vars
    CBaseUIScrollView *categories{nullptr};
    CBaseUIScrollView *options{nullptr};
    UIContextMenu *contextMenu{nullptr};
    UISearchOverlay *search{nullptr};
    CBaseUILabel *spacer{nullptr};
    CategoryButton *fposuCategoryButton{nullptr};
    OptionsElement *statisticsGroup{nullptr};
    std::vector<CategoryButton *> categoryButtons;
    std::vector<std::unique_ptr<OptionsElement>> elemContainers;
    Hash::flat::map<CBaseUIElement *, OptionsElement *> uiToOptElemMap;

    CBaseUICheckbox *fullscreenCheckbox{nullptr};
    CBaseUISlider *backgroundDimSlider{nullptr};
    CBaseUISlider *backgroundBrightnessSlider{nullptr};
    CBaseUISlider *hudSizeSlider{nullptr};
    CBaseUISlider *hudComboScaleSlider{nullptr};
    CBaseUISlider *hudScoreScaleSlider{nullptr};
    CBaseUISlider *hudAccuracyScaleSlider{nullptr};
    CBaseUISlider *hudHiterrorbarScaleSlider{nullptr};
    CBaseUISlider *hudHiterrorbarURScaleSlider{nullptr};
    CBaseUISlider *hudProgressbarScaleSlider{nullptr};
    CBaseUISlider *hudScoreBarScaleSlider{nullptr};
    CBaseUISlider *hudScoreBoardScaleSlider{nullptr};
    CBaseUISlider *hudInputoverlayScaleSlider{nullptr};
    CBaseUISlider *hudInputoverlayTrailSpeedSlider{nullptr};
    CBaseUISlider *hudInputoverlayTrailFadeSlider{nullptr};
    CBaseUISlider *hudInputoverlayTrailOpacitySlider{nullptr};
    CBaseUISlider *playfieldBorderSizeSlider{nullptr};
    CBaseUISlider *statisticsOverlayScaleSlider{nullptr};
    CBaseUISlider *statisticsOverlayXOffsetSlider{nullptr};
    CBaseUISlider *statisticsOverlayYOffsetSlider{nullptr};
    CBaseUISlider *cursorSizeSlider{nullptr};
    CBaseUILabel *skinLabel{nullptr};
    UIButton *skinSelectLocalButton{nullptr};
    CBaseUIButton *languageSelectButton{nullptr};
    CBaseUIButton *resolutionSelectButton{nullptr};
    CBaseUILabel *resolutionLabel{nullptr};
    CBaseUIButton *outputDeviceSelectButton{nullptr};
    CBaseUILabel *outputDeviceLabel{nullptr};
    ResetButton *outputDeviceResetButton{nullptr};
    CBaseUISlider *wasapiBufferSizeSlider{nullptr};
    CBaseUISlider *wasapiPeriodSizeSlider{nullptr};
    CBaseUISlider *asioBufferSizeSlider{nullptr};
    ResetButton *asioBufferSizeResetButton{nullptr};
    ResetButton *wasapiBufferSizeResetButton{nullptr};
    ResetButton *wasapiPeriodSizeResetButton{nullptr};
    CBaseUISlider *sliderQualitySlider{nullptr};
    CBaseUISlider *letterboxingOffsetXSlider{nullptr};
    CBaseUISlider *letterboxingOffsetYSlider{nullptr};
    ResetButton *letterboxingOffsetResetButton{nullptr};
    SliderPreviewElement *sliderPreviewElement{nullptr};
    CBaseUITextbox *dpiTextbox{nullptr};
    CBaseUITextbox *cm360Textbox{nullptr};
    CBaseUIElement *skinSection{nullptr};
    CBaseUISlider *uiScaleSlider{nullptr};
    ResetButton *uiScaleResetButton{nullptr};
    CBaseUIElement *notelockSelectButton{nullptr};
    CBaseUILabel *notelockSelectLabel{nullptr};
    ResetButton *notelockSelectResetButton{nullptr};

    CBaseUIElement *sectionGeneral{nullptr};
    UIDropdownTextbox *serverTextbox{nullptr};
    CBaseUICheckbox *submitScoresCheckbox{nullptr};
    CBaseUITextbox *nameTextbox{nullptr};
    CBaseUITextbox *passwordTextbox{nullptr};
    UIButton *logInButton{nullptr};

    CBaseUITextbox *osuFolderTextbox{nullptr};

    ConVar *waitingKey{nullptr};
    bool bWaitingKeyDisallowsLeftClick{false};

    // custom
    AnimFloat fAnimation;

    float fOsuFolderTextboxInvalidAnim{0.f};
    bool bLetterboxingOffsetUpdateScheduled{false};
    bool bUIScaleChangeScheduled{false};
    bool bUIScaleScrollToSliderScheduled{false};
    bool bDPIScalingScrollToSliderScheduled{false};
    bool bASIOBufferChangeScheduled{false};
    bool bWASAPIBufferChangeScheduled{false};
    bool bWASAPIPeriodChangeScheduled{false};
    std::atomic<bool> bLayoutUpdateScheduled{false};

    int iNumResetAllKeyBindingsPressed{0};
    int iNumResetEverythingPressed{0};

    // non-blocking skin folder enumerator (clicking select skin can lag spike with large folders otherwise)
    Async::Future<std::vector<std::string>> skinFolderEnumHandle;

    // notelock
    std::vector<std::string> notelockTypes;

    bool updating_layout{false};

    [[nodiscard]] bool should_use_oauth_login() const;

    OptionsOverlay *parent;
};

// passthroughs
OptionsOverlay::OptionsOverlay()
    : ScreenBackable(), pImpl(this) {}  // closeOnScreenSwitch is declared in UI.h's screen registry
OptionsOverlay::~OptionsOverlay() = default;

void OptionsOverlay::draw() { return pImpl->draw(); }
void OptionsOverlay::tick() { return pImpl->tick(); }
void OptionsOverlay::updateInput(CBaseUIEventCtx &c) { return pImpl->updateInput(c); }
void OptionsOverlay::onKeyDown(KeyboardEvent &e) { return pImpl->onKeyDown(e); }
CBaseUIElement *OptionsOverlay::getTextTarget(CBaseUIElement *focus) { return pImpl->getTextTarget(focus); }
void OptionsOverlay::onResolutionChange(vec2 newResolution) { return pImpl->onResolutionChange(newResolution); }
CBaseUIContainer *OptionsOverlay::setVisible(bool visible) { return pImpl->setVisible(visible); }
void OptionsOverlay::save() { return pImpl->save(); }
void OptionsOverlay::openAndScrollToSkinSection() { return pImpl->openAndScrollToSkinSection(); }
bool OptionsOverlay::isMouseInside() { return pImpl->isMouseInside(); }
bool OptionsOverlay::isBusy() { return pImpl->isBusy(); }
void OptionsOverlay::scheduleLayoutUpdate() { return pImpl->scheduleLayoutUpdate(); }
void OptionsOverlay::onSkinSelect() { return pImpl->onSkinSelectOpened(); }
void OptionsOverlay::onOutputDeviceChange() { return pImpl->onOutputDeviceChange(); }
void OptionsOverlay::updateOsuFolderTextbox(std::string_view newFolder) {
    return pImpl->updateOsuFolderTextbox(newFolder);
}
void OptionsOverlay::askForLoginDetails() { return pImpl->askForLoginDetails(); }
void OptionsOverlay::setServer(std::string_view server) { return pImpl->setServer(server); }
void OptionsOverlay::update_login_button(bool loggedIn) { return pImpl->update_login_button(loggedIn); }
void OptionsOverlay::updateSkinNameLabel() { return pImpl->updateSkinNameLabel(); }
UIContextMenu *OptionsOverlay::getContextMenu() { return pImpl->getContextMenu(); }
void OptionsOverlay::updateLayout() { return pImpl->updateLayout(); }
void OptionsOverlay::onBack() { return pImpl->onBack(); }

namespace {

struct RenderCondition {
    // allow using either enum equivalence or a custom boolean-returning function/delegate to check if we should render this element
    using RenderConditionFunc = SA::delegate<bool(void)>;

    enum r : uint8_t { NONE, ASIO_ENABLED, WASAPI_ENABLED, SCORE_SUBMISSION_POLICY, PASSWORD_AUTH } rc{NONE};
    RenderConditionFunc shouldrender{};

    RenderCondition() = default;
    RenderCondition(r rc) : rc(rc) {}
    RenderCondition(RenderConditionFunc shouldrender) : shouldrender(std::move(shouldrender)) {}

    ~RenderCondition() = default;
    RenderCondition &operator=(const RenderCondition &) = default;
    RenderCondition &operator=(RenderCondition &&) = default;
    RenderCondition(const RenderCondition &) = default;
    RenderCondition(RenderCondition &&) = default;

    auto operator()() { return this->shouldrender != nullptr ? this->shouldrender() : true; }

    bool operator==(const RenderCondition &other) const { return this->rc != NONE && this->rc == other.rc; };
    bool operator==(r cond) const { return this->rc != NONE && this->rc == cond; };
};

class ResetButton final : public CBaseUIButton {
    NOCOPY_NOMOVE(ResetButton)
   public:
    ResetButton(OptionsElement *elemContainer, float xPos, float yPos, float xSize, float ySize, std::string name,
                std::string text)
        : CBaseUIButton(xPos, yPos, xSize, ySize, std::move(name), std::move(text)), elemContainer(elemContainer) {
        this->fAnim = 1.0f;
    }

    ~ResetButton() override = default;

    bool isAvailable();

    void draw() override {
        if(!this->bVisible || this->fAnim <= 0.0f) return;
        if(!this->isAvailable()) return;

        const int fullColorBlockSize = 4 * Osu::getUIScale();

        Color left = argb((int)(255 * this->fAnim), 255, 233, 50);
        Color middle = argb((int)(255 * this->fAnim), 255, 211, 50);
        Color right{};

        g->fillGradient(this->getPos().x, this->getPos().y, this->getSize().x * 1.25f, this->getSize().y, middle, right,
                        middle, right);
        g->fillGradient(this->getPos().x, this->getPos().y, fullColorBlockSize, this->getSize().y, left, middle, left,
                        middle);
    }

    void updateInput(CBaseUIEventCtx &c) override {
        if(!this->bVisible || !this->bEnabled) return;
        CBaseUIButton::updateInput(c);

        if(this->isMouseInside() && this->isAvailable()) {
            ui->getTooltipOverlay()->begin();
            {
                ui->getTooltipOverlay()->addLine(_("Reset"));
            }
            ui->getTooltipOverlay()->end();
        }
    }

    OptionsElement *elemContainer;

   protected:
    void onClicked(MouseButtonFlags buttons = MouseButtonFlags::MF_LEFT) override {
        if(this->isAvailable()) CBaseUIButton::onClicked(buttons);
    }

    void onEnabled() override {
        CBaseUIButton::onEnabled();
        this->fAnim.set(1.0f, (1.0f - this->fAnim) * 0.15f, anim::QuadOut);
    }

    void onDisabled() override {
        CBaseUIButton::onDisabled();
        this->fAnim.set(0.0f, this->fAnim * 0.15f, anim::QuadOut);
    }

   private:
    AnimFloat fAnim;
};

struct OptionsElement {
    OptionsElement(ElementType type) : type(type) {}

    ConVar *cvar{nullptr};
    std::vector<std::unique_ptr<CBaseUIElement>> baseElems{};

    std::string searchTags;

    RenderCondition render_condition{RenderCondition::NONE};
    std::unique_ptr<ResetButton> resetButton{nullptr};

    std::vector<CheckboxGroupItem> groupItems;  // CBX_GROUP
    std::vector<Mc::Startup::Choice> choices;   // CHOICE

    float label1Width{0.f};
    float relSizeDPI{96.f};

    ElementType type;
    bool allowOverscale{false};
    bool allowUnderscale{false};

    // tracks whether the centralized cvar-lock sweep currently has baseElems forced bEnabled=false
    bool cvarLocked{false};
};

bool ResetButton::isAvailable() {
    if(!this->elemContainer->cvar) return true;
    return this->elemContainer->cvar->getMaster() == CvarEditor::CLIENT;
}

class SkinPreviewElement final : public CBaseUIElement {
   public:
    SkinPreviewElement(float xPos, float yPos, float xSize, float ySize, std::string name)
        : CBaseUIElement(xPos, yPos, xSize, ySize, std::move(name)) {
        this->iMode = 0;
    }

    void draw() override {
        if(!this->bVisible) return;

        // screen pixels from the element's vertical center
        const PlainPlayfieldView view{osu->getSkin(), this->getPos() + vec2(0, this->getSize().y / 2), 1.f,
                                      this->getSize().y * 0.5f};
        const Skin *skin = view.getSkin();

        const float hitcircleDiameter = view.getHitcircleDiameter();
        float scoreScale = 0.5f;

        if(this->iMode == 0) {
            float approachScale = Mc::clamp<float>(1.0f + 1.5f - fmod(engine->getTime() * 3, 3.0f), 0.0f, 2.5f);
            float approachAlpha = Mc::clamp<float>(fmod(engine->getTime() * 3, 3.0f) / 1.5f, 0.0f, 1.0f);
            approachAlpha = -approachAlpha * (approachAlpha - 2.0f);
            approachAlpha = -approachAlpha * (approachAlpha - 2.0f);
            float approachCircleAlpha = approachAlpha;
            approachAlpha = 1.0f;

            const int number = 1;
            const int colorCounter = 42;
            const int colorOffset = 0;
            const float colorRGBMultiplier = 1.0f;
            using enum LiveHitResult;

            Circle::drawCircle(view, vec2(this->getSize().x * (1.0f / 5.0f), 0.0f), number, colorCounter, colorOffset,
                               colorRGBMultiplier, approachScale, approachAlpha, approachAlpha, true, false);
            HitObjectDrawing::drawHitResult(
                view, this->getPos() + vec2(0, this->getSize().y / 2) + vec2(this->getSize().x * (2.0f / 5.0f), 0.0f),
                HIT_100, 0.45f, 0.33f);
            HitObjectDrawing::drawHitResult(
                view, this->getPos() + vec2(0, this->getSize().y / 2) + vec2(this->getSize().x * (3.0f / 5.0f), 0.0f),
                HIT_50, 0.45f, 0.66f);
            HitObjectDrawing::drawHitResult(
                view, this->getPos() + vec2(0, this->getSize().y / 2) + vec2(this->getSize().x * (4.0f / 5.0f), 0.0f),
                HIT_MISS, 0.45f, 1.0f);
            Circle::drawApproachCircle(
                skin, this->getPos() + vec2(0, this->getSize().y / 2) + vec2(this->getSize().x * (1.0f / 5.0f), 0.0f),
                skin->getComboColorForCounter(colorCounter, colorOffset), hitcircleDiameter, approachScale,
                approachCircleAlpha, false, false);
        } else if(this->iMode == 1) {
            const int numNumbers = 6;
            for(int i = 1; i < numNumbers + 1; i++) {
                Circle::drawHitCircleNumber(skin, view.getNumberScale(), view.getHitcircleOverlapScale(),
                                            this->getPos() + vec2(0, this->getSize().y / 2) +
                                                vec2(this->getSize().x * ((float)i / (numNumbers + 1.0f)), 0.0f),
                                            i - 1, 1.0f, 1.0f);
            }
        } else if(this->iMode == 2) {
            const int numNumbers = 6;
            for(int i = 1; i < numNumbers + 1; i++) {
                vec2 pos = this->getPos() + vec2(0, this->getSize().y / 2) +
                           vec2(this->getSize().x * ((float)i / (numNumbers + 1.0f)), 0.0f);

                g->pushTransform();
                g->scale(scoreScale, scoreScale);
                g->translate(pos.x - skin->i_scores[0]->getWidth() * scoreScale, pos.y);
                HUD::drawNumberWithSkinDigits({.number = (u64)(i - 1), .scale = 1.0f, .combo = false});
                g->popTransform();
            }
        }
    }

   protected:
    void onMouseUpInside(MouseButtonFlags /*buttons*/) override {
        this->iMode++;
        this->iMode = this->iMode % 3;
    }

   private:
    int iMode;
};

class SliderPreviewElement final : public CBaseUIElement {
   public:
    SliderPreviewElement(float xPos, float yPos, float xSize, float ySize, std::string name)
        : CBaseUIElement(xPos, yPos, xSize, ySize, std::move(name)) {}

    void draw() override {
        if(!this->bVisible) return;

        // screen pixels from the element's position
        const PlainPlayfieldView view{osu->getSkin(), this->getPos(), 1.f, this->getHitcircleDiameter()};
        const float hitcircleDiameter = view.getHitcircleDiameter();

        const float approachScale = Mc::clamp<float>(1.0f + 1.5f - fmod(engine->getTime() * 3, 3.0f), 0.0f, 2.5f);
        float approachAlpha = Mc::clamp<float>(fmod(engine->getTime() * 3, 3.0f) / 1.5f, 0.0f, 1.0f);

        approachAlpha = -approachAlpha * (approachAlpha - 2.0f);
        approachAlpha = -approachAlpha * (approachAlpha - 2.0f);

        const float approachCircleAlpha = approachAlpha;
        approachAlpha = 1.0f;

        const float length = (this->getSize().x - hitcircleDiameter);
        const int numPoints = length;
        const float pointDist = length / numPoints;

        std::vector<vec2> points;
        for(int i = 0; i < numPoints; i++) {
            int heightAdd = i;
            if(i > numPoints / 2) heightAdd = numPoints - i;

            float heightAddPercent = (float)heightAdd / (float)(numPoints / 2.0f);
            float temp = 1.0f - heightAddPercent;
            temp *= temp;
            heightAddPercent = 1.0f - temp;

            points.emplace_back(hitcircleDiameter / 2 + i * pointDist,
                                this->getSize().y / 2 - hitcircleDiameter / 3 +
                                    heightAddPercent * (this->getSize().y / 2 - hitcircleDiameter / 2));
        }

        if(points.size() > 0) {
            // draw regular circle with animated approach circle beneath slider
            {
                const int number = 2;
                const int colorCounter = 420;
                const int colorOffset = 0;
                const float colorRGBMultiplier = 1.0f;

                Circle::drawCircle(view, points[numPoints / 2], number, colorCounter, colorOffset, colorRGBMultiplier,
                                   approachScale, approachAlpha, approachAlpha, true, false);
                Circle::drawApproachCircle(osu->getSkin(), points[numPoints / 2] + this->getPos(),
                                           osu->getSkin()->getComboColorForCounter(420, 0), hitcircleDiameter,
                                           approachScale, approachCircleAlpha, false, false);
            }

            // draw slider body
            {
                // recursive shared usage of the same RenderTarget is invalid, therefore we block slider rendering while
                // the options menu is animating
                if(this->bDrawSliderHack) {
                    // (lazy generate mesh)
                    if(!this->mesh.vao || length != this->fPrevLength) {
                        this->fPrevLength = length;

                        debugLog("Regenerating options menu slider preview mesh ...");

                        this->mesh =
                            SliderRenderer::generateMesh(osu->getVirtScreenSize(), points, hitcircleDiameter, false);
                    }
                    SliderRenderer::Batch batch{osu->getSliderFrameBuffer()};
                    batch.add(0, {.mesh = &this->mesh,
                                  .translation = this->getPos(),
                                  .hitcircleDiameter = hitcircleDiameter,
                                  .skinSettings = {osu->getSkin()},
                                  .undimmedColor = osu->getSkin()->getComboColorForCounter(420, 0)});
                    batch.draw(0);
                }
            }

            // and slider head/tail circles
            {
                const int number = 1;
                const int colorCounter = 420;
                const int colorOffset = 0;
                const float colorRGBMultiplier = 1.0f;

                Circle::drawSliderStartCircle(view, points[0], number, colorCounter, colorOffset, colorRGBMultiplier);
                Circle::drawSliderEndCircle(view, points.back(), number, colorCounter, colorOffset, colorRGBMultiplier,
                                            1.0f, 1.0f, 0.0f, false, false);

                // about as far from the end as on a 180 BPM map with CS 4 and 1.4x slider velocity
                const int trueEndDist = (int)(hitcircleDiameter * 0.2f);
                Circle::drawSliderTrueEnd(view, points[Mc::max(numPoints - 1 - trueEndDist, 0)], colorCounter,
                                          colorOffset);
            }
        }
    }

    void setDrawSliderHack(bool drawSliderHack) { this->bDrawSliderHack = drawSliderHack; }

   private:
    [[nodiscard]] float getHitcircleDiameter() const { return this->getSize().y * 0.5f; }

    SliderRenderer::Mesh mesh;
    float fPrevLength{0.f};
    bool bDrawSliderHack{true};
};

class OptionsMenuKeyBindLabel final : public CBaseUILabel {
   public:
    OptionsMenuKeyBindLabel(float xPos, float yPos, float xSize, float ySize, std::string name, const std::string &text,
                            OsuKeyBinds::Bind *bind, CBaseUIButton *bindButton)
        : CBaseUILabel(xPos, yPos, xSize, ySize, std::move(name), text) {
        this->bind = bind;
        this->scanCode = -1;
        this->bindButton = bindButton;

        this->textColorBound = rgb(0xffd700);
        this->textColorUnbound = rgb(0xbb0000);
    }

    void tick() override {
        CBaseUILabel::tick();
        if(!this->bVisible) return;

        const SCANCODE newKeyCode = this->bind->get();
        if(this->scanCode == newKeyCode) return;

        this->scanCode = newKeyCode;

        // succ
        std::string labelText;

        // handle bound/unbound
        const bool isUnbound = this->scanCode == 0;
        if(isUnbound) {
            labelText = _("<UNBOUND>");
        } else {
            labelText = env->scanCodeToString(this->scanCode);
            if(labelText.find('?') != std::string::npos) {
                labelText.append(fmt::format("  ({})", newKeyCode));
            }
        }

        this->setTextColor(isUnbound ? this->textColorUnbound : this->textColorBound);

        // update text
        this->setText(labelText);
    }

    void setTextColorBound(Color textColorBound) { this->textColorBound = textColorBound; }
    void setTextColorUnbound(Color textColorUnbound) { this->textColorUnbound = textColorUnbound; }

   protected:
    void onMouseUpInside(MouseButtonFlags buttons) override {
        CBaseUILabel::onMouseUpInside(buttons);
        this->bindButton->click(buttons);
    }

   private:
    OsuKeyBinds::Bind *bind;
    CBaseUIButton *bindButton;

    Color textColorBound;
    Color textColorUnbound;
    SCANCODE scanCode;
};

class KeyBindButton final : public UIButton {
   public:
    KeyBindButton(float xPos, float yPos, float xSize, float ySize, std::string name, std::string text)
        : UIButton(xPos, yPos, xSize, ySize, std::move(name), std::move(text)) {
        this->bDisallowLeftMouseClickBinding = false;
    }

    void setDisallowLeftMouseClickBinding(bool disallowLeftMouseClickBinding) {
        this->bDisallowLeftMouseClickBinding = disallowLeftMouseClickBinding;
    }

    [[nodiscard]] inline bool isLeftMouseClickBindingAllowed() const { return !this->bDisallowLeftMouseClickBinding; }

   private:
    bool bDisallowLeftMouseClickBinding;
};

class CategoryButton final : public CBaseUIButton {
   public:
    CategoryButton(CBaseUIElement *section, float xPos, float yPos, float xSize, float ySize, std::string name,
                   std::string text)
        : CBaseUIButton(xPos, yPos, xSize, ySize, std::move(name), std::move(text)) {
        this->section = section;
        this->bActiveCategory = false;
        this->setTextJustification(TEXT_JUSTIFICATION::CENTERED);
        this->setDrawShadow(false);
    }

    void setActiveCategory(bool activeCategory) { this->bActiveCategory = activeCategory; }

    [[nodiscard]] inline CBaseUIElement *getSection() const { return this->section; }
    [[nodiscard]] inline bool isActiveCategory() const { return this->bActiveCategory; }

   private:
    CBaseUIElement *section;
    bool bActiveCategory;
};

// for writing the state of a widget to its convar: while something else decides the convar's value (a skin, the
// server, a multiplayer room), its widgets only get to show that value, which must not become the client's own.
// returns whether the convar is what the widget says now
template <typename T>
bool setFromWidget(ConVar *cvar, const T &value) {
    return cvar->getMaster() == CvarEditor::CLIENT && cvar->setValue(value) == CvarSetResult::APPLIED;
}

// a tooltip that says what decides the value of a forced convar
void pushForcedCvarTooltip(const ConVar *cvar) {
    auto *ttoverlay = ui->getTooltipOverlay();
    ttoverlay->begin();
    switch(cvar->getMaster()) {
        case CvarEditor::SERVER:
            ttoverlay->addLine(cvar->isLocked() ? _("This setting is locked in multiplayer rooms.")
                                                : _("This setting is forced by the server."));
            break;
        case CvarEditor::SKIN:
            ttoverlay->addLine(_("This setting is forced by the current skin."));
            ttoverlay->addLine(
                tformat("(turn off \"{}\" in the skin options to change it)", _("Let skins change settings")));
            break;
        case CvarEditor::CONTEXT:
            ttoverlay->addLine(_("This setting is overridden for the current beatmap."));
            ttoverlay->addLine(_("(change it in the beatmap settings at the bottom of the screen)"));
            break;
        case CvarEditor::CLIENT:
            break;
    }
    ttoverlay->end();
}

}  // namespace

OptionsOverlayImpl::OptionsOverlayImpl(OptionsOverlay *parent) : parent(parent) {
    parent->backable = true;
    this->elemContainers.reserve(1024);

    // convar callbacks
    cv::skin_use_skin_hitsounds.setCallback([]() -> void { osu->reloadSkin(); });

    cv::options_slider_quality.setCallback([](float newValue) -> void {
        // wrapper callback
        float value = std::lerp(1.0f, 2.5f, 1.0f - newValue);
        cv::slider_curve_points_separation.setValue(value);
    });

    cv::options_high_quality_sliders.setCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onHighQualitySlidersConVarChange>(this));

    this->notelockTypes = {_("None"), _("McOsu"), _("osu!stable (default)"), _("osu!lazer 2020")};

    parent->setPos(-1, 0);

    this->options = new CBaseUIScrollView(0, -1, 0, 0, "options_contents");
    this->options->setDrawFrame(true);
    this->options->setDrawBackground(true);
    this->options->setBackgroundColor(rgba(0x000000, 0xdd));
    this->options->setHorizontalScrolling(false);
    parent->addBaseUIElement(this->options);

    this->categories = new CBaseUIScrollView(0, -1, 0, 0, "options_categories");
    this->categories->setDrawFrame(true);
    this->categories->setDrawBackground(true);
    this->categories->setBackgroundColor(Colors::BLACK);
    this->categories->setHorizontalScrolling(false);
    this->categories->setVerticalScrolling(true);
    this->categories->setScrollResistance(30);  // since all categories are always visible anyway
    parent->addBaseUIElement(this->categories);

    this->contextMenu = new UIContextMenu(50, 50, 150, 0, "options_contextmenu", this->options);
    this->contextMenu->setBackgroundColor(argb(200, 36, 36, 48));
    this->contextMenu->setFrameColor(argb(240, 240, 240, 255));

    this->search = new UISearchOverlay(0, 0, 0, 0, "options_search");
    this->search->setOffsetRight(20);
    this->search->setChangeCallback([this] { this->scheduleSearchUpdate(); });
    parent->addBaseUIElement(this->search);

    this->spacer = new CBaseUILabel(0, 0, 1, 40, "", "");
    this->spacer->setDrawBackground(false);
    this->spacer->setDrawFrame(false);

    //**************************************************************************************************************************//

    this->sectionGeneral = this->addSection(_("General"));

    const size_t online_server_begin = this->elemContainers.size();
    this->addSubSection(_("Online server"));

    // Only renders if server submission policy is unknown
    {
        this->addLabel(tformat("If the server admins don't explicitly allow {},", PACKAGE_NAME))
            ->setTextColor(rgb(0x666666));
        this->elemContainers.back()->render_condition = RenderCondition::SCORE_SUBMISSION_POLICY;
        this->addLabel(_("you might get banned!"))->setTextColor(rgb(0x666666));
        this->elemContainers.back()->render_condition = RenderCondition::SCORE_SUBMISSION_POLICY;
        this->addLabel("");
        this->elemContainers.back()->render_condition = RenderCondition::SCORE_SUBMISSION_POLICY;
    }

    this->serverTextbox =
        this->addTextbox<UIDropdownTextbox>(cv::mp_server.getString(), _("Server address:"), &cv::mp_server);
    this->serverTextbox->setName("options_server_box");
    this->serverTextbox->setDropdownCallback(SA::MakeDelegate<&OptionsOverlayImpl::onAccountsClicked>(this));

    // Only renders if server submission policy is unknown
    {
        this->submitScoresCheckbox = this->addCheckbox(_("Submit scores"), &cv::submit_scores);
        this->elemContainers.back()->render_condition = RenderCondition::SCORE_SUBMISSION_POLICY;
    }

    // Only renders if server isn't OAuth
    {
        this->addSubSection(_("Login details (username/password)"));
        this->elemContainers.back()->render_condition = RenderCondition::PASSWORD_AUTH;
        const Account *account = Accounts::find(cv::mp_server.getString());
        this->nameTextbox = this->addTextbox(account ? account->username : cv::name.getString());
        this->nameTextbox->setName("options_name_box");
        this->elemContainers.back()->render_condition = RenderCondition::PASSWORD_AUTH;
        this->passwordTextbox = this->addTextbox(account ? account->password_md5 : "");
        this->passwordTextbox->setName("options_password_box");
        this->passwordTextbox->is_password = true;
        this->elemContainers.back()->render_condition = RenderCondition::PASSWORD_AUTH;
    }

    {
        enum ELEMS : uint8_t { LOGINBTN = 0, KEEPSIGNEDCBX = 1 };
        OptionsElement *loginElement = this->addButtonCheckbox(_("Log in"), _("Keep me logged in"));
        loginElement->cvar = &cv::mp_autologin;

        this->logInButton = static_cast<UIButton *>(loginElement->baseElems[LOGINBTN].get());

        this->logInButton->setHandleRightMouse(true);  // for canceling logins
        this->logInButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onLogInClicked>(this));
        this->logInButton->setColor(rgb(0x00d900));
        this->logInButton->setTextColor(Colors::WHITE);

        auto *keepCbx = static_cast<UICheckbox *>(loginElement->baseElems[KEEPSIGNEDCBX].get());
        keepCbx->setChecked(cv::mp_autologin.getBool());
        keepCbx->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChange>(this));
    }

    if(Osu::isDiscordActivity()) {
        // the discord activity always logs in through discord
        for(size_t i = online_server_begin; i < this->elemContainers.size(); i++) {
            this->elemContainers[i]->render_condition = {[]() { return false; }};
        }
    }

    {
        this->addSubSection(_("Localization"));

        // cv::language can hold any locale string (e.g. "ja_JP" loaded on startup), so show what it resolved to
        auto languageElement =
            this->addButton(_("Select language"), std::string{i18n::get_current_language().name}, false, &cv::language);
        this->languageSelectButton = (CBaseUIButton *)languageElement->baseElems[0].get();
        this->languageSelectButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onLanguageSelect>(this));

        this->addCheckbox(_("Prefer metadata in original language"), &cv::prefer_cjk);
        this->elemContainers.back()->searchTags = "native character cjk";
    }

#ifndef MCENGINE_PLATFORM_WASM
    this->addSubSection(_("osu! folder"));
    this->addLabel(_("1) If you have an existing osu!stable installation:"))->setTextColor(rgb(0x666666));
    this->addLabel(_("2) osu! > Options > \"Open osu! folder\""))->setTextColor(rgb(0x666666));
    this->addLabel(_("3) Copy paste the full path into the textbox:"))->setTextColor(rgb(0x666666));
    this->addLabel("");
    this->osuFolderTextbox = this->addTextbox(cv::osu_folder.getString(), &cv::osu_folder);
    this->osuFolderTextbox->setName("options_osufolder_box");
    UIButton *importPeppySettingsButton = this->addButton(_("Import settings from osu!stable"));
    importPeppySettingsButton->setClickCallback(SA::MakeDelegate([]() -> void {
        if(SettingsImporter::import_from_osu_stable()) {
            ui->getNotificationOverlay()->addToast(_("Successfully imported settings from osu!stable."), ToastClr::SUCCESS);
        } else {
            ui->getNotificationOverlay()->addToast(
                _("Error: Couldn't find osu!stable install directory or config file!"), ToastClr::ERROR);
        }
    }));
    this->addCheckbox(
        _("Use osu!.db database (read-only)"),
        _("If you have an existing osu! installation,\nthen this will speed up the initial loading process."),
        &cv::database_enabled);
    this->addCheckbox(
        _("Load osu! collection.db (read-only)"),
        _("If you have an existing osu! installation,\nalso load and display your created collections from there."),
        &cv::collections_legacy_enabled);
#endif

    this->addSpacer();
    this->addCheckbox(
        _("Include Relax/Autopilot for total weighted pp/acc"),
        _("NOTE: osu! does not allow this (since these mods are unranked).\nShould relax/autopilot scores be "
          "included in the weighted pp/acc calculation?"),
        &cv::user_include_relax_and_autopilot_for_stats);
    this->addCheckbox(_("Always show pp instead of score in score browser"), _("Ignore score sorting type entirely."),
                      &cv::scores_always_display_pp);
    this->addCheckbox(
        _("Show osu! scores.db user names in user switcher"),
        _("Only relevant if \"Load osu! scores.db\" is enabled.\nShould the user switcher show ALL user "
          "names from ALL scores?\n(Even from ones you got in your database because you watched a replay?)"),
        &cv::user_switcher_include_legacy_scores_for_names);

    this->addSubSection(_("Song browser"));
    this->addCheckbox(_("Draw strain graph in song browser"),
                      _("Hold either SHIFT/CTRL to show only speed/aim strains.\nSpeed strain is red, aim strain is "
                        "green.\n(See osu_hud_scrubbing_timeline_strains_*)"),
                      &cv::draw_songbrowser_strain_graph);
    this->addCheckbox(_("Draw strain graph in scrubbing timeline"),
                      _("Speed strain is red, aim strain is green.\n(See osu_hud_scrubbing_timeline_strains_*)"),
                      &cv::draw_scrubbing_timeline_strain_graph);
    this->addCheckbox(_("Song buttons velocity animation"),
                      _("If enabled, then song buttons are pushed to the right depending on the scrolling velocity."),
                      &cv::songbrowser_button_anim_x_push);
    this->addCheckbox(_("Song buttons curved layout"),
                      _("If enabled, then song buttons are positioned on a vertically centered curve."),
                      &cv::songbrowser_button_anim_y_curve);
    this->addCheckboxGroup(_("Grade filtering"), _("Which scores count toward the grades on song buttons."),
                           {{.label = _("Server"),
                             .tooltip = _("Only scores set on the current server"),
                             .cvar = &cv::songbrowser_grades_current_server},
                            {.label = _("Username"),
                             .tooltip = _("Only scores with the current username"),
                             .cvar = &cv::songbrowser_grades_current_name}});

    this->addSubSection(_("Window"));
    this->addCheckbox(_("Pause on focus loss"), _("Should the game pause when you switch to another application?"),
                      &cv::pause_on_focus_loss);

    this->addSubSection(_("Alerts"));
    this->addCheckbox(_("Notify when friends change status"), &cv::notify_friend_status_change);
    if(!Osu::isDiscordActivity()) {
        this->addCheckbox(_("Notify when receiving a direct message"), &cv::chat_notify_on_dm);
        this->addCheckbox(_("Notify when mentioned"), &cv::chat_notify_on_mention);
        this->addCheckbox(_("Ping when mentioned"), &cv::chat_ping_on_mention);
        this->addCheckbox(_("Play a sound for new messages while the chat is open"), &cv::chat_sound_on_message);
    }
    this->addCheckbox(_("Show notifications during gameplay"), &cv::notify_during_gameplay);

    if(!Osu::isDiscordActivity()) {
        this->addSubSection(_("In-game chat"));
        this->addCheckbox(_("Chat ticker"), &cv::chat_ticker);
        this->addCheckbox(_("Automatically hide chat during gameplay"), &cv::chat_auto_hide);
        this->addTextbox(cv::chat_ignore_list.getString(), _("Chat word ignore list (space-separated):"),
                         &cv::chat_ignore_list);
        // this->addTextbox(cv::chat_highlight_words.getString(), _("Chat word highlight list (space-separated):"), &cv::chat_highlight_words);
    }

    this->addSubSection(_("Privacy"));
#ifndef MCENGINE_PLATFORM_WASM
    this->addCheckbox(_("Automatically update to the latest version"), &cv::auto_update);
#endif
    // this->addCheckbox(_("Allow private messages from strangers"), &cv::allow_stranger_dms);
    // this->addCheckbox(_("Allow game invites from strangers"), &cv::allow_mp_invites);
    this->addCheckbox(_("Replace main menu logo with server logo"), &cv::main_menu_use_server_logo);
    this->addCheckbox(_("Show spectator list"), &cv::draw_spectator_list);
    this->addCheckbox(_("Share currently played map with spectators"), &cv::spec_share_map);
    if constexpr(Env::cfg(FEAT::DISCORD)) {
        this->addCheckbox(
                _("Enable Discord Rich Presence"),
                _("Shows your current game state in your friends' friendslists.\ne.g.: Playing Gavin G - Reach Out "
                  "[Cherry Blossom's Insane]"),
                &cv::rich_presence)
            ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate>(this));
        this->addCheckbox(_("Draw map backgrounds in Discord Rich Presence"), &cv::rich_presence_map_backgrounds);
        this->elemContainers.back()->render_condition = {[]() { return cv::rich_presence.getBool(); }};

        cv::rich_presence_map_backgrounds.setCallback([]() { RichPresence::refreshStatus(); });
    }

    //**************************************************************************************************************************//

    CBaseUIElement *sectionGraphics = this->addSection(_("Graphics"));

    this->addSubSection(_("Renderer"));
    this->addStartupChoice(_("Select renderer"), &cv::r_renderer, Mc::Startup::rendererChoices(), env->getGraphicsAPI(),
                           Mc::Startup::get().rendererSwitched);
    // makes the game run worse
    if constexpr(!Env::cfg(OS::WASM)) {
        this->addCheckbox(_("VSync"), _("If enabled: plz enjoy input lag."), &cv::vsync);
        this->addCheckbox(_("High priority"), _("Sets the game process priority to high"), &cv::win_processpriority);
    }

    this->addCheckbox(_("Show FPS counter"), &cv::draw_fps);

    CBaseUISlider *prerenderedFramesSlider =
        this->addSlider(_("Max queued frames"), 1.0f, 3.0f, &cv::r_sync_max_frames, -1.0f, true);
    prerenderedFramesSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeInt>(this));
    prerenderedFramesSlider->setKeyDelta(1);
    this->addLabel(_("Raise for higher fps, decrease for lower latency"))->setTextColor(rgb(0x666666));

    this->addSpacer();

    CBaseUISlider *fpsSlider = this->addSlider(_("FPS limiter:"), 0.0f, 1000.0f, &cv::fps_max, -1.0f, true);
    fpsSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onFPSSliderChange>(this));
    fpsSlider->setKeyDelta(1);

    CBaseUISlider *fpsSlider2 =
        this->addSlider(_("FPS limiter (menus):"), 0.0f, 1000.0f, &cv::fps_max_menu, -1.0f, true);
    fpsSlider2->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onFPSSliderChange>(this));
    fpsSlider2->setKeyDelta(1);

    this->addSubSection(_("Layout"));
    OptionsElement *resolutionSelect = this->addButton(
        _("Select resolution"), fmt::format("{}x{}", osu->getVirtScreenWidth(), osu->getVirtScreenHeight()), false,
        &cv::resolution);
    this->resolutionSelectButton = (CBaseUIButton *)resolutionSelect->baseElems[0].get();
    this->resolutionSelectButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onResolutionSelect>(this));
    this->resolutionLabel = (CBaseUILabel *)resolutionSelect->baseElems[1].get();
    // browser fullscreen is sized by the browser
    if constexpr(Env::cfg(OS::WASM)) resolutionSelect->render_condition = {[]() { return !cv::fullscreen.getBool(); }};
    this->fullscreenCheckbox = this->addCheckbox(_("Fullscreen"), &cv::fullscreen);
    this->fullscreenCheckbox->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onFullscreenChange>(this));
    {
        auto *minimizeOnAltTabCbx =
            this->addCheckbox(_("Minimize on ALT+TAB"), &cv::minimize_on_focus_lost_if_fullscreen);
        this->elemContainers.back()->render_condition = {[]() { return cv::fullscreen.getBool(); }};
        minimizeOnAltTabCbx->setChangeCallback(
            SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate>(this));
    }
    // the internal resolution always matches the window in browsers, nothing to letterbox or stretch
    if constexpr(!Env::cfg(OS::WASM)) {
        this->addCheckbox(
                _("Keep aspect ratio"),
                _("Black borders instead of a stretched image.\nOnly relevant if fullscreen is enabled, and "
                  "letterboxing is disabled.\nUse the two position sliders below to move the viewport around."),
                &cv::resolution_keep_aspect_ratio)
            ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate>(this));
        this->addCheckbox(
                _("Letterboxing"),
                _("Useful to get the low latency of fullscreen with a smaller game resolution.\nUse the two position "
                  "sliders below to move the viewport around."),
                &cv::letterboxing)
            ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate>(this));
        static const RenderCondition letterboxingCondition{
            []() -> bool { return cv::letterboxing.getBool() || cv::resolution_keep_aspect_ratio.getBool(); }};
        this->letterboxingOffsetXSlider =
            this->addSlider(_("Horizontal position"), -1.0f, 1.0f, &cv::letterboxing_offset_x, 170)
                ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeLetterboxingOffset>(this))
                ->setKeyDelta(0.01f)
                ->setAnimated(false);
        this->elemContainers.back()->render_condition = letterboxingCondition;
        this->letterboxingOffsetYSlider =
            this->addSlider(_("Vertical position"), -1.0f, 1.0f, &cv::letterboxing_offset_y, 170)
                ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeLetterboxingOffset>(this))
                ->setKeyDelta(0.01f)
                ->setAnimated(false);
        this->elemContainers.back()->render_condition = letterboxingCondition;
    }

    // TRANSLATORS: Global UI scale, to make text bigger on big screens
    this->addSubSection(_("UI scaling"));
    this->addCheckbox(
            _("DPI scaling"),
            fmt::format(
                fmt::runtime(
                    _("Automatically scale to the DPI of your display: {} DPI.\nScale factor = {} / 96 = {:.2g}x")),
                env->getDPI(), env->getDPI(), env->getDPIScale()),
            &cv::ui_scale_to_dpi)
        ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onDPIScalingChange>(this));
    this->uiScaleSlider = this->addSlider(_("UI scale:"), 1.0f, 1.5f, &cv::ui_scale, 0.f, false, true);
    this->uiScaleSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeUIScale>(this));
    this->uiScaleSlider->setKeyDelta(0.01f);
    this->uiScaleSlider->setAnimated(false);

    this->addSubSection(_("Detail settings"));
    this->addCheckbox(_("Animate scoreboard"), _("Use fancy animations for the in-game scoreboard"),
                      &cv::scoreboard_animations);
    this->addCheckbox(
        _("Avoid flashing elements"),
        _("Disables cosmetic flash effects\nDisables dimming when holding sliders with Flashlight mod enabled"),
        &cv::avoid_flashes);
    this->addCheckbox(
        _("Mipmaps"),
        _("Reload your skin to apply! (CTRL + ALT + S)\nGenerate mipmaps for each skin element, at the cost of "
          "VRAM.\nProvides smoother visuals on lower resolutions for @2x-only skins."),
        &cv::skin_mipmaps);
    this->addSpacer();
    this->addCheckbox(
        _("Snaking in sliders"),
        _("\"Growing\" sliders.\nSliders gradually snake out from their starting point while fading in.\nHas no "
          "impact on performance whatsoever."),
        &cv::snaking_sliders);
    this->addCheckbox(_("Snaking out sliders"),
                      _("\"Shrinking\" sliders.\nSliders will shrink with the sliderball while sliding.\nCan improve "
                        "performance a tiny bit, since there will be less to draw overall."),
                      &cv::slider_shrink);
    this->addSpacer();
    this->addCheckbox(_("Higher quality sliders"),
                      _("Disable this if your fps drop too low while sliders are visible."),
                      &cv::options_high_quality_sliders)
        ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onHighQualitySlidersCheckboxChange>(this));

    this->sliderQualitySlider = this->addSlider(_("Slider quality"), 0.0f, 1.0f, &cv::options_slider_quality);
    this->elemContainers.back()->render_condition = {[]() { return cv::options_high_quality_sliders.getBool(); }};
    this->sliderQualitySlider->setChangeCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeSliderQuality>(this));

    //**************************************************************************************************************************//

    CBaseUIElement *sectionAudio = this->addSection(_("Audio"));

    this->addSubSection(_("Devices"));
    this->addStartupChoice(_("Select audio engine"), &cv::snd_engine, Mc::Startup::soundEngineChoices(),
                           soundEngine->getTypeId() == SoundEngine::BASS ? "bass" : "soloud",
                           Mc::Startup::get().soundEngineSwitched);
    {
        OptionsElement *outputDeviceSelect =
            this->addButton(_("Select output device"), _("Default"), true, &cv::snd_output_device);
        this->outputDeviceResetButton = outputDeviceSelect->resetButton.get();
        this->outputDeviceResetButton->setClickCallback(
            SA::MakeDelegate([]() -> void { soundEngine->setOutputDevice(soundEngine->getDefaultDevice()); }));

        this->outputDeviceSelectButton = (CBaseUIButton *)outputDeviceSelect->baseElems[0].get();
        this->outputDeviceSelectButton->setClickCallback(
            SA::MakeDelegate<&OptionsOverlayImpl::onOutputDeviceSelect>(this));

        this->outputDeviceLabel = (CBaseUILabel *)outputDeviceSelect->baseElems[1].get();

        {
            OptionsElement *soloudBackendSelect =
                this->addButtonButtonLabel(_("MiniAudio"), _("SDL"), _("Backend"), false, &cv::snd_soloud_backend);
            const auto &MAButton = static_cast<UIButton *>(soloudBackendSelect->baseElems[0].get());
            const auto &SDLButton = static_cast<UIButton *>(soloudBackendSelect->baseElems[1].get());
            static auto MAButton_static = MAButton;
            static auto SDLButton_static = SDLButton;
            MAButton_static = MAButton;  // always update
            SDLButton_static = SDLButton;

            const auto &backendLabel = static_cast<UILabel *>(soloudBackendSelect->baseElems[2].get());
            backendLabel->setVisible(true);
            backendLabel->setTooltipText(
                _("Pick the one you feel works best,\nthere should be very little difference."));

            soloudBackendSelect->render_condition = {[]() -> bool {
                bool ret =
                    soundEngine ? soundEngine->getOutputDriverType() >= SoundEngine::OutputDriver::SOLOUD_MA : false;
                return ret;
            }};

            static auto setActiveColors = []() -> void {
                const std::string &current = cv::snd_soloud_backend.getString();
                const bool MAactive = !SString::contains_ncase(current, "sdl");

                constexpr const auto inactiveGrey = rgba(150, 150, 150, 255);
                constexpr const auto activeGreen = rgba(50, 155, 50, 255);

                MAButton_static->setColor(MAactive ? activeGreen : inactiveGrey);
                SDLButton_static->setColor(MAactive ? inactiveGrey : activeGreen);
            };

            // set default active colors
            setActiveColors();

            MAButton->setClickCallback(
                SA::MakeDelegate([](CBaseUIButton *btn) -> void { cv::snd_soloud_backend.setValue(btn->getName()); }));
            SDLButton->setClickCallback(
                SA::MakeDelegate([](CBaseUIButton *btn) -> void { cv::snd_soloud_backend.setValue(btn->getName()); }));

            // need to use a change callback here because we already have a single-arg callback for the convar...
            cv::snd_soloud_backend.setCallback([](float /**/, float /**/) -> void { setActiveColors(); });

            this->addCheckbox(
                _("Auto-disable exclusive mode"),
                _("Toggle exclusive mode off/on\nwhen losing/gaining focus, if already\nin exclusive mode."),
                &cv::snd_disable_exclusive_unfocused);

            this->elemContainers.back()->render_condition = {[]() -> bool {
                if constexpr(!Env::cfg(OS::WINDOWS)) return false;
                return soundEngine ? soundEngine->getOutputDriverType() == SoundEngine::OutputDriver::SOLOUD_MA : false;
            }};

            // initialize wrapper cvar if num_periods is already at the "decreased" amount
            if(!cv::snd_soloud_num_periods.isDefault() && cv::snd_soloud_num_periods.getInt() == 1) {
                cv::snd_soloud_decrease_periods.setValue(true);
            }
            cv::snd_soloud_decrease_periods.setCallback([](float newValue) -> void {
                const bool decrease = !!static_cast<int>(newValue);
                const int currentValue = cv::snd_soloud_num_periods.getInt();
                const int defaultValue = static_cast<int>(cv::snd_soloud_num_periods.getDefaultDouble());
                const bool doCallback = decrease ? currentValue >= defaultValue : currentValue < defaultValue;
                if(decrease)
                    cv::snd_soloud_num_periods.setValue(1, doCallback);
                else
                    cv::snd_soloud_num_periods.setValue(cv::snd_soloud_num_periods.getDefaultDouble(), doCallback);
            });

            this->addCheckbox(_("Lower latency"), _("NOTE: Enabling this may result in audio crackling!"),
                              &cv::snd_soloud_decrease_periods);

            this->elemContainers.back()->render_condition = {[]() -> bool {
                // miniaudio-only at the moment
                return soundEngine ? soundEngine->getOutputDriverType() == SoundEngine::OutputDriver::SOLOUD_MA : false;
            }};
        }

        static auto onOutputDeviceRestartCB = SA::MakeDelegate([]() -> void { soundEngine->restart(); });

        // Dirty...
        auto wasapi_idx = this->elemContainers.size();
        {
            this->addSubSection(_("WASAPI"));

            this->addCheckbox(_("Low-latency callbacks"),
                              _("Run BASSWASAPI in callback mode to potentially further decrease "
                                "latency.\n(period/buffer size are ignored)"),
                              &cv::win_snd_wasapi_event_callbacks);

            this->wasapiBufferSizeSlider =
                this->addSlider(_("Buffer size:"), 0.000f, 0.050f, &cv::win_snd_wasapi_buffer_size);
            this->wasapiBufferSizeSlider->setChangeCallback(
                SA::MakeDelegate<&OptionsOverlayImpl::onWASAPIBufferChange>(this));
            this->wasapiBufferSizeSlider->setKeyDelta(0.001f);
            this->wasapiBufferSizeSlider->setAnimated(false);
            this->addLabel(_("Windows 7: Start at 11 ms,"))->setTextColor(rgb(0x666666));
            this->addLabel(_("Windows 10: Start at 1 ms,"))->setTextColor(rgb(0x666666));
            this->addLabel(_("and if crackling: increment until fixed."))->setTextColor(rgb(0x666666));
            this->addLabel(_("(lower is better, non-wasapi has ~40 ms minimum)"))->setTextColor(rgb(0x666666));
            this->addCheckbox(
                _("Exclusive mode"),
                _("Dramatically reduces latency, but prevents other applications from capturing/playing audio."),
                &cv::win_snd_wasapi_exclusive);
            this->addLabel("");
            this->addLabel("");
            this->addLabel(_("WARNING: Only if you know what you are doing"))->setTextColor(Colors::RED);
            this->wasapiPeriodSizeSlider =
                this->addSlider(_("Period size:"), 0.0f, 0.050f, &cv::win_snd_wasapi_period_size);
            this->wasapiPeriodSizeSlider->setChangeCallback(
                SA::MakeDelegate<&OptionsOverlayImpl::onWASAPIPeriodChange>(this));
            this->wasapiPeriodSizeSlider->setKeyDelta(0.001f);
            this->wasapiPeriodSizeSlider->setAnimated(false);
            UIButton *restartSoundEngine = this->addButton(_("Restart sound engine"));
            restartSoundEngine->setClickCallback(onOutputDeviceRestartCB);
            restartSoundEngine->setColor(rgb(0x003947));
            this->addLabel("");
        }
        auto wasapi_end_idx = this->elemContainers.size();
        for(auto i = wasapi_idx; i < wasapi_end_idx; i++) {
            this->elemContainers[i]->render_condition = RenderCondition::WASAPI_ENABLED;
        }

        // Dirty...
        auto asio_idx = this->elemContainers.size();
        {
            this->addSubSection(_("ASIO"));
            this->asioBufferSizeSlider = this->addSlider(_("Buffer size:"), 0, 44100, &cv::asio_buffer_size);
            this->asioBufferSizeSlider->setKeyDelta(512);
            this->asioBufferSizeSlider->setAnimated(false);
            this->asioBufferSizeSlider->setLiveUpdate(false);
            this->asioBufferSizeSlider->setChangeCallback(
                SA::MakeDelegate<&OptionsOverlayImpl::onASIOBufferChange>(this));
            this->addLabel("");
            UIButton *asio_settings_btn = this->addButton(_("Open ASIO settings"));
            asio_settings_btn->setClickCallback(SA::MakeDelegate<&SoundEngine::openDeviceControlPanel>(soundEngine));
            asio_settings_btn->setColor(rgb(0x003947));
            UIButton *restartSoundEngine = this->addButton(_("Restart sound engine"));
            restartSoundEngine->setClickCallback(onOutputDeviceRestartCB);
            restartSoundEngine->setColor(rgb(0x003947));
        }
        auto asio_end_idx = this->elemContainers.size();
        for(auto i = asio_idx; i < asio_end_idx; i++) {
            this->elemContainers[i]->render_condition = RenderCondition::ASIO_ENABLED;
        }
    }

    this->addSubSection(_("Volume"));

    this->addCheckbox(_("Normalize loudness across songs"), &cv::normalize_loudness)
        ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onLoudnessNormalizationToggle>(this));

    CBaseUISlider *masterVolumeSlider = this->addSlider(_("Master:"), 0.0f, 1.0f, &cv::volume_master, 70.0f);
    masterVolumeSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    masterVolumeSlider->setKeyDelta(0.01f);
    CBaseUISlider *inactiveVolumeSlider =
        this->addSlider(_("Inactive:"), 0.0f, 1.0f, &cv::volume_master_inactive, 70.0f);
    inactiveVolumeSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    inactiveVolumeSlider->setKeyDelta(0.01f);
    CBaseUISlider *musicVolumeSlider = this->addSlider(_("Music:"), 0.0f, 1.0f, &cv::volume_music, 70.0f);
    musicVolumeSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    musicVolumeSlider->setKeyDelta(0.01f);
    CBaseUISlider *effectsVolumeSlider = this->addSlider(_("Effects:"), 0.0f, 1.0f, &cv::volume_effects, 70.0f);
    effectsVolumeSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    effectsVolumeSlider->setKeyDelta(0.01f);

    this->addSubSection(_("Offset adjustment"));
    {
        this->addSlider(_("Scaled offset:"), -300.0f, 300.0f, &cv::universal_offset)
            ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeIntMS>(this))
            ->setKeyDelta(1);

        auto *label1 = static_cast<UILabel *>(this->elemContainers.back()->baseElems[0].get());
        label1->setTooltipText(_("Behaves the same as \"Universal Offset\" in osu! (is multiplied by playback rate)."));
    }

    {
        this->addSlider(_("Unscaled offset:"), -300.0f, 300.0f, &cv::universal_offset_norate)
            ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeIntMS>(this))
            ->setKeyDelta(1);

        auto *label1 = static_cast<UILabel *>(this->elemContainers.back()->baseElems[0].get());
        label1->setTooltipText(
            _("\"Universal Offset\", but unaffected by rate adjustments.\n+15 unscaled offset is the same as using -15 "
              "local offset on every map."));
    }

    this->addSubSection(_("Gameplay"));
    this->addCheckbox(_("Boost hitsound volume"),
                      _("Apply a small logarithmic multiplier to non-sliderslide hitsounds."),
                      &cv::snd_boost_hitsound_volume);
    this->addCheckbox(_("Change hitsound pitch based on accuracy"), &cv::snd_pitch_hitsounds);
    this->addCheckbox(_("Prefer Nightcore over Double Time"), &cv::nightcore_enjoyer)
        ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onModChangingToggle>(this));

    this->addSubSection(_("Song browser"));
    this->addCheckbox(_("Apply speed/pitch mods while browsing"),
                      _("Whether to always apply all mods, or keep the preview music normal."),
                      &cv::beatmap_preview_mods_live);

    //**************************************************************************************************************************//

    this->skinSection = this->addSection(_("Skin"));

    this->addSubSection(_("Skin"));
    this->addSkinPreview();
    {
        if constexpr(Env::cfg(OS::WASM)) {
            this->addLabel(_("To import a skin, just drop the .osk file on this window!"))->setTextColor(rgb(0x666666));
            this->addSpacer();
        }

        {
            OptionsElement *skinSelect = this->addButton(_("Select skin"), "default", false, &cv::skin);
            this->skinSelectLocalButton = static_cast<UIButton *>(skinSelect->baseElems[0].get());
            this->skinLabel = static_cast<CBaseUILabel *>(skinSelect->baseElems[1].get());
        }

        this->skinSelectLocalButton->setName("options_skin_select");
        this->skinSelectLocalButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSkinSelectOpened>(this));
        this->skinSelectLocalButton->setTooltipText(
            _("Shift-click a skin to set it as fallback.\nMissing elements fall back to it instead of \"default\"."));

        if constexpr(!Env::cfg(OS::WASM)) {
            OptionsElement *skinFolder = this->addButtonButton(_("Open current skin folder"), _("Export skin"));
            static_cast<UIButton *>(skinFolder->baseElems[0].get())
                ->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::openCurrentSkinFolder>(this));

            auto *skinExportBtn = static_cast<UIButton *>(skinFolder->baseElems[1].get());
            skinExportBtn->setName("options_skin_export");
            skinExportBtn->setClickCallback(SA::MakeDelegate([]() -> void { osu->exportSkin(); }));
            skinExportBtn->setTooltipText(
                _("Packs the current skin into an .osk file in the exports folder,\ntogether with whatever the "
                  "fallback skin fills in."));
        }

        OptionsElement *skinReload = this->addButtonButton(_("Reload skin"), _("Random skin"), &cv::skin);
        auto *skinReloadBtn = static_cast<UIButton *>(skinReload->baseElems[0].get());
        auto *skinRandomBtn = static_cast<UIButton *>(skinReload->baseElems[1].get());

        skinReloadBtn->setClickCallback(SA::MakeDelegate([]() -> void { osu->reloadSkin(); }));
        skinReloadBtn->setTooltipText(_("(CTRL + ALT + S)"));

        skinRandomBtn->setClickCallback(SA::MakeDelegate([]() -> void {
            const bool isRandomSkinEnabled = cv::skin_random.getBool();
            if(!isRandomSkinEnabled) cv::skin_random.setValue(1.0f);
            osu->reloadSkin();
            if(!isRandomSkinEnabled) cv::skin_random.setValue(0.0f);
        }));

        skinRandomBtn->setTooltipText(
            _("Temporary, does not change your configured skin (reload to reset).\nUse \"skin_random 1\" to "
              "randomize on every skin reload.\nUse \"skin_random_elements 1\" to mix multiple skins.\nUse "
              "\"skin_export\" to export the currently active skin."));
        skinRandomBtn->setColor(rgb(0x003947));
    }
    this->addSpacer();
    this->addCheckbox(_("Let skins change settings"),
                      _("Skins can come with settings of their own ([neomod] section in skin.ini).\nWhile such a "
                        "skin is in use, those settings can't be changed here."),
                      &cv::skin_allow_convars);
    CBaseUISlider *numberScaleSlider =
        this->addSlider(_("Number scale:"), 0.01f, 3.0f, &cv::number_scale_multiplier, 135.0f);
    numberScaleSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    numberScaleSlider->setKeyDelta(0.01f);
    CBaseUISlider *hitResultScaleSlider =
        this->addSlider(_("Hit result scale:"), 0.01f, 3.0f, &cv::hitresult_scale, 135.0f);
    hitResultScaleSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    hitResultScaleSlider->setKeyDelta(0.01f);
    this->addCheckbox(_("Draw numbers"), &cv::draw_numbers);
    this->addCheckbox(_("Draw approach circles"), &cv::draw_approach_circles);
    this->addCheckbox(_("Instafade circles"), &cv::instafade);
    this->addCheckbox(_("Instafade sliders"), &cv::instafade_sliders);
    this->addSpacer();
    this->addCheckbox(_("Draw storyboards"), &cv::draw_storyboard);
    this->addCheckbox(_("Ignore beatmap skins"),
                      _("Use your skin's elements and slider colours instead of the ones that come with a beatmap."),
                      &cv::ignore_beatmap_skins);
    this->addCheckbox(_("Ignore beatmap hitsounds"),
                      _("Use your skin's sounds instead of the ones that come with a beatmap."),
                      &cv::ignore_beatmap_samples);
    this->addCheckbox(_("Ignore beatmap combo colors"), &cv::ignore_beatmap_combo_colors);
    this->addCheckbox(
        _("Ignore beatmap sample volume"),
        _("Ignore beatmap timingpoint effect volumes.\nQuiet hitsounds can destroy accuracy and concentration, "
          "enabling this will fix that."),
        &cv::ignore_beatmap_sample_volume);
    this->addCheckbox(_("Use skin's sound samples"),
                      _("If this is not selected, then the default skin hitsounds will be used."),
                      &cv::skin_use_skin_hitsounds);
    this->addCheckbox(_("Load HD @2x"),
                      _("On very low resolutions (below 1600x900) you can disable this to get smoother visuals."),
                      &cv::skin_hd);
    this->addSpacer();
    this->addCheckbox(_("Draw cursor trail"), &cv::draw_cursor_trail)
        ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate>(this));
    {
        static const RenderCondition cursorTrailCondition{[]() -> bool { return cv::draw_cursor_trail.getBool(); }};
        this->addCheckbox(
            _("Force smooth cursor trail"),
            _("Usually, the presence of the cursormiddle.png skin image enables smooth cursortrails.\nThis option "
              "allows you to force enable smooth cursortrails for all skins."),
            &cv::cursor_trail_smooth_force);
        this->elemContainers.back()->render_condition = cursorTrailCondition;
        this->addCheckbox(_("Always draw cursor trail"), _("Draw the cursor trail even when the cursor isn't moving"),
                          &cv::always_render_cursor_trail);
        this->elemContainers.back()->render_condition = cursorTrailCondition;
        this->addSlider(_("Cursor trail spacing:"), 0.f, 30.f, &cv::cursor_trail_spacing, -1.f, true)
            ->setAnimated(false)
            ->setKeyDelta(0.01f);
        this->elemContainers.back()->render_condition = cursorTrailCondition;
    }
    this->cursorSizeSlider = this->addSlider(_("Cursor size:"), 0.01f, 5.0f, &cv::cursor_scale, -1.0f, true);
    this->cursorSizeSlider->setAnimated(false);
    this->cursorSizeSlider->setKeyDelta(0.01f);
    this->addCheckbox(_("Automatic cursor size"), _("Cursor size will adjust based on the CS of the current beatmap."),
                      &cv::automatic_cursor_size);
    this->addSpacer();
    this->sliderPreviewElement = this->addSliderPreview();
    this->addSlider(_("Slider border size"), 0.0f, 9.0f, &cv::slider_border_size_multiplier)->setKeyDelta(0.01f);
    this->addSlider(_("Slider opacity"), 0.0f, 1.0f, &cv::slider_alpha_multiplier, 200.0f);
    this->addSlider(_("Slider body opacity"), 0.0f, 1.0f, &cv::slider_body_alpha_multiplier, 200.0f, true);
    this->addSlider(_("Slider body saturation"), 0.0f, 1.0f, &cv::slider_body_color_saturation, 200.0f, true);
    this->addCheckbox(
        _("Use slidergradient.png"),
        _("This will block all dynamic slider (color/border) features,\nbut is more easily customizable."),
        &cv::slider_use_gradient_image);
    this->addCheckbox(_("Use osu!lazer slider style"),
                      _("Only really looks good if your skin doesn't \"SliderTrackOverride\" too dark."),
                      &cv::slider_osu_next_style);
    this->addCheckbox(_("Use combo color as tint for slider ball"), &cv::slider_ball_tint_combo_color);
    this->addCheckbox(_("Use combo color as tint for slider border"), &cv::slider_border_tint_combo_color);
    this->addCheckbox(_("Draw slider end circle"), &cv::slider_draw_endcircle);
    this->addCheckbox(
        _("Draw true slider end"),
        _("Draws slidertrueend.png where the slider's end is actually judged\n(36ms before the visual tail)"),
        &cv::slider_draw_true_end);

    //**************************************************************************************************************************//

    CBaseUIElement *sectionInput = this->addSection(_("Input"));

    this->addSubSection(_("Mouse"), "scroll sensitivity");

    {
        UISlider *sensSlider = this->addSlider(_("Sensitivity:"), 0.1f, 6.0f, &cv::mouse_sensitivity);
        sensSlider->setKeyDelta(0.01f);
        sensSlider->setUpdateRelPosOnChange(true);

        static const RenderCondition sensWarningCondition{
            []() -> bool { return cv::mouse_sensitivity.getFloat() != 1.f; }};
        this->addLabel("");
        this->elemContainers.back()->render_condition = sensWarningCondition;
        this->addLabel(_("WARNING: Set sensitivity to 1 for tablets!"))->setTextColor(Colors::RED);
        this->elemContainers.back()->render_condition = sensWarningCondition;
        this->addLabel("");
        this->elemContainers.back()->render_condition = sensWarningCondition;
    }

    this->addCheckbox(_("Raw mouse input"), _("Not recommended if you're using a tablet."), &cv::mouse_raw_input);
    if(env->isHIDMouseAccessMissing()) {
        UIButton *allowButton = this->addButton(_("Read mouse input directly"));
        allowButton->setTooltipText(tformat(
            "Avoids dropping inputs at high polling rates.\nSwitch {} on under Input Monitoring, then restart the game",
            PACKAGE_NAME));
        allowButton->setClickCallback(SA::MakeDelegate<&Environment::requestHIDMouseAccess>(env));
        static const RenderCondition rawInputCondition{[]() -> bool { return cv::mouse_raw_input.getBool(); }};
        this->elemContainers.back()->render_condition = rawInputCondition;
        this->elemContainers.back()->searchTags = "raw input input monitoring";
    }
    this->addCheckbox(_("Hardware cursor"),
                      _("This can increase cursor responsiveness, but support depends on your OS.\nOnly works with raw "
                        "input disabled."),
                      &cv::cursor_hardware);
    this->elemContainers.back()->searchTags = "raw input";
    this->addChoice(_("Confine cursor"), "", &cv::confine_cursor,
                    {{.value = "never", .name = _("Never")},
                     {.value = "gameplay", .name = _("During gameplay")},
                     {.value = "windowed", .name = _("Gameplay or windowed")},
                     {.value = "fullscreen", .name = _("Gameplay or fullscreen")},
                     {.value = "always", .name = _("Always")}});
    this->addCheckbox(_("Disable mouse wheel in play mode"), &cv::disable_mousewheel);
    this->addCheckbox(_("Disable mouse buttons in play mode"), &cv::disable_mousebuttons);
    this->addCheckbox(_("Cursor ripples"), _("The cursor will ripple outwards on clicking."), &cv::draw_cursor_ripples);

    this->addSpacer();
    const std::string keyboardSectionTags{"keyboard keys key bindings binds keybinds keybindings"};
    CBaseUIElement *subSectionKeyboard = this->addSubSection(_("Keyboard"), keyboardSectionTags);
    if constexpr(Env::cfg(OS::WINDOWS)) {
        this->addCheckbox(_("Raw keyboard input"), &cv::keyboard_raw_input);
        this->elemContainers.back()->searchTags = "raw input";
        if(cv::win_global_media_hotkeys.getDefaultDouble() != -1.) {  // it's set to -1 if it doesn't work
            this->addCheckbox(
                _("Global media hotkeys"),
                _("Allows controlling main menu music with\nkeyboard media shortcuts, even while alt-tabbed"),
                &cv::win_global_media_hotkeys);
        }
    }
    UIButton *resetAllKeyBindingsButton = this->addButton(_("Reset all key bindings"));
    resetAllKeyBindingsButton->setColor(rgb(0xd90000));
    resetAllKeyBindingsButton->setClickCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onKeyBindingsResetAllPressed>(this));
    this->addSubSection(_("Keys - In-game"), keyboardSectionTags);
    this->addKeyBindButton(fmt::format("{} (K1)", _("Click")), &binds::LEFT_CLICK);
    this->elemContainers.back()->searchTags = "left click tap";
    this->addKeyBindButton(fmt::format("{} (K2)", _("Click")), &binds::RIGHT_CLICK);
    this->elemContainers.back()->searchTags = "right click tap";
    this->addKeyBindButton(fmt::format("{} (M1)", _("Click")), &binds::LEFT_CLICK_2);
    this->elemContainers.back()->searchTags = "left click tap mouse";
    this->addKeyBindButton(fmt::format("{} (M2)", _("Click")), &binds::RIGHT_CLICK_2);
    this->elemContainers.back()->searchTags = "right click tap mouse";
    this->addKeyBindButton(_("Disable mouse buttons"), &binds::DISABLE_MOUSE_BUTTONS);
    this->addKeyBindButton(_("Smoke"), &binds::SMOKE);
    this->addKeyBindButton(_("Game pause"), &binds::GAME_PAUSE)->setDisallowLeftMouseClickBinding(true);
    this->addKeyBindButton(_("Skip"), &binds::SKIP_CUTSCENE);
    this->addKeyBindButton(_("Toggle scoreboard"), &binds::TOGGLE_SCOREBOARD);
    this->addKeyBindButton(_("Seek (hold and drag)"), &binds::SEEK_TIME);
    this->elemContainers.back()->searchTags = "seek";
    this->addKeyBindButton(_("Seek back 5 seconds"), &binds::SEEK_TIME_BACKWARD);
    this->addKeyBindButton(_("Seek forward 5 seconds"), &binds::SEEK_TIME_FORWARD);
    this->addKeyBindButton(_("Increase local song offset"), &binds::INCREASE_LOCAL_OFFSET);
    this->addKeyBindButton(_("Decrease local song offset"), &binds::DECREASE_LOCAL_OFFSET);
    this->addKeyBindButton(_("Quick retry (hold briefly)"), &binds::QUICK_RETRY);
    this->addKeyBindButton(_("Quick save"), &binds::QUICK_SAVE);
    this->addKeyBindButton(_("Quick load"), &binds::QUICK_LOAD);
    this->addKeyBindButton(_("Instant replay"), &binds::INSTANT_REPLAY);
    this->addSubSection(_("Keys - FPoSu"), keyboardSectionTags);
    this->addKeyBindButton(_("Zoom"), &binds::FPOSU_ZOOM);
    this->addSubSection(_("Keys - Universal"), keyboardSectionTags);
    this->addKeyBindButton(_("Toggle chat"), &binds::TOGGLE_CHAT);
    this->addKeyBindButton(_("Toggle user list"), &binds::TOGGLE_EXTENDED_CHAT);
    this->addKeyBindButton(_("Save screenshot"), &binds::SAVE_SCREENSHOT);
    this->addKeyBindButton(_("Increase volume"), &binds::INCREASE_VOLUME);
    this->addKeyBindButton(_("Decrease volume"), &binds::DECREASE_VOLUME);
    this->addKeyBindButton(_("Toggle map background"), &binds::TOGGLE_MAP_BACKGROUND);
    this->addKeyBindButton(_("Boss key (minimize)"), &binds::BOSS_KEY);
    this->addKeyBindButton(_("Open skin selection menu"), &binds::OPEN_SKIN_SELECT_MENU);
    this->addSubSection(_("Keys - Song browser"), keyboardSectionTags);
    this->addKeyBindButton(_("Toggle mod selection screen"), &binds::TOGGLE_MODSELECT)
        ->setTooltipText(_("(F1 can not be unbound. This is just an additional key.)"));
    this->addKeyBindButton(_("Random beatmap"), &binds::RANDOM_BEATMAP)
        ->setTooltipText(_("(F2 can not be unbound. This is just an additional key.)"));
    this->addSubSection(_("Keys - Mod selection"), keyboardSectionTags);
    this->addKeyBindButton(_("Easy"), &binds::MOD_EASY);
    this->addKeyBindButton(_("No Fail"), &binds::MOD_NOFAIL);
    this->addKeyBindButton(_("Half Time"), &binds::MOD_HALFTIME);
    this->addKeyBindButton(_("Hard Rock"), &binds::MOD_HARDROCK);
    this->addKeyBindButton(_("Sudden Death"), &binds::MOD_SUDDENDEATH);
    this->addKeyBindButton(_("Double Time"), &binds::MOD_DOUBLETIME);
    this->addKeyBindButton(_("Hidden"), &binds::MOD_HIDDEN);
    this->addKeyBindButton(_("Flashlight"), &binds::MOD_FLASHLIGHT);
    this->addKeyBindButton(_("Relax"), &binds::MOD_RELAX);
    this->addKeyBindButton(_("Autopilot"), &binds::MOD_AUTOPILOT);
    this->addKeyBindButton(_("Spunout"), &binds::MOD_SPUNOUT);
    this->addKeyBindButton(_("Auto"), &binds::MOD_AUTO);
    this->addKeyBindButton(_("Score V2"), &binds::MOD_SCOREV2);

    //**************************************************************************************************************************//

    CBaseUIElement *sectionGameplay = this->addSection(_("Gameplay"));

    this->addSubSection(_("General"));
    this->backgroundDimSlider = this->addSlider(_("Background dim:"), 0.0f, 1.0f, &cv::background_dim, 220.0f);
    this->backgroundDimSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->backgroundBrightnessSlider =
        this->addSlider(_("Background brightness:"), 0.0f, 1.0f, &cv::background_brightness, 220.0f);
    this->backgroundBrightnessSlider->setChangeCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->addSpacer();
    this->addCheckbox(_("Don't change dim level during breaks"),
                      _("Makes the background basically impossible to see during breaks.\nNot recommended."),
                      &cv::background_dont_fade_during_breaks);
    this->addCheckbox(_("Show approach circle on first \"Hidden\" object"),
                      &cv::show_approach_circle_on_first_hidden_object);
    this->addCheckbox(_("Sudden Death restart on miss"),
                      _("Skips the failing animation, and instantly restarts like SS/PF."),
                      &cv::mod_suddendeath_restart);
    this->addCheckbox(_("Show skip button during intro"), _("Skip intro to first hitobject."), &cv::skip_intro_enabled);
    this->addCheckbox(_("Show skip button during breaks"), _("Skip breaks in the middle of beatmaps."),
                      &cv::skip_breaks_enabled);
    // FIXME: broken
    // this->addCheckbox(_("Save failed scores"), _("Allow failed scores to be saved as F ranks."),
    //                   &cv::save_failed_scores);
    this->addSpacer();
    this->addSubSection(_("Mechanics"), "health drain notelock lock block blocking noteblock");
    this->addCheckbox(
        _("Kill player upon failing"),
        _("Enabled: Singleplayer default. You die upon failing and the beatmap stops.\nDisabled: Multiplayer "
          "default. Allows you to keep playing even after failing."),
        &cv::drain_kill);
    this->addCheckbox(_("Disable HP drain"),
                      _("Like NF, but entirely disables HP mechanics. Will block online score submission."),
                      &cv::drain_disabled)
        ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onModChangingToggle>(this));

    this->addSpacer();
    this->addLabel("");

    OptionsElement *notelockSelect = this->addButton(_("Select notelock"), _("None"), true, &cv::notelock_type);
    ((CBaseUIButton *)notelockSelect->baseElems[0].get())
        ->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onNotelockSelect>(this));
    this->notelockSelectButton = notelockSelect->baseElems[0].get();
    this->notelockSelectLabel = (CBaseUILabel *)notelockSelect->baseElems[1].get();
    this->notelockSelectResetButton = notelockSelect->resetButton.get();
    this->notelockSelectResetButton->setClickCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onNotelockSelectResetClicked>(this));
    this->addLabel("");
    this->addLabel(_("Info about different notelock algorithms:"))->setTextColor(rgb(0x666666));
    this->addLabel("");
    this->addLabel(_("- McOsu: Auto miss previous circle, always."))->setTextColor(rgb(0x666666));
    this->addLabel(_("- osu!stable: Locked until previous circle is miss."))->setTextColor(rgb(0x666666));
    this->addLabel(_("- osu!lazer 2020: Auto miss previous circle if > time."))->setTextColor(rgb(0x666666));
    this->addLabel("");
    this->addSpacer();
    this->addSubSection(_("Backgrounds"), "image thumbnail");
    this->addCheckbox(_("Load background images"),
                      _("NOTE: Disabling this will disable ALL beatmap images everywhere!"),
                      &cv::load_beatmap_background_images)
        ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate>(this));
    {
        static const RenderCondition backgroundsCondition{
            []() -> bool { return cv::load_beatmap_background_images.getBool(); }};
        this->addCheckbox(_("Draw background in beatmap"), &cv::draw_beatmap_background_image);
        this->elemContainers.back()->render_condition = backgroundsCondition;
        this->addCheckbox(_("Draw background in song browser"),
                          _("NOTE: You can disable this if you always want the menu background."),
                          &cv::draw_songbrowser_background_image)
            ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate>(this));
        this->elemContainers.back()->render_condition = backgroundsCondition;
        this->addCheckbox(_("Draw background thumbnails in song browser"), &cv::draw_songbrowser_thumbnails);
        this->elemContainers.back()->render_condition = backgroundsCondition;
        this->addCheckbox(_("Draw background in results screen"), &cv::draw_rankingscreen_background_image);
        this->elemContainers.back()->render_condition = backgroundsCondition;
        this->addCheckbox(_("Prefer beatmap background in menu"),
                          _("Use the background from the currently playing song, even in the main menu."),
                          &cv::main_menu_prefer_map_bg);
        this->elemContainers.back()->render_condition = backgroundsCondition;
    }
    this->addCheckbox(_("Draw menu background in menu"), &cv::draw_menu_background);
    this->addCheckbox(_("Draw menu background in song browser"),
                      _("NOTE: Only applies if \"Draw Background in SongBrowser\" is disabled."),
                      &cv::draw_songbrowser_menu_background_image);
    this->elemContainers.back()->render_condition = {[]() { return !cv::draw_songbrowser_background_image.getBool(); }};
    this->addSpacer();
    // addCheckbox(_("Show pp on results screen"), &cv::rankingscreen_pp);

    this->addSubSection(_("Key overlay"), "input visual hud key trail");
    this->addCheckbox(_("Draw key overlay"), &cv::draw_inputoverlay)
        ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate>(this));
    {
        auto *keytrailCbox =
            this->addCheckbox(_("Draw key overlay trail"),
                              _("Scrolling blocks next to the key overlay, visualizing how long each key was held."),
                              &cv::draw_inputoverlay_trail);
        keytrailCbox->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate>(this));
        this->elemContainers.back()->render_condition = {[]() { return cv::draw_inputoverlay.getBool(); }};

        static const RenderCondition trailOptionsCondition{
            []() -> bool { return cv::draw_inputoverlay.getBool() && cv::draw_inputoverlay_trail.getBool(); }};

        this->hudInputoverlayTrailOpacitySlider =
            this->addSlider(_("Trail opacity:"), 0.01f, 1.0f, &cv::hud_inputoverlay_trail_alpha, 165.0f);
        this->elemContainers.back()->render_condition = trailOptionsCondition;
        this->hudInputoverlayTrailOpacitySlider->setChangeCallback(
            SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
        this->hudInputoverlayTrailOpacitySlider->setKeyDelta(0.01f);
        this->hudInputoverlayTrailSpeedSlider =
            this->addSlider(_("Trail speed:"), 20.0f, 500.0f, &cv::hud_inputoverlay_trail_speed, 165.0f);
        this->elemContainers.back()->render_condition = trailOptionsCondition;
        this->hudInputoverlayTrailSpeedSlider->setChangeCallback(
            SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeInt>(this));
        this->hudInputoverlayTrailSpeedSlider->setKeyDelta(1.0f);
        this->hudInputoverlayTrailFadeSlider =
            this->addSlider(_("Trail fade distance:"), 25.0f, 500.0f, &cv::hud_inputoverlay_trail_length, 165.0f);
        this->elemContainers.back()->render_condition = trailOptionsCondition;
        this->hudInputoverlayTrailFadeSlider->setChangeCallback(
            SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeInt>(this));
        this->hudInputoverlayTrailFadeSlider->setKeyDelta(1.0f);
    }
    this->addSpacer();

    this->addSubSection(_("HUD"));
    this->addCheckbox(_("Draw HUD"), _("NOTE: You can also press SHIFT + TAB while playing to toggle this."),
                      &cv::draw_hud);
    this->addCheckbox(
        _("SHIFT + TAB toggles everything"),
        _("Enabled: " PACKAGE_NAME
          " default (toggle \"Draw HUD\")\nDisabled: osu! default (always show hiterrorbar + key overlay)"),
        &cv::hud_shift_tab_toggles_everything);
    this->addSpacer();
    this->addCheckboxGroup(
        _("HUD elements"), _("Which elements are drawn during gameplay."),
        {{.label = _("Score"), .tooltip = {}, .cvar = &cv::draw_score},
         {.label = _("Combo"), .tooltip = {}, .cvar = &cv::draw_combo},
         {.label = _("Accuracy"), .tooltip = {}, .cvar = &cv::draw_accuracy},
         {.label = _("Clock"), .tooltip = {}, .cvar = &cv::draw_progressbar},
         {.label = _("Hit error bar"), .tooltip = {}, .cvar = &cv::draw_hiterrorbar},
         {.label = _("Hit error bar UR"), .tooltip = _("Unstable rate"), .cvar = &cv::draw_hiterrorbar_ur},
         {.label = _("Miss window on hit error bar"), .tooltip = {}, .cvar = &cv::hud_hiterrorbar_showmisswindow},
         {.label = _("Score bar"), .tooltip = _("Health/HP Bar."), .cvar = &cv::draw_scorebar},
         {.label = _("Score bar background"),
          .tooltip = _("Some skins abuse this as the playfield background image.\nIt is actually just the background "
                       "image for the Health/HP Bar."),
          .cvar = &cv::draw_scorebarbg},
         {.label = _("Scoreboard in singleplayer"), .tooltip = {}, .cvar = &cv::draw_scoreboard},
         {.label = _("Scoreboard in multiplayer"), .tooltip = {}, .cvar = &cv::draw_scoreboard_mp},
         {.label = _("Scrubbing timeline"), .tooltip = {}, .cvar = &cv::draw_scrubbing_timeline}});
    this->statisticsGroup = this->addCheckboxGroup(
        _("Statistics"), _("Which statistics are drawn during gameplay."),
        {{.label = _("pp"),
          .tooltip =
              _("Realtime pp counter.\nDynamically calculates earned pp by incrementally updating the star rating."),
          .cvar = &cv::draw_statistics_pp},
         {.label = _("pp (SS)"),
          .tooltip = _("Max possible total pp for active mods (full combo + perfect acc)."),
          .cvar = &cv::draw_statistics_perfectpp},
         {.label = _("Misses"), .tooltip = _("Number of misses."), .cvar = &cv::draw_statistics_misses},
         {.label = _("Slider breaks"),
          .tooltip = _("Number of slider breaks."),
          .cvar = &cv::draw_statistics_sliderbreaks},
         {.label = _("Retries"),
          .tooltip = _("How many times the current map was retried."),
          .cvar = &cv::draw_statistics_retries},
         {.label = _("Max possible combo"), .tooltip = {}, .cvar = &cv::draw_statistics_maxpossiblecombo},
         {.label = _("Stars*** (until now)"),
          .tooltip = _("Incrementally updates the star rating (aka \"realtime stars\")."),
          .cvar = &cv::draw_statistics_livestars},
         {.label = _("Stars* (total)"),
          .tooltip = _("Total stars for active mods."),
          .cvar = &cv::draw_statistics_totalstars},
         {.label = _("BPM"), .tooltip = {}, .cvar = &cv::draw_statistics_bpm},
         {.label = _("AR"), .tooltip = {}, .cvar = &cv::draw_statistics_ar},
         {.label = _("CS"), .tooltip = {}, .cvar = &cv::draw_statistics_cs},
         {.label = _("OD"), .tooltip = {}, .cvar = &cv::draw_statistics_od},
         {.label = _("HP"), .tooltip = {}, .cvar = &cv::draw_statistics_hp},
         {.label = _("300 hitwindow"),
          .tooltip = _("Timing window for hitting a 300 (e.g. +-25ms)."),
          .cvar = &cv::draw_statistics_hitwindow300},
         {.label = _("Notes per second"),
          .tooltip = _("How many clicks per second are currently required."),
          .cvar = &cv::draw_statistics_nps},
         {.label = _("Note density"),
          .tooltip = _("How many objects are visible at the same time."),
          .cvar = &cv::draw_statistics_nd},
         {.label = _("Unstable rate"), .tooltip = {}, .cvar = &cv::draw_statistics_ur},
         {.label = _("Accuracy error"),
          .tooltip = _("Average hit error delta (e.g. -5ms +15ms).\nSee \"hud_statistics_hitdelta_chunksize 30\",\nit "
                       "defines how many recent hit deltas are averaged."),
          .cvar = &cv::draw_statistics_hitdelta}});
    const RenderCondition statisticsCondition{SA::MakeDelegate<&OptionsOverlayImpl::isAnyStatisticDrawn>(this)};
    this->addSpacer();

    // TRANSLATORS: Section of option sliders to set the scale of in-game UI elements
    this->addSubSection(_("Scaling"));
    this->hudSizeSlider = this->addSlider(_("HUD:"), 0.01f, 3.0f, &cv::hud_scale, 165.0f);
    this->hudSizeSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->hudSizeSlider->setKeyDelta(0.01f);
    this->hudScoreScaleSlider = this->addSlider(_("Score:"), 0.01f, 3.0f, &cv::hud_score_scale, 165.0f);
    this->hudScoreScaleSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->hudScoreScaleSlider->setKeyDelta(0.01f);
    this->elemContainers.back()->render_condition = {[]() { return cv::draw_score.getBool(); }};
    this->hudComboScaleSlider = this->addSlider(_("Combo:"), 0.01f, 3.0f, &cv::hud_combo_scale, 165.0f);
    this->hudComboScaleSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->hudComboScaleSlider->setKeyDelta(0.01f);
    this->elemContainers.back()->render_condition = {[]() { return cv::draw_combo.getBool(); }};
    this->hudAccuracyScaleSlider = this->addSlider(_("Accuracy:"), 0.01f, 3.0f, &cv::hud_accuracy_scale, 165.0f);
    this->hudAccuracyScaleSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->hudAccuracyScaleSlider->setKeyDelta(0.01f);
    this->elemContainers.back()->render_condition = {[]() { return cv::draw_accuracy.getBool(); }};
    this->hudHiterrorbarScaleSlider =
        this->addSlider(_("Hit error bar:"), 0.01f, 3.0f, &cv::hud_hiterrorbar_scale, 165.0f);
    this->hudHiterrorbarScaleSlider->setChangeCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->hudHiterrorbarScaleSlider->setKeyDelta(0.01f);
    this->elemContainers.back()->render_condition = {[]() { return cv::draw_hiterrorbar.getBool(); }};
    this->hudHiterrorbarURScaleSlider =
        this->addSlider(_("Hit error bar UR:"), 0.01f, 3.0f, &cv::hud_hiterrorbar_ur_scale, 165.0f);
    this->hudHiterrorbarURScaleSlider->setChangeCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->hudHiterrorbarURScaleSlider->setKeyDelta(0.01f);
    this->elemContainers.back()->render_condition = {[]() { return cv::draw_hiterrorbar_ur.getBool(); }};
    this->hudProgressbarScaleSlider = this->addSlider(_("Clock:"), 0.01f, 3.0f, &cv::hud_progressbar_scale, 165.0f);
    this->hudProgressbarScaleSlider->setChangeCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->hudProgressbarScaleSlider->setKeyDelta(0.01f);
    this->elemContainers.back()->render_condition = {[]() { return cv::draw_progressbar.getBool(); }};
    this->hudScoreBarScaleSlider = this->addSlider(_("Score bar:"), 0.01f, 3.0f, &cv::hud_scorebar_scale, 165.0f);
    this->hudScoreBarScaleSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->hudScoreBarScaleSlider->setKeyDelta(0.01f);
    this->elemContainers.back()->render_condition = {[]() { return cv::draw_scorebar.getBool(); }};
    this->hudScoreBoardScaleSlider = this->addSlider(_("Scoreboard:"), 0.01f, 3.0f, &cv::hud_scoreboard_scale, 165.0f);
    this->hudScoreBoardScaleSlider->setChangeCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->hudScoreBoardScaleSlider->setKeyDelta(0.01f);
    this->elemContainers.back()->render_condition = {
        []() { return cv::draw_scoreboard.getBool() || cv::draw_scoreboard_mp.getBool(); }};
    this->hudInputoverlayScaleSlider =
        this->addSlider(_("Key overlay:"), 0.01f, 3.0f, &cv::hud_inputoverlay_scale, 165.0f);
    this->hudInputoverlayScaleSlider->setChangeCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->hudInputoverlayScaleSlider->setKeyDelta(0.01f);
    this->elemContainers.back()->render_condition = {[]() { return cv::draw_inputoverlay.getBool(); }};
    this->statisticsOverlayScaleSlider =
        this->addSlider(_("Statistics:"), 0.01f, 3.0f, &cv::hud_statistics_scale, 165.0f);
    this->statisticsOverlayScaleSlider->setChangeCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));
    this->statisticsOverlayScaleSlider->setKeyDelta(0.01f);
    this->elemContainers.back()->render_condition = statisticsCondition;
    this->addSpacer();
    this->addSubSection(_("Statistics offset"));
    this->elemContainers.back()->render_condition = statisticsCondition;
    this->statisticsOverlayXOffsetSlider =
        this->addSlider(_("X offset:"), 0.0f, 2000.0f, &cv::hud_statistics_offset_x, 165.0f, true);
    this->statisticsOverlayXOffsetSlider->setChangeCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeInt>(this));
    this->statisticsOverlayXOffsetSlider->setKeyDelta(1.0f);
    this->elemContainers.back()->render_condition = statisticsCondition;
    this->statisticsOverlayYOffsetSlider =
        this->addSlider(_("Y offset:"), 0.0f, 1000.0f, &cv::hud_statistics_offset_y, 165.0f, true);
    this->statisticsOverlayYOffsetSlider->setChangeCallback(
        SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeInt>(this));
    this->statisticsOverlayYOffsetSlider->setKeyDelta(1.0f);
    this->elemContainers.back()->render_condition = statisticsCondition;

    this->addSubSection(_("Playfield"));
    this->addCheckbox(_("Draw follow points"), &cv::draw_followpoints);
    this->addCheckbox(_("Draw playfield border"), _("Correct border relative to the current circle size."),
                      &cv::draw_playfield_border)
        ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate>(this));
    this->playfieldBorderSizeSlider = this->addSlider(_("Border size:"), 0.0f, 500.0f, &cv::hud_playfield_border_size);
    this->elemContainers.back()->render_condition = {[]() { return cv::draw_playfield_border.getBool(); }};
    this->playfieldBorderSizeSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeInt>(this));
    this->playfieldBorderSizeSlider->setKeyDelta(1.0f);

    this->addSubSection(_("Hitobjects"));
    this->addCheckbox(
        _("Use fast Hidden fading sliders"),
        _("NOTE: osu! doesn't do this, so don't enable it for serious practicing.\nIf enabled: Fade out sliders "
          "with the same speed as circles."),
        &cv::mod_hd_slider_fast_fade);

    //**************************************************************************************************************************//

    CBaseUIElement *sectionFposu = this->addSection(_("FPoSu (3D)"));

    this->addSubSection(_("FPoSu - General"));
    this->addCheckbox(_("FPoSu"),
                      _("The real 3D FPS mod.\nPlay from a first person shooter perspective in a 3D environment.\nThis "
                        "is only intended for mouse! (Enable \"Tablet/Absolute Mode\" for tablets.)"),
                      &cv::mod_fposu)
        ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate>(this));
    const size_t fposuOptionsStart = this->elemContainers.size();
    this->addLabel("");
    this->addLabel(_("NOTE: Use CTRL + O during gameplay to get here!"))->setTextColor(rgb(0x555555));
    this->addLabel("");
    this->addLabel(_("LEFT/RIGHT arrow keys to precisely adjust sliders."))->setTextColor(rgb(0x555555));
    this->addLabel("");
    CBaseUISlider *fposuDistanceSlider = this->addSlider(_("Distance:"), 0.01f, 5.0f, &cv::fposu_distance, -1.0f, true);
    fposuDistanceSlider->setKeyDelta(0.01f);
    this->addCheckbox(_("Vertical FOV"), _("If enabled: Vertical FOV.\nIf disabled: Horizontal FOV (default)."),
                      &cv::fposu_vertical_fov);
    CBaseUISlider *fovSlider = this->addSlider(_("FOV:"), 10.0f, 160.0f, &cv::fposu_fov, -1.0f, true, true);
    fovSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeTwoDecimalPlaces>(this));
    fovSlider->setKeyDelta(0.01f);
    CBaseUISlider *zoomedFovSlider =
        this->addSlider(_("FOV (zoom):"), 10.0f, 160.0f, &cv::fposu_zoom_fov, -1.0f, true, true);
    zoomedFovSlider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangeTwoDecimalPlaces>(this));
    zoomedFovSlider->setKeyDelta(0.01f);
    this->addCheckbox(_("Zoom key toggle"),
                      _("Enabled: Zoom key toggles zoom.\nDisabled: Zoom while zoom key is held."),
                      &cv::fposu_zoom_toggle);
    this->addSubSection(_("FPoSu - Playfield"));
    this->addCheckbox(_("Curved play area"), &cv::fposu_curved);
    this->addCheckbox(_("Background cube"), &cv::fposu_cube);
    this->addCheckbox(_("Skybox"),
                      _("NOTE: Overrides \"Background cube\".\nSee skybox_example.png for cubemap layout."),
                      &cv::fposu_skybox);
    this->addSlider(_("Background opacity"), 0.0f, 1.0f, &cv::background_alpha)
        ->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChangePercent>(this));

    this->addSubSection(_("FPoSu - Mouse"));

    UIButton *cm360CalculatorLinkButton = this->addButton("https://www.mouse-sensitivity.com/");
    cm360CalculatorLinkButton->setClickCallback(
        SA::MakeDelegate([]() -> void { osu->openURLWithNotification("https://www.mouse-sensitivity.com/"); }));

    cm360CalculatorLinkButton->setColor(rgb(0x0e4a59));
    this->addLabel("");
    this->dpiTextbox = this->addTextbox(cv::fposu_mouse_dpi.getString(), _("DPI:"), &cv::fposu_mouse_dpi);
    this->cm360Textbox =
        this->addTextbox(cv::fposu_mouse_cm_360.getString(), _("cm per 360:"), &cv::fposu_mouse_cm_360);
    this->addLabel("");
    this->addCheckbox(_("Invert vertical"), &cv::fposu_invert_vertical);
    this->addCheckbox(_("Invert horizontal"), &cv::fposu_invert_horizontal);
    this->addCheckbox(_("Tablet/absolute mode"),
                      _("Don't enable this if you are using a mouse.\nIf this is enabled, then DPI and cm per "
                        "360 will be ignored!"),
                      &cv::fposu_absolute_mode);
    for(size_t i = fposuOptionsStart; i < this->elemContainers.size(); i++) {
        this->elemContainers[i]->render_condition = {[]() { return cv::mod_fposu.getBool(); }};
    }

    //**************************************************************************************************************************//

    // TRANSLATORS: Name of a settings category containing joke/unnecessary options
    this->addSection(_("Bullshit"));

    // TRANSLATORS: Subcategory of "Bullshit" - contains joke visual settings (rainbow circles, etc.)
    this->addSubSection(_("Why"));
    this->addCheckbox(_("Rainbow circles"), &cv::circle_rainbow);
    this->addCheckbox(_("Rainbow sliders"), &cv::slider_rainbow);
    this->addCheckbox(_("Rainbow numbers"), &cv::circle_number_rainbow);
    this->addCheckbox(_("Draw 300s"), &cv::hitresult_draw_300s);

    auto *sectionMisc = this->addSection(_("Miscellaneous"));
    this->addSubSection(_("Testing"));
    if constexpr(!Env::cfg(OS::WASM)) {
        this->addCheckbox(_("Use bleeding edge release stream"), &cv::bleedingedge);
    }
    UIButton *presentTestButton = this->addButton(_("Performance tester"));
    presentTestButton->setTooltipText(_("Test tearing, frame pacing and input latency"));
    presentTestButton->setClickCallback([] { ui->getPresentTestScreen()->enter(); });
    this->elemContainers.back()->searchTags = "tearing frame pacing input latency vsync fps stutter display";

    this->addSubSection(_("Screenshots"));
    this->addCheckbox(_("Crop screenshots"),
                      _("Crop screenshots to the letterbox resolution,\nif letterboxing is enabled."),
                      &cv::crop_screenshots);

    // in WASM, screenshots aren't saved anywhere, the clipboard (and the screenshot toast) is how players get them
    if constexpr(!Env::cfg(OS::WASM)) {
        this->addCheckbox(_("Copy screenshots to clipboard"),
                          _("If screenshots should be copied to the system clipboard\nalong with saving them to the "
                            "screenshots/ folder."),
                          &cv::screenshot_clipboard);
    }

    // TRANSLATORS: Subsection with options for main menu tips and social media links
    this->addSubSection(_("Main menu"), "tip menu social links");

    this->addCheckbox(_("Show main menu tips"), &cv::main_menu_tips);
    this->addCheckbox(_("Hide social links"), &cv::adblock);

    this->addSubSection(_("Import/Reset"), "mcosu stable");

#ifndef MCENGINE_PLATFORM_WASM
    UIButton *importMcOsuSettingsButton = this->addButton(_("Import collections/scores/settings from McOsu"));
    importMcOsuSettingsButton->setClickCallback(SA::MakeDelegate([]() -> void {
        auto conclude_import = [](bool success) {
            if(success) {
                // To finish importing collections.db/scores.db, we need to trigger a database reload
                if(db->isFinished() || db->isCancelled()) {
                    // TODO: bug prone since it can be called from any state...
                    ui->getSongBrowser()->refreshBeatmaps(ui->getActiveScreen());
                }

                ui->getNotificationOverlay()->addToast(_("Successfully imported settings from McOsu."), ToastClr::SUCCESS);

            } else {
                ui->getNotificationOverlay()->addToast(
                    _("Couldn't find McOsu config files! Make sure to select the directory containing McOsu.exe."),
                    ToastClr::ERROR);
            }
        };

        bool imported = SettingsImporter::import_from_mcosu();
        if(imported) {
            conclude_import(true);
            return;
        }

        ui->getNotificationOverlay()->addNotification(_("Opening file browser ..."), Colors::WHITE, false, 0.75f);
        // (only globals in there, so it may answer after the options are gone)
        Mc::Registration dialog = env->openFolderWindow([conclude_import](const std::vector<std::string> &paths) {
            if(paths.empty()) {
                ui->getNotificationOverlay()->addToast(_("You must select the McOsu folder to import its settings."),
                                                       ToastClr::ERROR);
                return;
            }

            // use the first selected path
            // NOTE: nothing is preventing people from selecting and importing the neomod folder...
            const std::string &mcosu_path = paths[0];
            const bool imported = SettingsImporter::import_from_mcosu(mcosu_path);
            conclude_import(imported);
        });
        dialog.detach();
    }));
#endif

    UIButton *resetAllSettingsButton = this->addButton(_("Reset all settings"));
    resetAllSettingsButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onResetEverythingClicked>(this));
    resetAllSettingsButton->setColor(rgb(0xd90000));

    //**************************************************************************************************************************//

    // build categories
    this->addCategory(this->sectionGeneral, Icons::GEAR);
    this->addCategory(sectionGraphics, Icons::DESKTOP);
    this->addCategory(sectionAudio, Icons::VOLUME_UP);
    this->addCategory(this->skinSection, Icons::PAINTBRUSH);
    this->addCategory(sectionInput, Icons::GAMEPAD);
    this->addCategory(subSectionKeyboard, Icons::KEYBOARD);
    this->addCategory(sectionGameplay, Icons::CIRCLE);
    this->fposuCategoryButton = this->addCategory(sectionFposu, Icons::CUBE);
    this->addCategory(sectionMisc, Icons::WRENCH);

    //**************************************************************************************************************************//

    // the context menu gets added last (drawn on top of everything)
    this->options->container.addBaseUIElement(this->contextMenu);

    // HACKHACK: force current value update
    if(this->sliderQualitySlider != nullptr)
        this->onHighQualitySlidersConVarChange(cv::options_high_quality_sliders.getFloat());

    this->elemContainers.shrink_to_fit();
}

OptionsOverlayImpl::~OptionsOverlayImpl() {
    this->options->invalidate();

    SAFE_DELETE(this->spacer);
    SAFE_DELETE(this->contextMenu);
    this->elemContainers.clear();

    cv::skin_use_skin_hitsounds.removeAllCallbacks();
    cv::options_slider_quality.removeAllCallbacks();
    cv::options_high_quality_sliders.removeAllCallbacks();
    cv::rich_presence_map_backgrounds.removeAllCallbacks();
    cv::snd_soloud_backend.removeChangeCallback();  // SoLoudSoundEngine sets a single-arg callback
    cv::snd_soloud_decrease_periods.removeAllCallbacks();
}

void OptionsOverlayImpl::draw() {
    const bool isAnimating = this->fAnimation.animating();
    if(!parent->bVisible && !isAnimating) {
        this->contextMenu->draw();
        return;
    }

    this->sliderPreviewElement->setDrawSliderHack(!isAnimating);

    if(isAnimating) {
        osu->getSliderFrameBuffer()->enable();

        g->setBlendMode(DrawBlendMode::PREMUL_ALPHA);
    }

    const bool isPlayingBeatmap = osu->isInPlayMode();

    // interactive sliders

    if(this->backgroundBrightnessSlider->isActive()) {
        if(!isPlayingBeatmap) {
            const float brightness = Mc::clamp<float>(this->backgroundBrightnessSlider->getFloat(), 0.0f, 1.0f);
            const short red = Mc::clamp<float>(brightness * cv::background_color_r.getFloat(), 0.0f, 255.0f);
            const short green = Mc::clamp<float>(brightness * cv::background_color_g.getFloat(), 0.0f, 255.0f);
            const short blue = Mc::clamp<float>(brightness * cv::background_color_b.getFloat(), 0.0f, 255.0f);
            if(brightness > 0.0f) {
                g->setColor(argb(255, red, green, blue));
                g->fillRect(0, 0, osu->getVirtScreenWidth(), osu->getVirtScreenHeight());
            }
        }
    }

    if(this->backgroundDimSlider->isActive()) {
        if(!isPlayingBeatmap) {
            const short dim = Mc::clamp<float>(this->backgroundDimSlider->getFloat(), 0.0f, 1.0f) * 255.0f;
            g->setColor(argb(dim, 0, 0, 0));
            g->fillRect(0, 0, osu->getVirtScreenWidth(), osu->getVirtScreenHeight());
        }
    }

    parent->ScreenBackable::draw();

    if(this->hudSizeSlider->isActive() || this->hudComboScaleSlider->isActive() ||
       this->hudScoreScaleSlider->isActive() || this->hudAccuracyScaleSlider->isActive() ||
       this->hudHiterrorbarScaleSlider->isActive() || this->hudHiterrorbarURScaleSlider->isActive() ||
       this->hudProgressbarScaleSlider->isActive() || this->hudScoreBarScaleSlider->isActive() ||
       this->hudScoreBoardScaleSlider->isActive() || this->hudInputoverlayScaleSlider->isActive() ||
       this->hudInputoverlayTrailOpacitySlider->isActive() || this->hudInputoverlayTrailSpeedSlider->isActive() ||
       this->hudInputoverlayTrailFadeSlider->isActive() || this->statisticsOverlayScaleSlider->isActive() ||
       this->statisticsOverlayXOffsetSlider->isActive() || this->statisticsOverlayYOffsetSlider->isActive()) {
        if(!isPlayingBeatmap) ui->getHUD()->drawDummy();
    } else if(this->playfieldBorderSizeSlider->isActive()) {
        ui->getHUD()->drawPlayfieldBorder(GameRules::getPlayfieldCenter(), GameRules::getPlayfieldSize(), 100);
    }

    // Re-drawing context menu to make sure it's drawn on top of the back button
    // Context menu input still gets processed first, so this is fine
    this->contextMenu->draw();  // TODO: remove this (double-drawing hurts performance and increases opacity)

    if(this->cursorSizeSlider->getFloat() < 0.15f) mouse->drawDebug();

    if(isAnimating) {
        // HACKHACK:
        if(!parent->bVisible) parent->backButton->draw();

        g->setBlendMode(DrawBlendMode::ALPHA);

        osu->getSliderFrameBuffer()->disable();

        g->push3DScene(McRect(0, 0, this->options->getSize().x, this->options->getSize().y));
        {
            g->rotate3DScene(0, -(1.0f - this->fAnimation) * 90, 0);
            g->translate3DScene(-(1.0f - this->fAnimation) * this->options->getSize().x * 1.25f, 0,
                                -(1.0f - this->fAnimation) * 700);

            osu->getSliderFrameBuffer()->draw(0, 0, argb((f32)this->fAnimation, 1.0f, 1.0f, 1.0f));
        }
        g->pop3DScene();
    }
}

void OptionsOverlayImpl::update_login_button(bool loggedIn) {
    if(loggedIn || BanchoState::is_online()) {
        this->logInButton->setText(_("Disconnect"));
        this->logInButton->setColor(rgb(0xd90000));
    } else if(BanchoState::get_online_status() == OnlineStatus::POLLING) {
        this->logInButton->setText(_("Waiting for browser..."));
        this->logInButton->setColor(rgb(0xd9d900));
    } else {
        this->logInButton->setText(_("Log in"));
        this->logInButton->setColor(rgb(0x00d900));
    }
    this->logInButton->is_loading = BanchoState::is_logging_in();
}

void OptionsOverlayImpl::tick() {
    // handle skin folder loading finish
    if(this->skinFolderEnumHandle.valid() && this->skinFolderEnumHandle.is_ready()) {
        auto skinFolders = this->skinFolderEnumHandle.get();
        this->onSkinSelectFoldersFinished(skinFolders);
    }

    if(this->bLayoutUpdateScheduled.load(std::memory_order_relaxed)) {
        this->updateLayout();
    }

    // the options don't tick their elements while they are hidden
    if(!parent->bVisible) this->contextMenu->tick();

    parent->ScreenBackable::tick();
}

void OptionsOverlayImpl::updateInput(CBaseUIEventCtx &c) {
    const bool optionsMenuVisible = parent->bVisible;
    const bool contextMenuVisible = this->contextMenu->isVisible();

    if(!optionsMenuVisible && !contextMenuVisible) return;
    const bool onlyContextMenuVisible = contextMenuVisible && !optionsMenuVisible;

    // disable widgets bound to a server/skin-forced cvar before their update runs (the context menu's too),
    // so input handlers + their own tooltip code don't fire for forced settings
    this->applyForcedCvarLocks();

    // early-update the context menu: it is the whole walk for the standalone case (options
    // hidden, nested walk below never runs) and keeps close-on-outside working when the
    // dropdown is scrolled out of the clip list. when the options menu IS visible the menu is
    // visited AGAIN inside the options scrollview walk, and that registration must win the
    // hit candidacy (its ancestor path includes options_contents, so the drag-scroll steal can
    // chain through an unscrollable dropdown).
    this->contextMenu->updateInput(c);
    if(onlyContextMenuVisible) return;  // HACK: not returning early if options menu is hidden, for skins menu dropdown

    parent->ScreenBackable::updateInput(c);

    // and show a single "forced by ..." tooltip when hovering any locked widget
    this->pushForcedCvarTooltipIfHovered();

    if(this->bDPIScalingScrollToSliderScheduled) {
        this->bDPIScalingScrollToSliderScheduled = false;
        this->options->scrollToElement(this->uiScaleSlider, 0, 200 * Osu::getUIScale());
    }

    // flash osu!folder textbox red if incorrect
    if(this->fOsuFolderTextboxInvalidAnim > engine->getTime()) {
        float redness = std::fabs(std::sin((this->fOsuFolderTextboxInvalidAnim - engine->getTime()) * 3.)) * 0.5f;
        this->osuFolderTextbox->setBackgroundColor(argb(1.f, redness, 0.f, 0.f));
    } else
        this->osuFolderTextbox->setBackgroundColor(Colors::BLACK);

    // highlight active category depending on scroll position
    if(this->categoryButtons.size() > 0) {
        CategoryButton *activeCategoryButton = this->categoryButtons[0];
        for(auto categoryButton : this->categoryButtons) {
            if(categoryButton != nullptr && categoryButton->getSection() != nullptr) {
                categoryButton->setActiveCategory(false);
                categoryButton->setTextColor(rgb(0x737373));

                if(categoryButton->getSection()->getPos().y < this->options->getSize().y * 0.4)
                    activeCategoryButton = categoryButton;
            }
        }
        if(activeCategoryButton != nullptr) {
            activeCategoryButton->setActiveCategory(true);
            activeCategoryButton->setTextColor(Colors::WHITE);
        }
    }

    // delayed update letterboxing mouse scale/offset settings
    if(this->bLetterboxingOffsetUpdateScheduled) {
        if(!this->letterboxingOffsetXSlider->isActive() && !this->letterboxingOffsetYSlider->isActive()) {
            this->bLetterboxingOffsetUpdateScheduled = false;

            setFromWidget(&cv::letterboxing_offset_x, this->letterboxingOffsetXSlider->getFloat());
            setFromWidget(&cv::letterboxing_offset_y, this->letterboxingOffsetYSlider->getFloat());

            // and update reset buttons as usual
            this->onResetUpdate(this->letterboxingOffsetResetButton);
        }
    }

    if(this->bUIScaleScrollToSliderScheduled) {
        this->bUIScaleScrollToSliderScheduled = false;
        this->options->scrollToElement(this->uiScaleSlider, 0, 200 * Osu::getUIScale());
    }

    // delayed UI scale change
    if(this->bUIScaleChangeScheduled) {
        if(!this->uiScaleSlider->isActive()) {
            this->bUIScaleChangeScheduled = false;

            const float oldUIScale = Osu::getUIScale();

            setFromWidget(&cv::ui_scale, this->uiScaleSlider->getFloat());

            const float newUIScale = Osu::getUIScale();

            // and update reset buttons as usual
            this->onResetUpdate(this->uiScaleResetButton);

            // additionally compensate scroll pos (but delay 1 frame)
            if(oldUIScale != newUIScale) this->bUIScaleScrollToSliderScheduled = true;
        }
    }

    // delayed WASAPI buffer/period change
    if(this->bASIOBufferChangeScheduled) {
        if(!this->asioBufferSizeSlider->isActive()) {
            this->bASIOBufferChangeScheduled = false;

            setFromWidget(&cv::asio_buffer_size, this->asioBufferSizeSlider->getFloat());

            // and update reset buttons as usual
            this->onResetUpdate(this->asioBufferSizeResetButton);
        }
    }

    if(!cv::win_snd_wasapi_event_callbacks.getBool()) {
        if(this->bWASAPIBufferChangeScheduled) {
            if(!this->wasapiBufferSizeSlider->isActive()) {
                this->bWASAPIBufferChangeScheduled = false;

                setFromWidget(&cv::win_snd_wasapi_buffer_size, this->wasapiBufferSizeSlider->getFloat());

                // and update reset buttons as usual
                this->onResetUpdate(this->wasapiBufferSizeResetButton);
            }
        }

        if(this->bWASAPIPeriodChangeScheduled) {
            if(!this->wasapiPeriodSizeSlider->isActive()) {
                this->bWASAPIPeriodChangeScheduled = false;

                // ignore if event callback mode is enabled
                setFromWidget(&cv::win_snd_wasapi_period_size, this->wasapiPeriodSizeSlider->getFloat());

                // and update reset buttons as usual
                this->onResetUpdate(this->wasapiPeriodSizeResetButton);
            }
        }
    }

    // apply textbox changes on enter key
    if(this->osuFolderTextbox->hitEnter()) cv::osu_folder.setValue(this->osuFolderTextbox->getText());

    // HACKHACK (should just use callback)
    // XXX: disable serverTextbox while logging in
    // XXX: jank logic split between update_login_button/setLogingLoadingState
    this->applyServerText();

    if(this->nameTextbox->hitEnter()) {
        this->nameTextbox->stealFocus();
        this->passwordTextbox->focus();
    }
    if(this->passwordTextbox->hitEnter()) {
        this->passwordTextbox->stealFocus();
        this->logInButton->click();
    }
    if(this->serverTextbox->hitEnter()) {
        this->serverTextbox->stealFocus();
        this->logInButton->click();
    }

    if(this->dpiTextbox != nullptr && this->dpiTextbox->hitEnter()) this->updateFposuDPI();
    if(this->cm360Textbox != nullptr && this->cm360Textbox->hitEnter()) this->updateFposuCMper360();
}

void OptionsOverlayImpl::onKeyDown(KeyboardEvent &e) {
    if(!parent->bVisible) {
        // allow closing skins dropdown even when options menu isn't open
        // this is such a hack...
        if(this->contextMenu->isVisible()) this->contextMenu->onKeyDown(e);
        return;
    }

    // keybind capture: a bind button armed waitingKey, so the next key (or Escape to cancel)
    // binds into that convar instead of falling through to the normal handling below.
    if(this->waitingKey != nullptr) {
        const bool cancel = (e.getScanCode() == KEY_ESCAPE) ||
                            (this->bWaitingKeyDisallowsLeftClick && e.getScanCode() == KEY_MOUSE_LEFT);
        if(!cancel) {
            if(e.getScanCode() != this->waitingKey->getVal<SCANCODE>())
                this->bLayoutUpdateScheduled.store(true, std::memory_order_relaxed);
            this->waitingKey->setValue(e.getScanCode());
        }
        this->waitingKey = nullptr;
        this->bWaitingKeyDisallowsLeftClick = false;
        ui->getNotificationOverlay()->stopWaitingForKey();
        e.consume();
        return;
    }

    this->contextMenu->onKeyDown(e);
    if(e.isConsumed()) return;

    if(e.getScanCode() == KEY_TAB) {
        if(this->serverTextbox->isFocused()) {
            this->serverTextbox->stealFocus();
            this->nameTextbox->focus();
            e.consume();
            return;
        } else if(this->nameTextbox->isFocused()) {
            this->nameTextbox->stealFocus();
            this->passwordTextbox->focus();
            e.consume();
            return;
        }
    }

    // searching text delete, with the keys the elements pass on (a focused textbox edits its own text)
    if(!this->search->getSearchString().empty() && (e == KEY_DELETE || e == KEY_BACKSPACE || e == KEY_ESCAPE)) {
        // not through ScreenBackable::onKeyDown, which would close the overlay on an Escape they pass on
        parent->UIScreen::onKeyDown(e);
        if(e.isConsumed()) return;

        this->search->onEditKey(e);
        return;
    }

    parent->ScreenBackable::onKeyDown(e);

    // paste clipboard support
    if(!e.isConsumed()) this->search->onEditKey(e);

    // Consuming all keys so they're not forwarded to main menu or chat when searching for a setting
    e.consume();
}

CBaseUIElement *OptionsOverlayImpl::getTextTarget(CBaseUIElement *focus) {
    if(!parent->isVisible()) return this->contextMenu->getSearchTextbox();
    if(focus) return focus;
    if(auto *menuSearch = this->contextMenu->getSearchTextbox()) return menuSearch;
    return this->search;
}

void OptionsOverlayImpl::onResolutionChange(vec2 newResolution) {
    parent->ScreenBackable::onResolutionChange(newResolution);

    // HACKHACK: magic
    if constexpr(Env::cfg(OS::WINDOWS)) {
        if((env->winFullscreened() && (int)newResolution.y == (int)env->getNativeScreenSize().y + 1)) newResolution.y--;
    }

    if(this->resolutionLabel != nullptr)
        this->resolutionLabel->setText(fmt::format("{}x{}", (int)newResolution.x, (int)newResolution.y));
}

CBaseUIContainer *OptionsOverlayImpl::setVisible(bool visible) {
    this->setVisibleInt(visible, false);
    return parent;
}

void OptionsOverlayImpl::setVisibleInt(bool visible, bool fromOnBack) {
    if(visible != parent->bVisible) {
        // open/close animation
        if(!parent->bVisible)
            this->fAnimation.set(1.0f, 0.25f * (1.0f - this->fAnimation), anim::QuartOut);
        else
            this->fAnimation.set(0.0f, 0.25f * this->fAnimation, anim::QuadOut);

        // save even if not closed via onBack(), e.g. if closed via setVisible(false) from outside
        if(!visible && !fromOnBack) {
            ui->getNotificationOverlay()->stopWaitingForKey();
            this->save();
        }
    }

    parent->bVisible = visible;
    ui->getChat()->updateVisibility();

    if(visible) {
        this->updateLayout();
    } else {
        this->contextMenu->setVisible2(false);
        if(cv::options_reset_search_on_close.getBool()) {
            // reset search
            this->resetSearch();
        }
    }

    // usability: auto scroll to fposu settings if opening options while in fposu gamemode
    if(visible && osu->isInPlayMode() && cv::mod_fposu.getBool() && !this->fposuCategoryButton->isActiveCategory())
        this->onCategoryClicked(this->fposuCategoryButton);

    if(visible) {
        // reset reset counters
        this->iNumResetAllKeyBindingsPressed = 0;
        this->iNumResetEverythingPressed = 0;
    }
}

bool OptionsOverlayImpl::isMouseInside() {
    return (parent->backButton->isMouseInside() || this->options->isMouseInside() ||
            this->categories->isMouseInside()) &&
           parent->isVisible();
}

bool OptionsOverlayImpl::isBusy() {
    return (parent->backButton->isActive() || this->options->isBusy() || this->categories->isBusy()) &&
           parent->isVisible();
}

void OptionsOverlayImpl::scheduleLayoutUpdate() { this->bLayoutUpdateScheduled.store(true, std::memory_order_release); }

void OptionsOverlayImpl::updateLayout() {
    this->bLayoutUpdateScheduled.store(false, std::memory_order_release);
    this->updating_layout = true;

    const bool oauth = this->should_use_oauth_login();
    this->update_login_button();
    this->serverTextbox->setShowDropdown(Accounts::get_all().size() > 1);

    // the asio buffer size slider follows the driver's limits (which its control panel can change), and "default" is
    // whatever it prefers
    if(this->asioBufferSizeSlider != nullptr && soundEngine->isASIO()) {
        if(const auto limits = soundEngine->getOutputBufferLimits(); limits.has_value()) {
            this->asioBufferSizeSlider->setBounds(limits->minSize, limits->maxSize);
            float keyDelta =
                static_cast<float>(Mc::max(limits->minSize, 1u));  // no fixed step (min == max in practice)
            if(limits->granularity > 0)
                keyDelta = static_cast<float>(limits->granularity);
            else if(limits->granularity == -1)
                keyDelta = static_cast<float>(limits->minSize);  // powers of two
            this->asioBufferSizeSlider->setKeyDelta(keyDelta);

            // (this "default" is where the reset button goes, not what the convar is while the player hasn't set it:
            // following it would mean a restart of the sound engine, so what it is gets written down first)
            cv::asio_buffer_size.setValue(cv::asio_buffer_size.getDouble(), false);
            cv::asio_buffer_size.setDefaultDouble(limits->preferredSize);
        }
    }

    // set all elements to the current convar values, and update the reset button states
    for(const auto &element : this->elemContainers) {
        if(element->type == CBX_GROUP) {
            this->onResetUpdate(element->resetButton.get());
            continue;
        }
        if(element->type == CHOICE) this->updateChoiceLabel(element.get());
        if(!element->cvar) continue;
        for(const auto &baseElem : element->baseElems) {
            switch(element->type) {
                case CBX:
                case CBX_BTN: {
                    auto *checkboxPointer = dynamic_cast<CBaseUICheckbox *>(baseElem.get());
                    // the fullscreen one shows the window instead (below), firing it would request fullscreen again
                    if(checkboxPointer != nullptr && checkboxPointer != this->fullscreenCheckbox)
                        checkboxPointer->setChecked(element->cvar->getBool());
                } break;
                case SLDR:
                    if(element->baseElems.size() == 3) {
                        auto *sliderPointer = dynamic_cast<CBaseUISlider *>(element->baseElems[1].get());
                        if(sliderPointer != nullptr) {
                            // allow users to overscale certain values via the console
                            if(element->allowOverscale && element->cvar->getFloat() > sliderPointer->getMax())
                                sliderPointer->setBounds(sliderPointer->getMin(), element->cvar->getFloat());

                            // allow users to underscale certain values via the console
                            if(element->allowUnderscale && element->cvar->getFloat() < sliderPointer->getMin())
                                sliderPointer->setBounds(element->cvar->getFloat(), sliderPointer->getMax());

                            sliderPointer->setValue(element->cvar->getFloat(), false);
                            sliderPointer->fireChangeCallback();
                        }
                    }
                    break;
                case TBX:
                    if(element->baseElems.size() == 1) {
                        auto *textboxPointer = dynamic_cast<CBaseUITextbox *>(element->baseElems[0].get());
                        if(textboxPointer != nullptr) {
                            textboxPointer->setText(element->cvar->getString());
                        }
                    } else if(element->baseElems.size() == 2) {
                        auto *textboxPointer = dynamic_cast<CBaseUITextbox *>(element->baseElems[1].get());
                        if(textboxPointer != nullptr) textboxPointer->setText(element->cvar->getString());
                    }
                    break;
                default:
                    break;
            }
        }

        this->onResetUpdate(element->resetButton.get());
    }

    if(this->fullscreenCheckbox != nullptr) this->fullscreenCheckbox->setChecked(env->winFullscreened(), false);

    this->updateSkinNameLabel();
    this->updateNotelockSelectLabel();
    this->updateStartupChoiceLabels();

    if(this->outputDeviceLabel != nullptr)
        this->outputDeviceLabel->setText(std::string{soundEngine->getOutputDeviceName()});

    this->onOutputDeviceResetUpdate();
    this->onNotelockSelectResetUpdate();

    //************************************************************************************************************************************//

    // TODO: correctly scale individual UI elements to dpiScale (depend on initial value in e.g. addCheckbox())

    parent->ScreenBackable::updateLayout();

    const float dpiScale = Osu::getUIScale();

    parent->setSize(osu->getVirtScreenSize());

    // options panel
    const float optionsScreenWidthPercent = 0.5f;
    const float categoriesOptionsPercent = 0.135f;
    const int sideMargin = 25 * 2 * dpiScale;

    int optionsWidth = (int)(osu->getVirtScreenWidth() * optionsScreenWidthPercent);
    optionsWidth = Mc::min((int)(725.0f * (1.0f - categoriesOptionsPercent)), optionsWidth) * dpiScale;

    // widen the panel so the longest option fits without horizontal scrolling (approximately)
    float baseElementWidth = (float)optionsWidth - 2 * sideMargin - 2 * dpiScale;
    float maxElementWidth = baseElementWidth;
    for(const auto &elem : this->elemContainers) {
        if(elem->baseElems.size() != 1 || elem->type != CBX) continue;
        auto *checkbox = dynamic_cast<CBaseUICheckbox *>(elem->baseElems[0].get());
        if(checkbox == nullptr) continue;
        checkbox->setSizeY(checkbox->getRelSize().y * dpiScale);
        checkbox->onResized();  // HACKHACK: framework, setWidth*() does not update string metrics
        checkbox->setWidthToContent(0);
        maxElementWidth = Mc::max(maxElementWidth, checkbox->getSize().x);
    }
    if(maxElementWidth > baseElementWidth) {
        optionsWidth = Mc::min((int)(maxElementWidth + 2 * sideMargin + 2 * dpiScale + 1),
                               (int)(osu->getVirtScreenWidth() / (1.0f + categoriesOptionsPercent)));
    }

    const int categoriesWidth = optionsWidth * categoriesOptionsPercent;

    this->options->setRelPosX(categoriesWidth - 1);
    this->options->setSize(optionsWidth, osu->getVirtScreenHeight() + 1);

    this->search->setRelPos(this->options->getRelPos());
    this->search->setSize(this->options->getSize());

    this->categories->setRelPosX(this->options->getRelPos().x - categoriesWidth);
    this->categories->setSize(categoriesWidth, osu->getVirtScreenHeight() + 1);

    // reset
    this->options->invalidate();

    // build layout
    bool enableHorizontalScrolling = false;
    int spaceSpacing = 25 * dpiScale;
    int sectionSpacing = -15 * dpiScale;            // section title to first element
    int subsectionSpacing = 15 * dpiScale;          // subsection title to first element
    int sectionEndSpacing = /*70*/ 120 * dpiScale;  // last section element to next section title
    int subsectionEndSpacing = 65 * dpiScale;       // last subsection element to next subsection title
    int elementSpacing = 5 * dpiScale;
    int elementTextStartOffset = 11 * dpiScale;  // e.g. labels in front of sliders
    int yCounter = sideMargin + 20 * dpiScale;
    bool inSkipSection = false;
    bool inSkipSubSection = false;
    bool sectionTitleMatch = false;
    bool subSectionTitleMatch = false;
    const std::string search = SString::to_lower(this->search->getSearchString());
    for(int i = 0; i < this->elemContainers.size(); i++) {
        if(!this->elemContainers[i]->render_condition()) continue;
        if(this->elemContainers[i]->render_condition == RenderCondition::ASIO_ENABLED && !soundEngine->isASIO())
            continue;
        if(this->elemContainers[i]->render_condition == RenderCondition::WASAPI_ENABLED &&
           !(soundEngine->getOutputDriverType() == SoundEngine::OutputDriver::BASS_WASAPI))
            continue;

        // XXX: we should hide the checkbox for hardcoded servers that ban it (before connecting)
        //      ...and disable serverTextbox editing while connected
        if(this->elemContainers[i]->render_condition == RenderCondition::SCORE_SUBMISSION_POLICY &&
           (BanchoState::score_submission_policy != ServerPolicy::NO_PREFERENCE || oauth))
            continue;

        if(this->elemContainers[i]->render_condition == RenderCondition::PASSWORD_AUTH && oauth) continue;

        // searching logic happens here:
        // section
        //     content
        //     subsection
        //           content

        // case 1: match in content -> section + subsection + content     -> section + subsection matcher
        // case 2: match in content -> section + content                  -> section matcher
        // if match in section or subsection -> display entire section (disregard content match)
        // matcher is run through all remaining elements at every section + subsection

        if(!search.empty()) {
            const std::string searchTags{SString::to_lower(this->elemContainers[i]->searchTags)};

            // if this is a section
            if(this->elemContainers[i]->type == SECT) {
                bool sectionMatch = false;

                const std::string sectionTitle{SString::to_lower(this->elemContainers[i]->baseElems[0]->getName())};
                sectionTitleMatch = sectionTitle.find(search) != std::string::npos;

                subSectionTitleMatch = false;
                if(inSkipSection) inSkipSection = false;

                for(int s = i + 1; s < this->elemContainers.size(); s++) {
                    if(this->elemContainers[s]->type == SECT)  // stop at next section
                        break;

                    if(!this->elemContainers[s]->searchTags.empty()) {
                        const std::string sTags{SString::to_lower(this->elemContainers[s]->searchTags)};
                        if(sTags.find(search) != std::string::npos) {
                            sectionMatch = true;
                            break;
                        }
                    }

                    for(const auto &element : this->elemContainers[s]->baseElems) {
                        if(!element->getName().empty()) {
                            const std::string tags{SString::to_lower(element->getName())};

                            if(tags.find(search) != std::string::npos) {
                                sectionMatch = true;
                                break;
                            }
                        }
                    }
                }

                inSkipSection = !sectionMatch;
                if(!inSkipSection) inSkipSubSection = false;
            }

            // if this is a subsection
            if(this->elemContainers[i]->type == SUBSECT) {
                bool subSectionMatch = false;

                const std::string subSectionTitle{SString::to_lower(this->elemContainers[i]->baseElems[0]->getName())};
                subSectionTitleMatch =
                    subSectionTitle.find(search) != std::string::npos || searchTags.find(search) != std::string::npos;

                if(inSkipSubSection) inSkipSubSection = false;

                for(int s = i + 1; s < this->elemContainers.size(); s++) {
                    if(this->elemContainers[s]->type == SUBSECT)  // stop at next subsection
                        break;

                    if(!this->elemContainers[s]->searchTags.empty()) {
                        const std::string sTags{SString::to_lower(this->elemContainers[s]->searchTags)};
                        if(sTags.find(search) != std::string::npos) {
                            subSectionMatch = true;
                            break;
                        }
                    }

                    for(const auto &element : this->elemContainers[s]->baseElems) {
                        if(!element->getName().empty()) {
                            const std::string tags{SString::to_lower(element->getName())};

                            if(tags.find(search) != std::string::npos) {
                                subSectionMatch = true;
                                break;
                            }
                        }
                    }
                }

                inSkipSubSection = !subSectionMatch;
            }

            bool inSkipContent = false;
            if(!inSkipSection && !inSkipSubSection) {
                bool contentMatch = false;

                if(this->elemContainers[i]->type > SUBSECT) {
                    for(const auto &element : this->elemContainers[i]->baseElems) {
                        if(!element) continue;
                        if(!element->getName().empty()) {
                            const std::string tags{SString::to_lower(element->getName())};

                            if(tags.find(search) != std::string::npos) {
                                contentMatch = true;
                                break;
                            }
                        }
                    }

                    if(!contentMatch && !searchTags.empty() && searchTags.find(search) != std::string::npos) {
                        contentMatch = true;
                    }
                    // if section or subsection titles match, then include all content of that (sub)section (even if
                    // content doesn't match)
                    inSkipContent = !contentMatch;
                }
            }

            if((inSkipSection || inSkipSubSection || inSkipContent) && !sectionTitleMatch && !subSectionTitleMatch)
                continue;
        }

        // add all elements of the current entry
        {
            // reset button
            if(this->elemContainers[i]->resetButton != nullptr)
                this->options->container.addBaseUIElement(this->elemContainers[i]->resetButton.get());

            // (sub-)elements
            for(auto &element : this->elemContainers[i]->baseElems) {
                this->options->container.addBaseUIElement(element.get());
            }
        }

        // and build the layout

        // if this element is a new section, add even more spacing
        if(i > 0 && this->elemContainers[i]->type == SECT) yCounter += sectionEndSpacing;

        // if this element is a new subsection, add even more spacing
        if(i > 0 && this->elemContainers[i]->type == SUBSECT) yCounter += subsectionEndSpacing;

        const int elementWidth = optionsWidth - 2 * sideMargin - 2 * dpiScale;
        const bool isKeyBindButton = (this->elemContainers[i]->type == BINDBTN);
        const bool isButtonCheckbox = (this->elemContainers[i]->type == CBX_BTN);

        if(this->elemContainers[i]->resetButton != nullptr) {
            CBaseUIButton *resetButton = this->elemContainers[i]->resetButton.get();
            resetButton->setSize(vec2(35, 50) * dpiScale);
            resetButton->setRelPosY(yCounter);
            resetButton->setRelPosX(0);
        }

        for(const auto &e : this->elemContainers[i]->baseElems) {
            e->setSizeY(e->getRelSize().y * dpiScale);
        }

        if(this->elemContainers[i]->baseElems.size() == 1) {
            CBaseUIElement *e = this->elemContainers[i]->baseElems[0].get();

            int sideMarginAdd = 0;
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(e);
            if(labelPointer != nullptr) {
                labelPointer->onResized();  // HACKHACK: framework, setSize*() does not update string metrics
                labelPointer->setSizeToContent(0, 0);
                sideMarginAdd += elementTextStartOffset;
            }

            auto *buttonPointer = dynamic_cast<CBaseUIButton *>(e);
            if(buttonPointer != nullptr)
                buttonPointer->onResized();  // HACKHACK: framework, setSize*() does not update string metrics

            auto *checkboxPointer = dynamic_cast<CBaseUICheckbox *>(e);
            if(checkboxPointer != nullptr) {
                checkboxPointer->onResized();  // HACKHACK: framework, setWidth*() does not update string metrics
                checkboxPointer->setWidthToContent(0);
                if(checkboxPointer->getSize().x > elementWidth)
                    enableHorizontalScrolling = true;
                else
                    e->setSizeX(elementWidth);
            } else
                e->setSizeX(elementWidth);

            e->setRelPosX(sideMargin + sideMarginAdd);
            e->setRelPosY(yCounter);

            yCounter += e->getSize().y;
        } else if(this->elemContainers[i]->baseElems.size() == 2 || isKeyBindButton) {
            CBaseUIElement *e1 = this->elemContainers[i]->baseElems[0].get();
            CBaseUIElement *e2 = this->elemContainers[i]->baseElems[1].get();

            int spacing = 15 * dpiScale;

            int sideMarginAdd = 0;
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(e1);
            if(labelPointer != nullptr) sideMarginAdd += elementTextStartOffset;

            auto *buttonPointer = dynamic_cast<CBaseUIButton *>(e1);
            if(buttonPointer != nullptr)
                buttonPointer->onResized();  // HACKHACK: framework, setSize*() does not update string metrics

            // button-button spacing
            auto *buttonPointer2 = dynamic_cast<CBaseUIButton *>(e2);
            if(buttonPointer != nullptr && buttonPointer2 != nullptr) spacing *= 0.35f;

            if(isKeyBindButton) {
                CBaseUIElement *e3 = this->elemContainers[i]->baseElems[2].get();

                const float dividerMiddle = 5.0f / 8.0f;
                const float dividerEnd = 2.0f / 8.0f;

                e1->setRelPos(sideMargin, yCounter);
                e1->setSizeX(e1->getSize().y);

                e2->setRelPos(sideMargin + e1->getSize().x + 0.5f * spacing, yCounter);
                e2->setSizeX(elementWidth * dividerMiddle - spacing);

                e3->setRelPos(sideMargin + e1->getSize().x + e2->getSize().x + 1.5f * spacing, yCounter);
                e3->setSizeX(elementWidth * dividerEnd - spacing);

                yCounter += e1->getSize().y;
            } else if(isButtonCheckbox) {
                // make checkbox square (why the hell does this always need to be done here?)
                e2->setSizeX(e2->getSize().y);

                // button
                e1->setRelPos(sideMargin, yCounter);
                e1->setSizeX(elementWidth - e2->getSize().x - 2 * spacing);

                //  checkbox
                e2->setRelPos(sideMargin + e1->getSize().x + spacing, yCounter);

                yCounter += e1->getSize().y;
            } else if(labelPointer != nullptr) {
                // Labeled textbox
                e1->setRelPos(sideMargin, yCounter);
                e1->setSizeX(elementWidth);
                yCounter += e1->getSize().y;
                e2->setRelPos(sideMargin, yCounter);
                e2->setSizeX(elementWidth);
                yCounter += e2->getSize().y;
            } else {
                float dividerEnd = 1.0f / 2.0f;
                float dividerBegin = 1.0f - dividerEnd;

                e1->setRelPos(sideMargin + sideMarginAdd, yCounter);
                e1->setSizeX(elementWidth * dividerBegin - spacing);

                e2->setRelPos(sideMargin + e1->getSize().x + 2 * spacing, yCounter);
                e2->setSizeX(elementWidth * dividerEnd - spacing);
                if(this->elemContainers[i]->type == CBX_GROUP)
                    this->updateCheckboxGroupLabel(this->elemContainers[i].get());

                yCounter += e1->getSize().y;
            }
        } else if(this->elemContainers[i]->baseElems.size() == 3) {
            CBaseUIElement *e1 = this->elemContainers[i]->baseElems[0].get();
            CBaseUIElement *e2 = this->elemContainers[i]->baseElems[1].get();
            CBaseUIElement *e3 = this->elemContainers[i]->baseElems[2].get();

            if(this->elemContainers[i]->type == BTN) {
                const int buttonButtonLabelOffset = 10 * dpiScale;

                const int buttonSize = elementWidth / 3 - 2 * buttonButtonLabelOffset;

                auto *button1Pointer = dynamic_cast<CBaseUIButton *>(e1);
                if(button1Pointer != nullptr)
                    button1Pointer->onResized();  // HACKHACK: framework, setSize*() does not update string metrics

                auto *button2Pointer = dynamic_cast<CBaseUIButton *>(e2);
                if(button2Pointer != nullptr)
                    button2Pointer->onResized();  // HACKHACK: framework, setSize*() does not update string metrics

                e1->setSizeX(buttonSize);
                e2->setSizeX(buttonSize);
                e3->setSizeX(buttonSize);

                e1->setRelPos(sideMargin, yCounter);
                e2->setRelPos(e1->getRelPos().x + e1->getSize().x + buttonButtonLabelOffset, yCounter);
                e3->setRelPos(e2->getRelPos().x + e2->getSize().x + buttonButtonLabelOffset, yCounter);
            } else {
                const int labelSliderLabelOffset = 15 * dpiScale;

                // this is a big mess, because some elements rely on fixed initial widths from default strings, combined
                // with variable font dpi on startup, will clean up whenever
                auto *label1Pointer = dynamic_cast<CBaseUILabel *>(e1);
                if(label1Pointer != nullptr) {
                    label1Pointer->onResized();  // HACKHACK: framework, setSize*() does not update string metrics
                    if(this->elemContainers[i]->label1Width > 0.0f)
                        label1Pointer->setSizeX(this->elemContainers[i]->label1Width * dpiScale);
                    else
                        label1Pointer->setSizeX(label1Pointer->getRelSize().x *
                                                (96.0f / this->elemContainers[i]->relSizeDPI) * dpiScale);
                }

                auto *sliderPointer = dynamic_cast<CBaseUISlider *>(e2);
                if(sliderPointer != nullptr) sliderPointer->setBlockSize(20 * dpiScale, 20 * dpiScale);

                auto *label2Pointer = dynamic_cast<CBaseUILabel *>(e3);
                if(label2Pointer != nullptr) {
                    label2Pointer->onResized();  // HACKHACK: framework, setSize*() does not update string metrics
                    label2Pointer->setSizeX(label2Pointer->getRelSize().x *
                                            (96.0f / this->elemContainers[i]->relSizeDPI) * dpiScale);
                }

                int sliderSize = elementWidth - e1->getSize().x - e3->getSize().x;
                if(sliderSize < 100) {
                    enableHorizontalScrolling = true;
                    sliderSize = 100;
                }

                e1->setRelPos(sideMargin + elementTextStartOffset, yCounter);

                e2->setRelPos(e1->getRelPos().x + e1->getSize().x + labelSliderLabelOffset, yCounter);
                e2->setSizeX(sliderSize - 2 * elementTextStartOffset - labelSliderLabelOffset * 2);

                e3->setRelPos(e2->getRelPos().x + e2->getSize().x + labelSliderLabelOffset, yCounter);
            }

            yCounter += e2->getSize().y;
        }

        yCounter += elementSpacing;

        switch(this->elemContainers[i]->type) {
            case SPCR:
                yCounter += spaceSpacing;
                break;
            case SECT:
                yCounter += sectionSpacing;
                break;
            case SUBSECT:
                yCounter += subsectionSpacing;
                break;
            default:
                break;
        }
    }
    // bottom scroll padding: always leave enough room to scroll the last (possibly filtered) option
    // clear of the back button, which is drawn over the bottom of the panel
    this->spacer->setSizeY(Mc::max(240.0f * dpiScale, parent->backButton->getSize().y + 40.0f * dpiScale));
    this->options->container.addBaseUIElement(this->spacer, 0, (float)yCounter);

    this->options->setScrollSizeToContent();
    if(!enableHorizontalScrolling) this->options->scrollToLeft();
    this->options->setHorizontalScrolling(enableHorizontalScrolling);

    this->options->container.addBaseUIElement(this->contextMenu, this->contextMenu->getRelPos());

    this->options->container.update_pos();

    // TODO: wrong? look at button borders when hovering... ew...
    f32 sidebarHeight = this->categories->getSize().y - parent->backButton->getSize().y;
    const f32 minCategoryHeight = 30.f * dpiScale;
    i32 categoryPaddingTopBottom = Mc::clamp<f32>(
        (sidebarHeight - minCategoryHeight * this->categoryButtons.size()) / 2.f, 0.f, sidebarHeight * 0.15f);
    i32 categoryHeight = (sidebarHeight - categoryPaddingTopBottom * 2) / this->categoryButtons.size();
    for(int i = 0; i < this->categoryButtons.size(); i++) {
        CategoryButton *category = this->categoryButtons[i];
        category->onResized();  // HACKHACK: framework, setSize*() does not update string metrics
        category->setRelPosY(categoryPaddingTopBottom + categoryHeight * i);
        category->setSize(this->categories->getSize().x - 1, categoryHeight);
    }
    this->categories->container.update_pos();
    this->categories->setScrollSizeToContent();

    parent->update_pos();

    this->updating_layout = false;
}

UIContextMenu *OptionsOverlayImpl::getContextMenu() { return this->contextMenu; }

void OptionsOverlayImpl::onBack() {
    ui->getNotificationOverlay()->stopWaitingForKey();
    this->save();
    this->setVisibleInt(false, true);
}

void OptionsOverlayImpl::scheduleSearchUpdate() {
    this->updateLayout();
    this->options->scrollToTop();

    if(this->contextMenu->isVisible()) this->contextMenu->setVisible2(false);
}

void OptionsOverlayImpl::askForLoginDetails() {
    this->setVisible(true);
    this->options->scrollToElement(this->sectionGeneral, 0, 100 * Osu::getUIScale());
    if(this->nameTextbox->isVisible()) this->nameTextbox->focus();
}

void OptionsOverlayImpl::updateOsuFolderTextbox(std::string_view newFolder) {
    // don't recurse
    if(this->osuFolderTextbox && this->osuFolderTextbox->getText() != newFolder) {
        this->osuFolderTextbox->stealFocus();  // what's the point of this stealFocus?
        this->osuFolderTextbox->setText(std::string{newFolder});
    }
}

void OptionsOverlayImpl::updateFposuDPI() {
    if(this->dpiTextbox == nullptr) return;

    this->dpiTextbox->stealFocus();

    const std::string_view text = this->dpiTextbox->getText();
    std::string value;
    for(int i = 0; i < text.length(); i++) {
        if(text[i] == ',')
            value.push_back('.');
        else
            value.push_back(text[i]);
    }

    // not a number (or not the player's to set right now): show what it still is instead
    if(!setFromWidget(&cv::fposu_mouse_dpi, value)) this->dpiTextbox->setText(cv::fposu_mouse_dpi.getString());
}

void OptionsOverlayImpl::updateFposuCMper360() {
    if(this->cm360Textbox == nullptr) return;

    this->cm360Textbox->stealFocus();

    const std::string_view text = this->cm360Textbox->getText();
    std::string value;
    for(int i = 0; i < text.length(); i++) {
        if(text[i] == ',')
            value.push_back('.');
        else
            value.push_back(text[i]);
    }

    if(!setFromWidget(&cv::fposu_mouse_cm_360, value)) this->cm360Textbox->setText(cv::fposu_mouse_cm_360.getString());
}

void OptionsOverlayImpl::updateSkinNameLabel() {
    if(this->skinLabel == nullptr) return;

    if(const auto &fallback = cv::skin_fallback.getString(); !fallback.empty()) {
        this->skinLabel->setText(fmt::format("{:s} (+{:s})", cv::skin.getString(), fallback));
    } else {
        this->skinLabel->setText(cv::skin.getString());
    }
    this->skinLabel->setTextColor(Colors::WHITE);
}

void OptionsOverlayImpl::updateNotelockSelectLabel() {
    if(this->notelockSelectLabel == nullptr) return;

    this->notelockSelectLabel->setText(
        this->notelockTypes[Mc::clamp<int>(cv::notelock_type.getInt(), 0, this->notelockTypes.size() - 1)]);
}

void OptionsOverlayImpl::onLanguageSelect() {
    // Just close the language selection menu if it's already open
    if(this->contextMenu->isVisible()) {
        this->contextMenu->setVisible2(false);
        return;
    }

    this->contextMenu->setPos(this->languageSelectButton->getPos());
    this->contextMenu->setRelPos(this->languageSelectButton->getPos());
    this->contextMenu->begin();
    for(const auto lang : i18n::get_available_languages()) {
        this->contextMenu->addButton(std::string(lang.name));
    }
    this->contextMenu->end(false, UIContextMenu::EndStyle{0});
    this->contextMenu->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onLanguageSelected>(this));
}

void OptionsOverlayImpl::onLanguageSelected(std::string_view newLanguage, int /*id*/) {
    // Because we have so many places where the UI only sets its strings once,
    // the simplest way to make locales work is to just restart the entire game.
    //
    // Unless someone is willing to refactor the entire codebase to account for this,
    // and deal with the additional cognitive load when adding any new UI elements,
    // this is how this setting will always be applied.
    //
    // We don't restart on cvar change because there are possibly many places where
    // the cvar could get set (eg when reloading config).
    for(const auto lang : i18n::get_available_languages()) {
        if(lang.name != newLanguage) continue;

        cv::language.setValue(lang.code);
        engine->restart();  // calls onShutdown() which calls save()
        break;
    }
}

void OptionsOverlayImpl::onFullscreenChange(CBaseUICheckbox *checkbox) {
    if(checkbox->isChecked())
        env->enableFullscreen();
    else
        env->disableFullscreen();

    // and update reset button as usual
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(checkbox);
       it != this->uiToOptElemMap.end() && (element = it->second)) {
        this->onResetUpdate(element->resetButton.get());
    }
}

void OptionsOverlayImpl::onDPIScalingChange(CBaseUICheckbox *checkbox) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(checkbox);
       it != this->uiToOptElemMap.end() && (element = it->second)) {
        const float prevUIScale = Osu::getUIScale();
        setFromWidget(&cv::ui_scale_to_dpi, checkbox->isChecked());

        this->onResetUpdate(element->resetButton.get());

        if(Osu::getUIScale() != prevUIScale) this->bDPIScalingScrollToSliderScheduled = true;
    }
}

void OptionsOverlayImpl::openCurrentSkinFolder() {
    auto current_skin = cv::skin.getString();
    if(SString::strcase_equal(current_skin, "default"sv)) {
        env->openFileBrowser(Mc::Paths::materials() + "/default");
    } else {
        std::string neomodSkinFolder = fmt::format("{}/{}", Mc::Paths::skins(), current_skin);
        if(env->directoryExists(neomodSkinFolder)) {
            env->openFileBrowser(neomodSkinFolder);
        } else {
            std::string currentSkinFolder =
                fmt::format("{}{}{}", cv::osu_folder.getString(), cv::osu_folder_sub_skins.getString(), current_skin);
            env->openFileBrowser(currentSkinFolder);
        }
    }
}

void OptionsOverlayImpl::onSkinSelectOpened() {
    // XXX: Instead of a dropdown, we should make a dedicated skin select screen with search bar

    // Just close the skin selection menu if it's already open
    if(this->contextMenu->isVisible()) {
        this->contextMenu->setVisible2(false);
        return;
    }

    if(osu->isSkinLoading()) return;
    if(this->skinFolderEnumHandle.valid()) return;  // we are waiting

    this->skinSelectLocalButton->is_loading = true;

    cv::osu_folder.setValue(this->osuFolderTextbox->getText());
    std::string skinFolder{cv::osu_folder.getString()};
    if(!skinFolder.ends_with('/')) skinFolder.push_back('/');
    skinFolder.append(cv::osu_folder_sub_skins.getString());

    this->skinFolderEnumHandle = Async::submit(
        [skinFolder] {
            std::vector<std::string> skinFolders;
            for(auto &folder : Skin::findFolders(skinFolder)) skinFolders.push_back(std::move(folder.name));
            if(cv::sort_skins_cleaned.getBool()) {
                // Sort skins only by alphanum characters, ignore the others
                Mc::ranges::sort(skinFolders, SString::alnum_comp);
            } else {
                // more stable-like sorting (i.e. "-     Cookiezi" comes before "Cookiezi")
                Mc::ranges::sort(skinFolders, SString::strcase_comp);
            }
            return skinFolders;
        },
        Lane::Background);
}

void OptionsOverlayImpl::onSkinSelectFoldersFinished(const std::vector<std::string> &skinFolders) {
    this->skinSelectLocalButton->is_loading = false;

    if(skinFolders.size() > 0) {
        if(parent->bVisible) {
            this->contextMenu->setPos(this->skinSelectLocalButton->getPos());
            this->contextMenu->setRelPos(this->skinSelectLocalButton->getRelPos());
            this->options->setScrollSizeToContent();
        }

        this->contextMenu->begin(250 * Osu::getUIScale(), false, true);

        constexpr Color fallbackColor = rgb(0xff8800);
        constexpr Color selectedColor = Colors::GREEN;

        const auto &fallbackSkin = cv::skin_fallback.getString();
        CBaseUIButton *buttonDefault = this->contextMenu->addButton("default");
        if(cv::skin.getString() == "default")
            buttonDefault->setTextBrightColor(selectedColor);
        else if(fallbackSkin == "default" || fallbackSkin.empty())
            buttonDefault->setTextBrightColor(fallbackColor);

        for(const auto &skinFolder : skinFolders) {
            if(skinFolder.compare(".") == 0 || skinFolder.compare("..") == 0) continue;

            CBaseUIButton *button = this->contextMenu->addButton(skinFolder);
            if(skinFolder.compare(cv::skin.getString()) == 0)
                button->setTextBrightColor(selectedColor);
            else if(skinFolder.compare(fallbackSkin) == 0)
                button->setTextBrightColor(fallbackColor);
        }
        this->contextMenu->end(false, UIContextMenu::EndStyle{0});
        this->contextMenu->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSkinSelect2>(this));

        if(!parent->bVisible) {
            // Center context menu
            this->contextMenu->setPos(vec2{
                osu->getVirtScreenWidth() / 2.f - this->contextMenu->getSize().x / 2.f,
                osu->getVirtScreenHeight() / 2.f - this->contextMenu->getSize().y / 2.f,
            });
        }
    } else {
        ui->getNotificationOverlay()->addToast(_("Error: Couldn't find any skins"), ToastClr::ERROR);
        this->options->scrollToTop();
        this->fOsuFolderTextboxInvalidAnim = engine->getTime() + 3.0f;
    }
}

void OptionsOverlayImpl::onSkinSelect2(std::string_view skinName, int /*id*/) {
    if(keyboard->isShiftDown()) {
        // shift-click: set/toggle fallback skin
        if(skinName == cv::skin.getString())
            return;  // can't be both primary and fallback

        else if(skinName == "default"sv || skinName == cv::skin_fallback.getString())
            cv::skin_fallback.setValue("");  // toggle off
        else
            cv::skin_fallback.setValue(skinName);

        osu->reloadSkin();
    } else {
        cv::skin.setValue(skinName);
    }
    this->updateSkinNameLabel();
}

void OptionsOverlayImpl::onResolutionSelect() {
    std::vector<ivec2> resolutions{{800, 600},  // 4:3
                                   {1024, 768},  {1152, 864},  {1280, 960},  {1280, 1024}, {1600, 1200}, {1920, 1440},
                                   {2560, 1920}, {1024, 600},  // 16:9 and 16:10
                                   {1280, 720},  {1280, 768},  {1280, 800},  {1360, 768},  {1366, 768},  {1440, 900},
                                   {1600, 900},  {1600, 1024}, {1680, 1050}, {1920, 1080}, {1920, 1200}, {2560, 1440},
                                   {2560, 1600}, {3840, 2160}, {5120, 2880}, {7680, 4320}, {4096, 2160}};  // wtf

    // get custom resolutions
    std::vector<ivec2> customResolutions;
    {
        File customres(Mc::Paths::cfg() + "/customres.cfg");
        for(auto line = customres.readLine(); !line.empty() || customres.canRead(); line = customres.readLine()) {
            if(SString::is_comment(line, "#") || SString::is_comment(line, "//")) continue;  // ignore comments
            if(auto parsed = Parsing::parse_resolution(line); parsed.has_value()) {
                customResolutions.emplace_back(*parsed);
            }
        }
    }

    // native resolution at the end
    const ivec2 nativeResolution = env->getNativeScreenSize();
    if(!Mc::ranges::contains(resolutions, nativeResolution)) resolutions.push_back(nativeResolution);

    // build context menu
    this->contextMenu->begin();
    for(const auto i : resolutions) {
        if(i.x > nativeResolution.x || i.y > nativeResolution.y) continue;

        std::string resolution{fmt::format("{}x{}", i.x, i.y)};
        CBaseUIButton *button = this->contextMenu->addButton(resolution);
        if(this->resolutionLabel != nullptr && resolution == this->resolutionLabel->getText())
            button->setTextBrightColor(Colors::GREEN);
    }
    for(const auto customResolution : customResolutions) {
        this->contextMenu->addButton(fmt::format("{}x{}", customResolution.x, customResolution.y));
    }
    this->contextMenu->end(false, false);
    this->contextMenu->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onResolutionSelect2>(this));

    // reposition context menu
    f32 menu_width = this->contextMenu->getSize().x;
    f32 btn_width = this->resolutionSelectButton->getSize().x;
    f32 menu_offset = btn_width / 2.f - menu_width / 2.f;
    this->contextMenu->setPos(this->resolutionSelectButton->getPos().x + menu_offset,
                              this->resolutionSelectButton->getPos().y);
    this->contextMenu->setRelPos(this->resolutionSelectButton->getRelPos().x + menu_offset,
                                 this->resolutionSelectButton->getRelPos().y);
    this->options->setScrollSizeToContent();
}

void OptionsOverlayImpl::onResolutionSelect2(std::string_view resolution, int /*id*/) {
    const bool win_fs = env->winFullscreened();
    if(win_fs && cv::letterboxing.getBool()) {
        cv::letterboxed_resolution.setValue(resolution);
    } else if(win_fs) {
        cv::resolution.setValue(resolution);
    } else {
        cv::windowed_resolution.setValue(resolution);
    }
}

void OptionsOverlayImpl::onOutputDeviceSelect() {
    // Just close the device selection menu if it's already open
    if(this->contextMenu->isVisible()) {
        this->contextMenu->setVisible2(false);
        return;
    }

    // build context menu
    this->contextMenu->setPos(this->outputDeviceSelectButton->getPos());
    this->contextMenu->setRelPos(this->outputDeviceSelectButton->getRelPos());
    this->contextMenu->begin();
    for(const auto &device : soundEngine->getOutputDevices()) {
        CBaseUIButton *button = this->contextMenu->addButton(device.name);
        if(device.name == soundEngine->getOutputDeviceName()) button->setTextBrightColor(Colors::GREEN);
    }
    this->contextMenu->end(false, true);
    this->contextMenu->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onOutputDeviceSelect2>(this));
    this->options->setScrollSizeToContent();
}

void OptionsOverlayImpl::onOutputDeviceSelect2(std::string_view outputDeviceName, int /*id*/) {
    if(outputDeviceName == soundEngine->getOutputDeviceName()) {
        if(this->outputDeviceLabel != nullptr)
            this->outputDeviceLabel->setText(std::string{soundEngine->getOutputDeviceName()});
        debugLog("SoundEngine::setOutputDevice() \"{:s}\" already is the current device.", outputDeviceName);
        return;
    }

    for(const auto &device : soundEngine->getOutputDevices()) {
        if(device.name != outputDeviceName) continue;

        soundEngine->setOutputDevice(device);
        if((soundEngine->getOutputDriverType() == SoundEngine::OutputDriver::SOLOUD_MA)) {
            if(device.name.find("(Exclusive)") != std::string_view::npos &&
               soundEngine->getOutputDeviceName().find("(Exclusive)") == std::string_view::npos) {
                ui->getNotificationOverlay()->addToast(_("Tried to enable exclusive mode, but couldn't :("),
                                                       ToastClr::ERROR);
            }
        }
        if(this->outputDeviceLabel != nullptr)
            this->outputDeviceLabel->setText(std::string{soundEngine->getOutputDeviceName()});
        this->scheduleLayoutUpdate();
        return;
    }

    debugLog("SoundEngine::setOutputDevice() couldn't find output device \"{:s}\"!", outputDeviceName);
}

void OptionsOverlayImpl::onOutputDeviceChange() {
    if(this->outputDeviceLabel) {
        this->outputDeviceLabel->setText(std::string{soundEngine->getOutputDeviceName()});
    }

    this->onOutputDeviceResetUpdate();
    this->scheduleLayoutUpdate();
}

void OptionsOverlayImpl::onOutputDeviceResetUpdate() {
    if(this->outputDeviceResetButton != nullptr) {
        this->outputDeviceResetButton->setEnabled(soundEngine->getOutputDeviceName() !=
                                                  soundEngine->getDefaultDevice().name);
    }
}

void OptionsOverlayImpl::onLogInClicked(MouseButtonFlags buttons) {
    const bool logging_in = BanchoState::is_logging_in();
    if(flags::has<MouseButtonFlags::MF_LEFT>(buttons) && logging_in) return;
    soundEngine->play(osu->getSkin()->s_menu_hit);

    if(logging_in || BanchoState::is_online() || BanchoState::get_online_status() == OnlineStatus::POLLING) {
        BanchoState::disconnect();
        return;
    }

    const std::string &server = cv::mp_server.getString();
    if(this->should_use_oauth_login()) {
        const Account *account = Accounts::find(server);
        if(!account || account->oauth_token.empty()) {
            BanchoState::endpoint = server;
            BanchoState::game_endpoint = "c." + BanchoState::endpoint;

            crypto::rng::get_rand(BanchoState::oauth_verifier);
            BanchoState::oauth_challenge = crypto::hash::sha256(BanchoState::oauth_verifier);

            auto challenge_b64 = Mc::Net::urlEncode(crypto::conv::encode64(BanchoState::oauth_challenge));
            auto scheme = cv::use_https.getBool() ? "https://" : "http://";
            auto url = fmt::format("{}{}/connect/start?challenge={}&client={}", scheme, BanchoState::endpoint,
                                   challenge_b64, BanchoState::neomod_version);

            env->openURLInDefaultBrowser(url);

            BanchoState::update_online_status(OnlineStatus::POLLING);
            BanchoState::poll_login();
            return;
        }
    } else {
        Account &account = Accounts::get(server);
        account.username = this->nameTextbox->getText();
        const std::string_view password = this->passwordTextbox->getText();
        if(!password.empty() && password != account.password_md5) {
            account.password_md5 = crypto::hash::md5(password).to_chars().string();
        }
        account.oauth_token.clear();  // sanity
        Accounts::save();
        this->passwordTextbox->setText(account.password_md5);
        this->scheduleLayoutUpdate();
    }

    BanchoState::reconnect();
}

void OptionsOverlayImpl::onAccountsClicked() {
    const vec2 below{0.f, this->serverTextbox->getSize().y};
    this->contextMenu->setPos(this->serverTextbox->getPos() + below);
    this->contextMenu->setRelPos(this->serverTextbox->getRelPos() + below);
    this->contextMenu->begin(this->serverTextbox->getSize().x);
    for(const Account &account : Accounts::get_all()) {
        CBaseUIButton *button = this->contextMenu->addRemovableButton(
            account.username.empty() ? account.server : fmt::format("{} ({})", account.server, account.username));
        button->setName(account.server);
        if(account.server == cv::mp_server.getString()) button->setTextBrightColor(Colors::GREEN);
    }
    this->contextMenu->end(false, false);
    this->contextMenu->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onAccountSelected>(this));
    this->contextMenu->setRemoveCallback(SA::MakeDelegate<&OptionsOverlayImpl::onAccountRemoved>(this));
    this->options->setScrollSizeToContent();
}

void OptionsOverlayImpl::applyServerText() {
    const auto server_text{this->serverTextbox->getText()};
    if(cv::mp_server.getString() == server_text) return;

    if(BanchoState::get_online_status() != OnlineStatus::LOGGED_OUT) BanchoState::disconnect();
    cv::mp_server.setValue(server_text);
    if(const Account *account = Accounts::find(server_text)) {
        this->nameTextbox->setText(account->username);
        this->passwordTextbox->setText(account->password_md5);
    } else {
        this->passwordTextbox->setText("");
    }
    this->update_login_button();
    this->scheduleLayoutUpdate();  // toggle user/pass fields based on oauthness
}

void OptionsOverlayImpl::setServer(std::string_view server) {
    this->serverTextbox->setText(std::string{server});
    this->applyServerText();
}

void OptionsOverlayImpl::onAccountSelected(std::string_view server, int /*id*/) { this->setServer(server); }

void OptionsOverlayImpl::onAccountRemoved(std::string_view server, int /*id*/) {
    if(server == cv::mp_server.getString()) this->passwordTextbox->setText("");
    Accounts::remove(server);
    Accounts::save();
    this->scheduleLayoutUpdate();
}

void OptionsOverlayImpl::onNotelockSelect() {
    // build context menu
    this->contextMenu->setPos(this->notelockSelectButton->getPos());
    this->contextMenu->setRelPos(this->notelockSelectButton->getRelPos());
    this->contextMenu->begin(this->notelockSelectButton->getSize().x);
    {
        for(int i = 0; i < this->notelockTypes.size(); i++) {
            CBaseUIButton *button = this->contextMenu->addButton(this->notelockTypes[i], i);
            if(i == cv::notelock_type.getInt()) button->setTextBrightColor(Colors::GREEN);
        }
    }
    this->contextMenu->end(false, false);
    this->contextMenu->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onNotelockSelect2>(this));
    this->options->setScrollSizeToContent();
}

void OptionsOverlayImpl::onNotelockSelect2(std::string_view /*notelockType*/, int id) {
    cv::notelock_type.setValue(id);
    this->updateNotelockSelectLabel();

    // and update the reset button as usual
    this->onNotelockSelectResetUpdate();
}

void OptionsOverlayImpl::onNotelockSelectResetClicked() {
    if(this->notelockTypes.size() > 1 && (size_t)cv::notelock_type.getDefaultFloat() < this->notelockTypes.size())
        this->onNotelockSelect2(this->notelockTypes[(size_t)cv::notelock_type.getDefaultFloat()],
                                (int)cv::notelock_type.getDefaultFloat());
}

void OptionsOverlayImpl::onNotelockSelectResetUpdate() {
    if(this->notelockSelectResetButton != nullptr)
        this->notelockSelectResetButton->setEnabled(cv::notelock_type.getInt() !=
                                                    (int)cv::notelock_type.getDefaultFloat());
}

void OptionsOverlayImpl::addStartupChoice(const std::string &text, ConVar *cvar,
                                          std::vector<Mc::Startup::Choice> choices, std::string_view inEffect,
                                          bool switched) {
    if(choices.empty()) return;
    OptionsElement *element = this->addButton(text, "", false, cvar);
    auto *button = static_cast<CBaseUIButton *>(element->baseElems[0].get());
    button->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onStartupChoiceSelect>(this));
    // the search finds the row by its convar too
    element->baseElems[1]->setName(std::string{cvar->getName()});
    this->startupChoices.push_back({.cvar = cvar,
                                    .choices = std::move(choices),
                                    .inEffect = std::string{inEffect},
                                    .startValue = cvar->getString(),
                                    .switched = switched,
                                    .button = button,
                                    .label = static_cast<CBaseUILabel *>(element->baseElems[1].get())});
    this->updateStartupChoiceLabels();
}

void OptionsOverlayImpl::onStartupChoiceSelect(CBaseUIButton *button) {
    const auto it = Mc::ranges::find(this->startupChoices, button, &StartupChoice::button);
    if(it == this->startupChoices.end()) return;
    this->openStartupChoice = it - this->startupChoices.begin();

    this->contextMenu->setPos(button->getPos());
    this->contextMenu->setRelPos(button->getRelPos());
    this->contextMenu->begin(button->getSize().x);
    for(int i = 0; i < static_cast<int>(it->choices.size()); i++) {
        CBaseUIButton *item = this->contextMenu->addButton(it->choices[i].name, i);
        if(SString::strcase_equal(it->choices[i].value, it->cvar->getString())) item->setTextBrightColor(Colors::GREEN);
    }
    this->contextMenu->end(false, false);
    this->contextMenu->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onStartupChoiceSelected>(this));
    this->options->setScrollSizeToContent();
}

void OptionsOverlayImpl::onStartupChoiceSelected(std::string_view /*name*/, int id) {
    const StartupChoice &choice = this->startupChoices[this->openStartupChoice];
    const std::string_view value = choice.choices[id].value;
    if(SString::strcase_equal(value, choice.cvar->getString())) return;
    choice.cvar->setValue(value);
    this->updateStartupChoiceLabels();

    // nothing to announce if the next start would be like this one
    if(SString::strcase_equal(value, choice.startValue) || SString::strcase_equal(value, choice.inEffect)) return;

    if(choice.switched) {
        // a restart would pass the launch option on
        ui->getNotificationOverlay()->addToast(
            _("A launch option overrides this setting, it takes effect once the game is started without it."),
            ToastClr::INFO);
        return;
    }
    ui->getNotificationOverlay()
        ->addToast(_("This takes effect after a restart, click here to restart now."), ToastClr::INFO,
                   [] { engine->restart(); })
        .detach();
}

void OptionsOverlayImpl::updateStartupChoiceLabels() {
    for(const auto &choice : this->startupChoices) {
        std::string name = Mc::Startup::choiceName(choice.choices, choice.cvar->getString());
        // the automatic choice says what it came to
        if(SString::strcase_equal(choice.cvar->getString(), choice.choices.front().value)) {
            name = fmt::format("{} ({})", name, Mc::Startup::choiceName(choice.choices, choice.inEffect));
        }
        choice.label->setText(name);
    }
}

void OptionsOverlayImpl::onCheckboxGroupSelect(CBaseUIButton *button) {
    const auto it = this->uiToOptElemMap.find(button);
    if(it == this->uiToOptElemMap.end()) return;
    this->openMenuElement = it->second;

    this->contextMenu->setPos(button->getPos());
    this->contextMenu->setRelPos(button->getRelPos());
    this->contextMenu->begin(button->getSize().x);
    for(int i = 0; const auto &item : this->openMenuElement->groupItems) {
        this->contextMenu->addCheckbox(item.label, item.cvar->getBool(), i++)->setTooltipText(item.tooltip);
    }
    this->contextMenu->end(false, false);
    this->contextMenu->setToggleCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxGroupToggled>(this));
    this->options->setScrollSizeToContent();
}

void OptionsOverlayImpl::onCheckboxGroupToggled(int id, bool checked) {
    setFromWidget(this->openMenuElement->groupItems[id].cvar, checked);
    this->updateCheckboxGroupLabel(this->openMenuElement);
    this->onResetUpdate(this->openMenuElement->resetButton.get());
    this->scheduleLayoutUpdate();
}

void OptionsOverlayImpl::updateCheckboxGroupLabel(OptionsElement *group) {
    std::string text;
    for(const auto &item : group->groupItems) {
        if(!item.cvar->getBool()) continue;
        if(!text.empty()) text += ", ";
        text += item.label;
    }
    if(text.empty()) text = _("Off");
    // the menu shows what doesn't fit
    auto *label = static_cast<CBaseUILabel *>(group->baseElems[1].get());
    label->setText(label->getFont()->ellipsize(std::move(text), label->getSize().x));
}

void OptionsOverlayImpl::onChoiceSelect(CBaseUIButton *button) {
    const auto it = this->uiToOptElemMap.find(button);
    if(it == this->uiToOptElemMap.end()) return;
    this->openMenuElement = it->second;

    this->contextMenu->setPos(button->getPos());
    this->contextMenu->setRelPos(button->getRelPos());
    this->contextMenu->begin(button->getSize().x);
    for(int i = 0; const auto &choice : this->openMenuElement->choices) {
        CBaseUIButton *item = this->contextMenu->addButton(choice.name, i++);
        if(choice.value == this->openMenuElement->cvar->getString()) item->setTextBrightColor(Colors::GREEN);
    }
    this->contextMenu->end(false, false);
    this->contextMenu->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onChoiceSelected>(this));
    this->options->setScrollSizeToContent();
}

void OptionsOverlayImpl::onChoiceSelected(std::string_view /*name*/, int id) {
    setFromWidget(this->openMenuElement->cvar, this->openMenuElement->choices[id].value);
    this->updateChoiceLabel(this->openMenuElement);
    this->onResetUpdate(this->openMenuElement->resetButton.get());
}

void OptionsOverlayImpl::updateChoiceLabel(OptionsElement *element) {
    static_cast<CBaseUILabel *>(element->baseElems[1].get())
        ->setText(Mc::Startup::choiceName(element->choices, element->cvar->getString()));
}

bool OptionsOverlayImpl::isAnyStatisticDrawn() const {
    return Mc::ranges::any_of(this->statisticsGroup->groupItems,
                              [](const CheckboxGroupItem &item) { return item.cvar->getBool(); });
}

void OptionsOverlayImpl::onCheckboxChangeWithLayoutUpdate(CBaseUICheckbox *checkbox) {
    this->onCheckboxChange(checkbox);
    if(!this->updating_layout) this->scheduleLayoutUpdate();
}

#define DO_UPDATE_LAYOUT_CHECK(slider__)                               \
    if(!this->updating_layout && !(slider__)->isBusy() &&              \
       static_cast<UISlider *>(slider__)->getUpdateRelPosOnChange()) { \
        this->scheduleLayoutUpdate();                                  \
    }

void OptionsOverlayImpl::onCheckboxChange(CBaseUICheckbox *checkbox) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(checkbox);
       it != this->uiToOptElemMap.end() && (element = it->second)) {
        if(element->cvar) {
            setFromWidget(element->cvar, checkbox->isChecked());
        }

        this->onResetUpdate(element->resetButton.get());
    }
}

void OptionsOverlayImpl::onSliderChange(CBaseUISlider *slider) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        setFromWidget(element->cvar,
                      std::round(slider->getFloat() * 100.0f) / 100.0f);  // round to 2 decimal places
        if(element->baseElems.size() == 3) {
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            labelPointer->setText(element->cvar->getString());
        }

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onFPSSliderChange(CBaseUISlider *slider) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        if(slider->getFloat() < 60.f) {
            setFromWidget(element->cvar, 0.f);
            if(element->baseElems.size() == 3) {
                auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
                labelPointer->setText("∞"s);
            }
        } else {
            setFromWidget(element->cvar, std::round(slider->getFloat()));  // round to int
            if(element->baseElems.size() == 3) {
                auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
                labelPointer->setText(element->cvar->getString());
            }
        }

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onSliderChangeOneDecimalPlace(CBaseUISlider *slider) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        setFromWidget(element->cvar, std::round(slider->getFloat() * 10.0f) / 10.0f);  // round to 1 decimal place
        if(element->baseElems.size() == 3) {
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            labelPointer->setText(element->cvar->getString());
        }

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onSliderChangeTwoDecimalPlaces(CBaseUISlider *slider) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        setFromWidget(element->cvar,
                      std::round(slider->getFloat() * 100.0f) / 100.0f);  // round to 2 decimal places
        if(element->baseElems.size() == 3) {
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            labelPointer->setText(element->cvar->getString());
        }

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onSliderChangeOneDecimalPlaceMeters(CBaseUISlider *slider) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        setFromWidget(element->cvar, std::round(slider->getFloat() * 10.0f) / 10.0f);  // round to 1 decimal place
        if(element->baseElems.size() == 3) {
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            labelPointer->setText(fmt::format("{:.1f} m", element->cvar->getFloat()));
        }

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onSliderChangeInt(CBaseUISlider *slider) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        setFromWidget(element->cvar, std::round(slider->getFloat()));  // round to int
        if(element->baseElems.size() == 3) {
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            labelPointer->setText(element->cvar->getString());
        }

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onSliderChangeIntMS(CBaseUISlider *slider) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        setFromWidget(element->cvar, std::round(slider->getFloat()));  // round to int
        if(element->baseElems.size() == 3) {
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            std::string text = element->cvar->getString();
            text.append(" ms");
            labelPointer->setText(std::move(text));
        }

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onSliderChangeFloatMS(CBaseUISlider *slider) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        setFromWidget(element->cvar, slider->getFloat());
        if(element->baseElems.size() == 3) {
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            std::string text = fmt::format("{}", (int)std::round(element->cvar->getFloat() * 1000.0f));
            text.append(" ms");
            labelPointer->setText(std::move(text));
        }

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onSliderChangePercent(CBaseUISlider *slider) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        setFromWidget(element->cvar, std::round(slider->getFloat() * 100.0f) / 100.0f);
        if(element->baseElems.size() == 3) {
            int percent = std::round(element->cvar->getFloat() * 100.0f);

            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            labelPointer->setText(fmt::format("{}%", percent));
        }

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onKeyBindingButtonPressed(CBaseUIButton *button) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(button); it != this->uiToOptElemMap.end() && (element = it->second)) {
        this->waitingKey = element->cvar;
        this->bWaitingKeyDisallowsLeftClick =
            !(dynamic_cast<KeyBindButton *>(button)->isLeftMouseClickBindingAllowed());

        const bool waitForKey = true;
        auto notificationText = tformat("Press new key for {}:", button->getText());
        ui->getNotificationOverlay()->addNotification(notificationText, Colors::WHITE, waitForKey);
    }
}

void OptionsOverlayImpl::onKeyUnbindButtonPressed(CBaseUIButton *button) {
    soundEngine->play(osu->getSkin()->s_check_off);

    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(button); it != this->uiToOptElemMap.end() && (element = it->second)) {
        element->cvar->setValue(0.0f);
    }
}

void OptionsOverlayImpl::onKeyBindingsResetAllPressed(CBaseUIButton * /*button*/) {
    this->iNumResetAllKeyBindingsPressed++;

    const int numRequiredPressesUntilReset = 4;
    const int remainingUntilReset = numRequiredPressesUntilReset - this->iNumResetAllKeyBindingsPressed;

    if(this->iNumResetAllKeyBindingsPressed > (numRequiredPressesUntilReset - 1)) {
        this->iNumResetAllKeyBindingsPressed = 0;

        for(auto *bind : OsuKeyBinds::getAll()) {
            bind->reset();
        }

        this->scheduleLayoutUpdate();

        ui->getNotificationOverlay()->addNotification(_("All key bindings have been reset."), Colors::GREEN);
    } else {
        if(remainingUntilReset > 1)
            ui->getNotificationOverlay()->addNotification(
                tformat("Press {:d} more times to confirm.", remainingUntilReset));
        else
            ui->getNotificationOverlay()->addNotification(
                tformat("Press {:d} more time to confirm!", remainingUntilReset), rgb(0xffff00));
    }
}

void OptionsOverlayImpl::onSliderChangeSliderQuality(CBaseUISlider *slider) {
    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        setFromWidget(element->cvar,
                      std::round(slider->getFloat() * 100.0f) / 100.0f);  // round to 2 decimal places
        if(element->baseElems.size() == 3) {
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());

            int percent = std::round((slider->getPercent()) * 100.0f);
            labelPointer->setText(fmt::format("{}{}", percent, percent > 49 ? " !" : ""));
        }

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onSliderChangeLetterboxingOffset(CBaseUISlider *slider) {
    this->bLetterboxingOffsetUpdateScheduled = true;

    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        const float newValue = std::round(slider->getFloat() * 100.0f) / 100.0f;

        if(element->baseElems.size() == 3) {
            const int percent = std::round(newValue * 100.0f);

            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            labelPointer->setText(fmt::format("{}%", percent));
        }

        this->letterboxingOffsetResetButton = element->resetButton.get();  // HACKHACK: disgusting

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onSliderChangeUIScale(CBaseUISlider *slider) {
    // a forced value only shows on the (locked) slider: written later, it would become the client's own
    if(cv::ui_scale.getMaster() == CvarEditor::CLIENT) this->bUIScaleChangeScheduled = true;

    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        const float newValue = std::round(slider->getFloat() * 100.0f) / 100.0f;

        if(element->baseElems.size() == 3) {
            const int percent = std::round(newValue * 100.0f);

            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            labelPointer->setText(fmt::format("{}%", percent));
        }

        this->uiScaleResetButton = element->resetButton.get();  // HACKHACK: disgusting

        this->onResetUpdate(element->resetButton.get());
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onASIOBufferChange(CBaseUISlider *slider) {
    if(!soundEngine->isASIO()) return;
    if(!this->updating_layout) this->bASIOBufferChangeScheduled = true;

    // the device's reported output latency once the slider is at the size in use, otherwise an estimate for the size
    // it's being moved to (the driver may round that; the rate is what the device is running at)
    const double rate = cv::snd_freq.getDouble() > 0.0 ? cv::snd_freq.getDouble() : 44100.0;
    double latency = 1000.0 * slider->getInt() / rate;
    if(const auto frames = soundEngine->getOutputLatency();
       frames.has_value() && slider->getInt() == cv::asio_buffer_size.getInt())
        latency = 1000.0 * frames.value() / rate;

    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        if(element->baseElems.size() == 3) {
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            if(labelPointer) {
                std::string text = fmt::format("{:.1f} ms", latency);
                labelPointer->setText(std::move(text));
            }
        }

        this->asioBufferSizeResetButton = element->resetButton.get();  // HACKHACK: disgusting
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onWASAPIBufferChange(CBaseUISlider *slider) {
    if(!this->updating_layout) this->bWASAPIBufferChangeScheduled = true;

    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        if(element->baseElems.size() == 3) {
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            if(labelPointer) {
                std::string text = fmt::format("{}", (int)std::round(slider->getFloat() * 1000.0f));
                text.append(" ms");
                labelPointer->setText(std::move(text));
            }
        }

        this->wasapiBufferSizeResetButton = element->resetButton.get();  // HACKHACK: disgusting
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onWASAPIPeriodChange(CBaseUISlider *slider) {
    if(!this->updating_layout) this->bWASAPIPeriodChangeScheduled = true;

    OptionsElement *element = nullptr;
    if(const auto &it = this->uiToOptElemMap.find(slider); it != this->uiToOptElemMap.end() && (element = it->second)) {
        if(element->baseElems.size() == 3) {
            auto *labelPointer = dynamic_cast<CBaseUILabel *>(element->baseElems[2].get());
            if(labelPointer) {
                std::string text = fmt::format("{}", (int)std::round(slider->getFloat() * 1000.0f));
                text.append(" ms");
                labelPointer->setText(std::move(text));
            }
        }

        this->wasapiPeriodSizeResetButton = element->resetButton.get();  // HACKHACK: disgusting
        DO_UPDATE_LAYOUT_CHECK(slider);
    }
}

void OptionsOverlayImpl::onLoudnessNormalizationToggle(CBaseUICheckbox *checkbox) {
    this->onCheckboxChange(checkbox);

    if(cv::normalize_loudness.getBool()) {
        VolNormalization::start_calc(db->loudness_to_calc);
    } else {
        VolNormalization::abort();
    }
}

void OptionsOverlayImpl::onModChangingToggle(CBaseUICheckbox *checkbox) {
    this->onCheckboxChange(checkbox);
    ui->getModSelector()->updateButtons();
    osu->updateMods();
}

void OptionsOverlayImpl::onHighQualitySlidersCheckboxChange(CBaseUICheckbox *checkbox) {
    this->onCheckboxChange(checkbox);

    // special case: if the checkbox is clicked and enabled via the UI, force set the quality to 100
    if(checkbox->isChecked()) this->sliderQualitySlider->setValue(1.0f, false);
}

void OptionsOverlayImpl::onHighQualitySlidersConVarChange(float newValue) {
    // reset value if disabled
    if(newValue <= 0) cv::options_slider_quality.setValue(cv::options_slider_quality.getDefaultDouble());
    this->scheduleLayoutUpdate();
}

void OptionsOverlayImpl::resetSearch() {
    this->search->clear();
    this->scheduleSearchUpdate();
}

void OptionsOverlayImpl::onCategoryClicked(CategoryButton *button) {
    // reset search
    this->resetSearch();

    // scroll to category
    this->options->scrollToElement(button->getSection(), 0, 100 * Osu::getUIScale());
}

void OptionsOverlayImpl::onResetUpdate(ResetButton *resbtn) {
    if(resbtn == nullptr) return;

    OptionsElement *optelem = resbtn->elemContainer;
    switch(optelem->type) {
        case CBX:
            resbtn->setEnabled(optelem->cvar->getBool() != (bool)optelem->cvar->getDefaultDouble());
            break;
        case SLDR:
            resbtn->setEnabled(optelem->cvar->getDouble() != optelem->cvar->getDefaultDouble());
            break;
        case CHOICE:
            resbtn->setEnabled(optelem->cvar->getString() != optelem->cvar->getDefaultString());
            break;
        case CBX_GROUP:
            resbtn->setEnabled(Mc::ranges::any_of(optelem->groupItems, [](const CheckboxGroupItem &item) {
                return item.cvar->getMaster() == CvarEditor::CLIENT &&
                       item.cvar->getBool() != (bool)item.cvar->getDefaultDouble();
            }));
            break;
        case BINDBTN: {
            const auto binds = OsuKeyBinds::getAll();
            if(const auto &it = Mc::ranges::find(binds, optelem->cvar, &OsuKeyBinds::Bind::cvar); it != binds.end()) {
                resbtn->setEnabled(!(*it)->isDefault());
            }
            break;
        }
        default:
            break;
    }
}

void OptionsOverlayImpl::applyForcedCvarLocks() {
    for(auto &e : this->elemContainers) {
        if(e->cvar == nullptr) continue;
        const bool nowLocked = (e->cvar->getMaster() != CvarEditor::CLIENT);
        if(nowLocked == e->cvarLocked) continue;  // no transition

        for(auto &elem : e->baseElems) elem->setEnabled(!nowLocked);
        e->cvarLocked = nowLocked;
    }

    // and the checkboxes of an open checkbox group
    if(this->openMenuElement == nullptr || !this->contextMenu->isVisible()) return;
    for(auto *elem : this->contextMenu->container.getElements()) {
        if(auto *checkbox = dynamic_cast<UIContextMenuCheckbox *>(elem)) {
            const ConVar *cvar = this->openMenuElement->groupItems[checkbox->getID()].cvar;
            checkbox->setEnabled(cvar->getMaster() == CvarEditor::CLIENT);
        }
    }
}

void OptionsOverlayImpl::pushForcedCvarTooltipIfHovered() {
    if(!this->options->getRect().contains(mouse->getPos())) return;

    // an open menu covers the rows beneath it
    if(this->contextMenu->isVisible() && this->contextMenu->getRect().contains(mouse->getPos())) {
        for(auto *elem : this->contextMenu->container.getElements()) {
            auto *checkbox = dynamic_cast<UIContextMenuCheckbox *>(elem);
            if(checkbox == nullptr || checkbox->isEnabled() || !checkbox->getRect().contains(mouse->getPos())) continue;
            pushForcedCvarTooltip(this->openMenuElement->groupItems[checkbox->getID()].cvar);
            break;
        }
        return;
    }

    for(const auto &e : this->elemContainers) {
        if(!e->cvarLocked) continue;
        for(const auto &elem : e->baseElems) {
            if(!elem->isVisible() || !elem->getRect().contains(mouse->getPos())) continue;
            pushForcedCvarTooltip(e->cvar);
            return;
        }
    }
}

void OptionsOverlayImpl::onResetClicked(ResetButton *resbtn) {
    if(resbtn == nullptr) return;

    OptionsElement *optelem = resbtn->elemContainer;
    switch(optelem->type) {
        case CBX:
            for(const auto &e : optelem->baseElems) {
                auto *checkboxPointer = dynamic_cast<CBaseUICheckbox *>(e.get());
                if(checkboxPointer != nullptr) checkboxPointer->setChecked((bool)optelem->cvar->getDefaultDouble());
            }
            break;
        case CBX_GROUP:
            for(const auto &item : optelem->groupItems) setFromWidget(item.cvar, (bool)item.cvar->getDefaultDouble());
            this->updateCheckboxGroupLabel(optelem);
            this->scheduleLayoutUpdate();
            break;
        case CHOICE:
            setFromWidget(optelem->cvar, optelem->cvar->getDefaultString());
            this->updateChoiceLabel(optelem);
            break;
        case SLDR:
            if(optelem->baseElems.size() == 3) {
                auto *sliderPointer = dynamic_cast<CBaseUISlider *>(optelem->baseElems[1].get());
                if(sliderPointer != nullptr) {
                    sliderPointer->setValue(static_cast<float>(optelem->cvar->getDefaultDouble()), false);
                    sliderPointer->fireChangeCallback();
                }
            }
            break;
        case BINDBTN: {
            const auto binds = OsuKeyBinds::getAll();
            if(const auto &it = Mc::ranges::find(binds, optelem->cvar, &OsuKeyBinds::Bind::cvar); it != binds.end()) {
                (*it)->reset();
            }
        } break;
        default:
            break;
    }

    this->onResetUpdate(resbtn);
}

void OptionsOverlayImpl::onResetEverythingClicked(CBaseUIButton * /*button*/) {
    this->iNumResetEverythingPressed++;

    const int numRequiredPressesUntilReset = 4;
    const int remainingUntilReset = numRequiredPressesUntilReset - this->iNumResetEverythingPressed;

    if(this->iNumResetEverythingPressed > (numRequiredPressesUntilReset - 1)) {
        this->iNumResetEverythingPressed = 0;

        // reset all settings
        for(const auto &element : this->elemContainers) {
            ResetButton *resetButton = element->resetButton.get();
            if(resetButton != nullptr && resetButton->isEnabled()) resetButton->click();
        }
        ui->getPresentTestScreen()->resetSettings();

        ui->getNotificationOverlay()->addNotification(_("All settings have been reset."), Colors::GREEN);
    } else {
        if(remainingUntilReset > 1)
            ui->getNotificationOverlay()->addNotification(
                tformat("Press {:d} more times to confirm.", remainingUntilReset));
        else
            ui->getNotificationOverlay()->addNotification(
                tformat("Press {:d} more time to confirm!", remainingUntilReset), rgb(0xffff00));
    }
}

void OptionsOverlayImpl::addSpacer() { this->elemContainers.emplace_back(new OptionsElement{SPCR}); }

CBaseUILabel *OptionsOverlayImpl::addSection(const std::string &text) {
    auto *label = new CBaseUILabel(0, 0, this->options->getSize().x, 25, text, text);
    // label->setTextColor(rgb(0x58dafe));
    label->setFont(osu->getTitleFont());
    label->setSizeToContent(0, 0);
    label->setTextJustification(TEXT_JUSTIFICATION::RIGHT);
    label->setDrawFrame(false);
    label->setDrawBackground(false);
    this->options->container.addBaseUIElement(label);

    auto e = std::make_unique<OptionsElement>(SECT);
    e->baseElems.emplace_back(label);
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[label] = last.get();

    return label;
}

CBaseUILabel *OptionsOverlayImpl::addSubSection(const std::string &text, const std::string &searchTags) {
    auto *label = new CBaseUILabel(0, 0, this->options->getSize().x, 25, text, text);
    label->setFont(osu->getSubTitleFont());
    label->setSizeToContent(0, 0);
    label->setDrawFrame(false);
    label->setDrawBackground(false);
    this->options->container.addBaseUIElement(label);

    auto e = std::make_unique<OptionsElement>(SUBSECT);
    e->baseElems.emplace_back(label);
    e->searchTags = searchTags;
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[label] = last.get();

    return label;
}

CBaseUILabel *OptionsOverlayImpl::addLabel(const std::string &text) {
    auto *label = new CBaseUILabel(0, 0, this->options->getSize().x, 25, text, text);
    label->setSizeToContent(0, 0);
    label->setDrawFrame(false);
    label->setDrawBackground(false);
    this->options->container.addBaseUIElement(label);

    auto e = std::make_unique<OptionsElement>(LABEL);
    e->baseElems.emplace_back(label);
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[label] = last.get();

    return label;
}

UIButton *OptionsOverlayImpl::addButton(const std::string &text, ConVar *cvar) {
    auto *button = new UIButton(0, 0, this->options->getSize().x, 50, text, text);
    button->setColor(rgb(0x0c7c99));
    button->setUseDefaultSkin();
    this->options->container.addBaseUIElement(button);

    auto e = std::make_unique<OptionsElement>(BTN);
    e->baseElems.emplace_back(button);
    e->cvar = cvar;
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[button] = last.get();

    return button;
}

OptionsElement *OptionsOverlayImpl::addButton(const std::string &text, const std::string &labelText,
                                              bool withResetButton, ConVar *cvar) {
    auto *button = new UIButton(0, 0, this->options->getSize().x, 50, text, text);
    button->setColor(rgb(0x0c7c99));
    button->setUseDefaultSkin();
    this->options->container.addBaseUIElement(button);

    auto *label = new CBaseUILabel(0, 0, this->options->getSize().x, 50, labelText, labelText);
    label->setDrawFrame(false);
    label->setDrawBackground(false);
    this->options->container.addBaseUIElement(label);

    auto e = std::make_unique<OptionsElement>(BTN);
    if(withResetButton) {
        e->resetButton = std::make_unique<ResetButton>(e.get(), 0.f, 0.f, 35.f, 50.f, "", "");
    }
    e->cvar = cvar;
    e->baseElems.emplace_back(button);
    e->baseElems.emplace_back(label);
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[button] = last.get();
    this->uiToOptElemMap[label] = last.get();

    return this->elemContainers.back().get();
}

OptionsElement *OptionsOverlayImpl::addButtonButton(const std::string &text1, const std::string &text2, ConVar *cvar) {
    auto *button = new UIButton(0, 0, this->options->getSize().x, 50, text1, text1);
    button->setColor(rgb(0x0c7c99));
    button->setUseDefaultSkin();
    this->options->container.addBaseUIElement(button);

    auto *button2 = new UIButton(0, 0, this->options->getSize().x, 50, text2, text2);
    button2->setColor(rgb(0x0c7c99));
    button2->setUseDefaultSkin();
    this->options->container.addBaseUIElement(button2);

    auto e = std::make_unique<OptionsElement>(BTN);
    e->cvar = cvar;
    e->baseElems.emplace_back(button);
    e->baseElems.emplace_back(button2);
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[button] = last.get();
    this->uiToOptElemMap[button2] = last.get();

    return this->elemContainers.back().get();
}

OptionsElement *OptionsOverlayImpl::addButtonButtonLabel(const std::string &text1, const std::string &text2,
                                                         const std::string &labelText, bool withResetButton,
                                                         ConVar *cvar) {
    auto *button = new UIButton(0, 0, this->options->getSize().x, 50, text1, text1);
    button->setColor(rgb(0x0c7c99));
    button->setUseDefaultSkin();
    this->options->container.addBaseUIElement(button);

    auto *button2 = new UIButton(0, 0, this->options->getSize().x, 50, text2, text2);
    button2->setColor(rgb(0x0c7c99));
    button2->setUseDefaultSkin();
    this->options->container.addBaseUIElement(button2);

    auto *label = new UILabel(0, 0, this->options->getSize().x, 50, labelText, labelText);
    label->setDrawFrame(false);
    label->setDrawBackground(false);
    this->options->container.addBaseUIElement(label);

    auto e = std::make_unique<OptionsElement>(BTN);
    if(withResetButton) {
        e->resetButton = std::make_unique<ResetButton>(e.get(), 0.f, 0.f, 35.f, 50.f, "", "");
    }
    e->cvar = cvar;
    e->baseElems.emplace_back(button);
    e->baseElems.emplace_back(button2);
    e->baseElems.emplace_back(label);
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[button] = last.get();
    this->uiToOptElemMap[button2] = last.get();
    this->uiToOptElemMap[label] = last.get();

    return this->elemContainers.back().get();
}

KeyBindButton *OptionsOverlayImpl::addKeyBindButton(const std::string &text, OsuKeyBinds::Bind *bind) {
    /// UString unbindIconString; unbindIconString.insert(0, Icons::UNDO);
    auto *unbindButton = new UIButton(0, 0, this->options->getSize().x, 50, text, "");
    unbindButton->setTooltipText(_("Unbind"));
    unbindButton->setColor(rgba(0xd90000, 0x77));
    unbindButton->setUseDefaultSkin();
    unbindButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onKeyUnbindButtonPressed>(this));
    /// unbindButton->setFont(osu->getFontIcons());
    this->options->container.addBaseUIElement(unbindButton);

    auto *bindButton = new KeyBindButton(0, 0, this->options->getSize().x, 50, text, text);
    bindButton->setColor(rgb(0x0c7c99));
    bindButton->setUseDefaultSkin();
    bindButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onKeyBindingButtonPressed>(this));
    this->options->container.addBaseUIElement(bindButton);

    auto *label = new OptionsMenuKeyBindLabel(0, 0, this->options->getSize().x, 50, "", "", bind, bindButton);
    label->setDrawFrame(false);
    label->setDrawBackground(false);
    this->options->container.addBaseUIElement(label);

    auto e = std::make_unique<OptionsElement>(BINDBTN);
    e->resetButton = std::make_unique<ResetButton>(e.get(), 0.f, 0.f, 35.f, 50.f, "", "");
    e->resetButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onResetClicked>(this));
    e->baseElems.emplace_back(unbindButton);
    e->baseElems.emplace_back(bindButton);
    e->baseElems.emplace_back(label);
    e->cvar = bind->cvar;
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[unbindButton] = last.get();
    this->uiToOptElemMap[bindButton] = last.get();
    this->uiToOptElemMap[label] = last.get();

    return bindButton;
}

CBaseUICheckbox *OptionsOverlayImpl::addCheckbox(const std::string &text, ConVar *cvar) {
    return this->addCheckbox(text, "", cvar);
}

CBaseUICheckbox *OptionsOverlayImpl::addCheckbox(const std::string &text, const std::string &tooltipText,
                                                 ConVar *cvar) {
    assert(cvar != nullptr);

    auto *checkbox = new UICheckbox(0, 0, this->options->getSize().x, 50, text, text);
    checkbox->setDrawFrame(false);
    checkbox->setDrawBackground(false);

    if(tooltipText.length() > 0) checkbox->setTooltipText(tooltipText);

    checkbox->setChecked(cvar->getBool());
    checkbox->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxChange>(this));

    this->options->container.addBaseUIElement(checkbox);

    auto e = std::make_unique<OptionsElement>(CBX);
    e->resetButton = std::make_unique<ResetButton>(e.get(), 0.f, 0.f, 35.f, 50.f, "", "");
    e->resetButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onResetClicked>(this));
    e->baseElems.emplace_back(checkbox);
    e->cvar = cvar;
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[checkbox] = last.get();

    return checkbox;
}

OptionsElement *OptionsOverlayImpl::addCheckboxGroup(const std::string &text, const std::string &tooltipText,
                                                     std::vector<CheckboxGroupItem> items) {
    OptionsElement *element = this->addButton(text, "", true);
    element->type = CBX_GROUP;
    element->resetButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onResetClicked>(this));

    auto *button = static_cast<UIButton *>(element->baseElems[0].get());
    button->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCheckboxGroupSelect>(this));
    button->setTooltipText(tooltipText);

    // the search finds the row by its checkboxes
    for(const auto &item : items) {
        if(!element->searchTags.empty()) element->searchTags += ' ';
        element->searchTags += item.label;
    }
    element->groupItems = std::move(items);
    this->updateCheckboxGroupLabel(element);
    return element;
}

void OptionsOverlayImpl::addChoice(const std::string &text, const std::string &tooltipText, ConVar *cvar,
                                   std::vector<Mc::Startup::Choice> choices) {
    OptionsElement *element = this->addButton(text, "", true, cvar);
    element->type = CHOICE;
    element->resetButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onResetClicked>(this));

    auto *button = static_cast<UIButton *>(element->baseElems[0].get());
    button->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onChoiceSelect>(this));
    button->setTooltipText(tooltipText);

    element->choices = std::move(choices);
    this->updateChoiceLabel(element);
}

OptionsElement *OptionsOverlayImpl::addButtonCheckbox(const std::string &buttontext, const std::string &cbxtooltip) {
    auto *button = new UIButton(0, 0, this->options->getSize().x, 50, buttontext, buttontext);
    button->setColor(rgb(0x0c7c99));
    button->setUseDefaultSkin();
    this->options->container.addBaseUIElement(button);

    auto *checkbox =
        new UICheckbox(button->getSize().x, 0, this->options->getSize().x - button->getSize().x, 50, "", "");
    checkbox->setTooltipText(cbxtooltip);
    checkbox->setWidthToContent(0);
    checkbox->setDrawFrame(false);
    checkbox->setDrawBackground(false);
    this->options->container.addBaseUIElement(checkbox);

    auto e = std::make_unique<OptionsElement>(CBX_BTN);
    e->baseElems.emplace_back(button);
    e->baseElems.emplace_back(checkbox);
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[button] = last.get();
    this->uiToOptElemMap[checkbox] = last.get();

    return this->elemContainers.back().get();
}

UISlider *OptionsOverlayImpl::addSlider(const std::string &text, float min, float max, ConVar *cvar, float label1Width,
                                        bool allowOverscale, bool allowUnderscale) {
    assert(cvar != nullptr);

    auto *slider = new UISlider(0, 0, 100, 50, text);
    slider->setAllowMouseWheel(false);
    slider->setBounds(min, max);
    slider->setLiveUpdate(true);
    slider->setValue(cvar->getFloat(), false);
    slider->setChangeCallback(SA::MakeDelegate<&OptionsOverlayImpl::onSliderChange>(this));
    this->options->container.addBaseUIElement(slider);

    // UILabel vs CBaseUILabel: UILabel allows tooltips
    auto *label1 = new UILabel(0, 0, this->options->getSize().x, 50, text, text);
    label1->setDrawFrame(false);
    label1->setDrawBackground(false);
    label1->setWidthToContent();
    if(label1Width > 1) label1->setSizeX(label1Width);
    label1->setRelSizeX(label1->getSize().x);
    this->options->container.addBaseUIElement(label1);

    auto *label2 = new UILabel(0, 0, this->options->getSize().x, 50, "", "8.81");
    label2->setDrawFrame(false);
    label2->setDrawBackground(false);
    label2->setWidthToContent();
    label2->setRelSizeX(label2->getSize().x);
    this->options->container.addBaseUIElement(label2);

    auto e = std::make_unique<OptionsElement>(SLDR);
    e->resetButton = std::make_unique<ResetButton>(e.get(), 0.f, 0.f, 35.f, 50.f, "", "");
    e->resetButton->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onResetClicked>(this));
    e->baseElems.emplace_back(label1);
    e->baseElems.emplace_back(slider);
    e->baseElems.emplace_back(label2);
    e->cvar = cvar;
    e->label1Width = label1Width;
    e->relSizeDPI = label1->getFont()->getDPI();
    e->allowOverscale = allowOverscale;
    e->allowUnderscale = allowUnderscale;
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[label1] = last.get();
    this->uiToOptElemMap[slider] = last.get();
    this->uiToOptElemMap[label2] = last.get();

    return slider;
}

CBaseUITextbox *OptionsOverlayImpl::addTextbox(const std::string &text, ConVar *cvar) {
    auto *textbox = new CBaseUITextbox(0, 0, this->options->getSize().x, 40, "");
    textbox->setText(text);
    this->options->container.addBaseUIElement(textbox);

    auto e = std::make_unique<OptionsElement>(TBX);
    e->baseElems.emplace_back(textbox);
    e->cvar = cvar;
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[textbox] = last.get();

    return textbox;
}

template <typename Textbox>
Textbox *OptionsOverlayImpl::addTextbox(const std::string &text, const std::string &labelText, ConVar *cvar) {
    assert(cvar != nullptr);

    auto *textbox = new Textbox(0, 0, this->options->getSize().x, 40, "");
    textbox->setText(text);
    this->options->container.addBaseUIElement(textbox);

    auto *label = new CBaseUILabel(0, 0, this->options->getSize().x, 35, labelText, labelText);
    label->setDrawFrame(false);
    label->setDrawBackground(false);
    label->setTextColor(rgb(200, 200, 200));
    label->setWidthToContent();
    label->setScale(0.9f);
    this->options->container.addBaseUIElement(label);

    auto e = std::make_unique<OptionsElement>(TBX);
    e->baseElems.emplace_back(label);
    e->baseElems.emplace_back(textbox);
    e->cvar = cvar;
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[label] = last.get();
    this->uiToOptElemMap[textbox] = last.get();

    return textbox;
}

SkinPreviewElement *OptionsOverlayImpl::addSkinPreview() {
    auto *skinPreview = new SkinPreviewElement(0, 0, 0, 200, "skincirclenumberhitresultpreview");
    this->options->container.addBaseUIElement(skinPreview);

    auto e = std::make_unique<OptionsElement>(SKNPRVW);
    e->baseElems.emplace_back(skinPreview);
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[skinPreview] = last.get();

    return skinPreview;
}

SliderPreviewElement *OptionsOverlayImpl::addSliderPreview() {
    auto *sliderPreview = new SliderPreviewElement(0, 0, 0, 200, "skinsliderpreview");
    this->options->container.addBaseUIElement(sliderPreview);

    auto e = std::make_unique<OptionsElement>(SLDRPRVW);
    e->baseElems.emplace_back(sliderPreview);
    const auto &last = this->elemContainers.emplace_back(std::move(e));
    this->uiToOptElemMap[sliderPreview] = last.get();

    return sliderPreview;
}

CategoryButton *OptionsOverlayImpl::addCategory(CBaseUIElement *section, char32_t icon) {
    auto *button =
        new CategoryButton(section, 0, 0, 50, 50, fmt::format("options_category_{}", this->categoryButtons.size()),
                           UniString::to_utf8(std::u32string_view{&icon, 1}));
    button->setFont(osu->getFontIcons());
    button->setDrawBackground(false);
    button->setDrawFrame(false);
    button->setClickCallback(SA::MakeDelegate<&OptionsOverlayImpl::onCategoryClicked>(this));
    this->categories->container.addBaseUIElement(button);
    this->categoryButtons.push_back(button);

    return button;
}

void OptionsOverlayImpl::save() {
    if(!cv::options_save_on_back.getBool()) {
        debugLog("DEACTIVATED SAVE!!!! @ {:f}", engine->getTime());
        return;
    }

    cv::osu_folder.setValue(this->osuFolderTextbox->getText());
    this->updateFposuDPI();
    this->updateFposuCMper360();

    // Update windowed resolution now, so we're always saving the correct window size
    // (this function is also called on shutdown)
    // (a window size that a skin/the server is forcing is not the client's to keep, though)
    const bool fs = env->winFullscreened();
    const bool fs_letterboxed = fs && cv::letterboxing.getBool();
    if(!fs && !fs_letterboxed && cv::windowed_resolution.getMaster() == CvarEditor::CLIENT) {
        const auto res_str = fmt::format("{:d}x{:d}", (i32)env->getWindowSize().x, (i32)env->getWindowSize().y);
        cv::windowed_resolution.setValue(res_str, false);
    }

    debugLog("Osu: Saving user config file ...");

    // startup settings live in engine.cfg
    Console::saveEngineConfig();

    static const std::string cfg_name = Mc::Paths::cfg() + "/osu.cfg";
    static AsyncIOHandler::WriteCallback wr_callback = [](bool success) -> void {
        if(!success) {
            if(osu && osu->UIReady()) {
                ui->getNotificationOverlay()->addToast(_("Failed to save osu.cfg"), ToastClr::ERROR);
            } else {
                debugLog("Failed to save osu.cfg");
            }
        } else if(cv::debug_file.getBool()) {
            debugLog("Successfully wrote osu.cfg");
        }
    };

    static AsyncIOHandler::ReadCallback rd_callback = [](std::vector<u8> read_data) -> void {
        if(read_data.empty() && Environment::fileExists(cfg_name)) {
            debugLog("WARNING: read no data from previous osu.cfg!");
            // back it up just in case
            const std::string backup_name =
                fmt::format("{}.{}.bak", cfg_name, Timing::formatUTC("%Y-%m-%d", Timing::getUnixTime()));
            if(File::copy(cfg_name, backup_name)) {
                debugLog("backed up {} -> {}", cfg_name, backup_name);
            }
        }

        // (both callbacks only use globals, and the one at exit has to run during the engine's shutdown)
        io->write(cfg_name, Console::makeConfig({reinterpret_cast<const char *>(read_data.data()), read_data.size()}),
                  wr_callback)
            .detach();
    };

    // let the nested write callback handle any error message
    io->read(cfg_name, rd_callback).detach();
}

void OptionsOverlayImpl::openAndScrollToSkinSection() {
    const bool wasVisible = parent->isVisible();
    if(!wasVisible) parent->setVisible(true);

    if(!this->skinSelectLocalButton->isVisible() || !wasVisible)
        this->options->scrollToElement(this->skinSection, 0, 100 * Osu::getUIScale());
}

bool OptionsOverlayImpl::should_use_oauth_login() const {
    if(cv::force_oauth.getBool()) {
        return true;
    }

    // Addresses for which we should use OAuth login instead of username:password login
    static constexpr const auto oauth_servers = std::array{
        "neosu.local"sv, "neosu.net"sv, PACKAGE_NAME ".localhost"sv, PACKAGE_NAME ".local"sv, PACKAGE_NAME ".net"sv,
    };

    const std::string server_endpoint{this->serverTextbox->getText()};
    if(server_endpoint.empty() || !Mc::ranges::contains(oauth_servers, server_endpoint)) {
        return false;
    }

    // in whitelist
    return true;
}
