// Copyright (c) 2017, PG & 2023-2025, kiwec, All rights reserved.
#include "AboutScreen.h"

#include "CBaseUIButton.h"
#include "CBaseUIContainer.h"
#include "CBaseUILabel.h"
#include "CBaseUIScrollView.h"
#include "Logging.h"
#include "NotificationOverlay.h"
#include "Parsing.h"
#include "UIBackButton.h"
#include "UIButtonRounded.h"
#include "Osu.h"
#include "Graphics.h"
#include "Environment.h"
#include "UI.h"
#include "ConVar.h"

#include "i18n.h"

#include "binary_embed.h"
#include "build_timestamp.h"
#include "Algorithms.h"

namespace {
constexpr const Color HIGHLIGHT_COLOR = argb(255, 0, 255, 0);
constexpr const Color DEFAULT_COLOR = argb(255, 255, 255, 255);

// tab strip metrics, in unscaled units
constexpr const float TAB_MARGIN = 10.0f;
constexpr const float TAB_HEIGHT = 30.0f;

class ChangelogLabel final : public CBaseUIButton {
    NOCOPY_NOMOVE(ChangelogLabel)
   public:
    ChangelogLabel(std::string text) : CBaseUIButton(0, 0, 0, 0, "", std::move(text)) {
        this->setDrawBackground(false);
        this->setDrawFrame(false);
    }

    ~ChangelogLabel() override = default;

    void draw() override {
        if(this->bVisible && this->isMouseInside()) {
            g->setColor(rgba(0xffffff, 0x3f));

            const int marginX = 10;
            g->fillRect(this->getPos().x - marginX, this->getPos().y, this->getSize().x + marginX * 2,
                        this->getSize().y);
        }

        if(!this->bVisible) return;

        g->setColor(this->textColor);
        g->pushTransform();
        {
            g->translate((int)(this->getPos().x + this->getSize().x / 2.0f - this->fStringWidth / 2.0f),
                         (int)(this->getPos().y + this->getSize().y / 2.0f + this->fStringHeight / 2.0f));
            g->drawString(this->font, this->getText());
        }
        g->popTransform();
    }

   protected:
    void onClicked(MouseButtonFlags /*buttons*/) override {
        const std::string_view changeTextMaybeContainingClickableURL{this->getText()};

        const auto maybeURLBeginIndex = changeTextMaybeContainingClickableURL.find("http");
        if(maybeURLBeginIndex != std::string::npos &&
           changeTextMaybeContainingClickableURL.find("://") != std::string::npos) {
            std::string_view url = changeTextMaybeContainingClickableURL.substr(maybeURLBeginIndex);
            const auto urlEnd = url.find_first_of(")>");
            if(urlEnd != std::string::npos) url = url.substr(0, urlEnd);

            debugLog("url = {:s}", url);

            osu->openURLWithNotification(url);
        }
    }
};

class ChangelogTitleLabel final : public CBaseUILabel {
    NOCOPY_NOMOVE(ChangelogTitleLabel)
   private:
    static std::pair<std::string, double> parseVerFromText(std::string_view text) {
        std::pair<std::string, double> ret;

        if(const size_t firstWhitespace = text.find(' '); firstWhitespace != std::string::npos) {
            const auto versionSubstr = text.substr(0, firstWhitespace);
            f64 versionDbl{};
            if(Parsing::strto_s<f64>(versionSubstr, versionDbl) && versionDbl >= 38.00) {
                ret.first = versionSubstr;
                ret.second = versionDbl;
            }
        }

        return ret;
    }

   public:
    ChangelogTitleLabel(std::string_view text, std::string_view previousText)
        : CBaseUILabel(0, 0, 0, 0, "", std::string{text}) {
        if(text.empty()) return;

        const auto [curVerStr, curVerNum] = parseVerFromText(text);

        // NOTE: PACKAGE_URL should point to https://github.com/neomodnet/neomod
        if(curVerNum < cv::version.getDouble()) {
            // older version text, link to tag directly
            this->clickableURL = fmt::format(PACKAGE_URL "/releases/tag/v{}", curVerStr);
        } else if(const auto [prevVerStr, prevVerNum] = parseVerFromText(previousText);
                  (Osu::isBleedingEdge() || Env::cfg(BUILD::DEBUG)) && !prevVerStr.empty() && prevVerNum <= curVerNum) {
            // show latest commits
            this->clickableURL = fmt::format(PACKAGE_URL "/compare/v{}...master", prevVerStr);
        } else {
            // point to the github releases page by itself
            this->clickableURL = PACKAGE_URL "/releases";
        }
    }

    ~ChangelogTitleLabel() override = default;

    void draw() override {
        if(this->bVisible && this->isMouseInside() && !this->clickableURL.empty()) {
            // highlight if we have a clickable url
            g->setColor(rgba(0xffffff, 0x3f));

            const int marginY = 10;
            const int marginX = 10;
            g->fillRect(this->getPos().x - marginX, this->getPos().y - marginY, this->getSize().x + marginX * 2,
                        this->getSize().y + marginY * 2);
        }

        CBaseUILabel::draw();
    }

   protected:
    void onMouseUpInside(MouseButtonFlags /*buttons*/ = MouseButtonFlags::MF_LEFT) override {
        if(!this->clickableURL.empty()) {
            env->openURLInDefaultBrowser(this->clickableURL);
        }
    }

   private:
    std::string clickableURL;
};

// reflow a run of body lines, advancing the layout cursor (height is doubled to fake line spacing)
void layoutLines(const std::vector<CBaseUIButton *> &lines, float &yCounter) {
    const float dpiScale = Osu::getUIScale();

    for(CBaseUIButton *line : lines) {
        line->onResized();  // HACKHACK: framework, setSizeToContent() does not update string metrics
        line->setSizeToContent();
        line->setSizeY(line->getSize().y * 2.0f);
        yCounter += line->getSize().y;
        line->setRelPos(35 * dpiScale, yCounter);
    }
}

}  // namespace

AboutScreen::AboutScreen() : ScreenBackable() {
    this->setPos(-1, -1);

    // the pages themselves are filled in lazily, on first selection of their tab
    const auto makeTab = [this](Tab tab, const std::string &name, std::string text) {
        TabPage &page = this->tabs[static_cast<size_t>(tab)];

        page.view = new CBaseUIScrollView(0, 0, 0, 0, name + "View");
        page.view->setVerticalScrolling(true);
        page.view->setHorizontalScrolling(true);
        page.view->setDrawBackground(false);
        page.view->setDrawFrame(false);
        page.view->setScrollResistance(0);
        page.view->setVisible(false);
        this->addBaseUIElement(page.view);

        // added after the pages, so it draws (and hit-tests) above them
        page.button = new UIButtonRounded(0, 0, 0, 0, name + "Tab", std::move(text), 5);
        page.button->setDrawBackground(false);
        page.button->setDrawsOnTop(true);
        page.button->setClickCallback([this, tab] { this->setActiveTab(tab); });
        this->addBaseUIElement(page.button);
    };

    makeTab(Tab::CHANGELOG, "AboutScreen::changelog", _("Changelog"));
    makeTab(Tab::CREDITS, "AboutScreen::credits", _("Credits"));
    makeTab(Tab::LICENSES, "AboutScreen::licenses", _("Licenses"));
}

AboutScreen::~AboutScreen() = default;

CBaseUIContainer *AboutScreen::setVisible(bool visible) {
    ScreenBackable::setVisible(visible);

    // always open on the changelog, setActiveTab() does the (lazy) build + layout
    if(this->bVisible) this->setActiveTab(Tab::CHANGELOG);

    return this;
}

void AboutScreen::updateInput(CBaseUIEventCtx &c) {
    if(!this->bVisible) return;

    // registered FIRST = lowest wheel priority in this group, so the active tab's scrollview gets
    // first refusal and this only catches wheels over the tab strip
    c.addWheelClaim(this);

    ScreenBackable::updateInput(c);
}

bool AboutScreen::onWheel(WheelDelta vertical, WheelDelta horizontal) {
    return this->tabs[static_cast<size_t>(this->activeTab)].view->onWheel(vertical, horizontal);
}

void AboutScreen::setActiveTab(Tab tab) {
    this->activeTab = tab;

    this->buildTab(tab);
    this->updateLayout();  // strip + page geometry, then a reflow of the (now built) active page

    for(size_t i = 0; i < NUM_TABS; i++) {
        const bool active = (i == static_cast<size_t>(tab));
        this->tabs[i].button->setTextBrightColor(active ? HIGHLIGHT_COLOR : DEFAULT_COLOR);
        this->tabs[i].view->setVisible(active);
    }
}

void AboutScreen::buildTab(Tab tab) {
    TabPage &page = this->tabs[static_cast<size_t>(tab)];
    if(page.built) return;
    page.built = true;

    // the header uses the same text as the tab button, and scrolls away with the content
    page.header = new CBaseUILabel(0, 0, 0, 0, "", std::string{page.button->getText()});
    page.header->setFont(osu->getTitleFont());
    page.header->setSizeToContent(0, 0);
    page.header->setDrawFrame(false);
    page.header->setDrawBackground(false);
    page.view->container.addBaseUIElement(page.header);

    switch(tab) {
        case Tab::CHANGELOG:
            this->buildChangelog();
            break;
        case Tab::CREDITS:
            this->buildTextLines(page, "credits");
            break;
        case Tab::LICENSES:
            this->buildTextLines(page, "licenses");
            break;
    }

    // bottom scroll padding, grown to fit the back button in layoutTab()
    page.spacer = new CBaseUILabel(0, 0, 1, 0, "", "");
    page.spacer->setDrawBackground(false);
    page.spacer->setDrawFrame(false);
    page.view->container.addBaseUIElement(page.spacer);
}

void AboutScreen::buildTextLines(TabPage &page, std::string_view embedKey) {
    assert(ALL_BINMAP.contains(embedKey));

    auto textLines = SString::split_newlines<std::string>(ALL_BINMAP.at(embedKey));

    page.lines.reserve(textLines.size());
    for(auto &line : textLines) {
        CBaseUIButton *btn = new ChangelogLabel(std::move(line));
        btn->setSizeToContent();
        page.lines.push_back(btn);
        page.view->container.addBaseUIElement(btn);
    }
}

void AboutScreen::addAllChangelogs(std::vector<CHANGELOG> &&logtexts) {
    TabPage &page = this->tabs[static_cast<size_t>(Tab::CHANGELOG)];

    auto changelogs = std::move(logtexts);
    for(int i = 0; i < changelogs.size(); i++) {
        CHANGELOG_UI changelog;

        // title label
        changelog.title =
            new ChangelogTitleLabel(changelogs[i].title, i < changelogs.size() - 1 ? changelogs[i + 1].title : "");
        changelog.title->setTextColor(i == 0 ? Colors::GREEN : rgb(0x888888));
        changelog.title->setSizeToContent();
        changelog.title->setDrawBackground(false);
        changelog.title->setDrawFrame(false);

        page.view->container.addBaseUIElement(changelog.title);

        // changes
        for(auto &&changeText : changelogs[i].changes) {
            CBaseUIButton *change = new ChangelogLabel(std::move(changeText));
            if(i > 0) change->setTextColor(rgb(0x888888));
            change->setSizeToContent();

            changelog.changes.push_back(change);

            page.view->container.addBaseUIElement(change);
        }

        this->changelogs.push_back(changelog);
    }
}

void AboutScreen::updateLayout() {
    ScreenBackable::updateLayout();

    const float dpiScale = Osu::getUIScale();
    const float margin = TAB_MARGIN * dpiScale;
    const float stripHeight = TAB_HEIGHT * dpiScale;
    const float stripBottom = 2 * margin + stripHeight;

    this->setSize(osu->getVirtScreenSize() + vec2(2, 2));

    // equal width tabs, sized to the longest label so translations still fit
    float tabWidth = 0.0f;
    for(TabPage &page : this->tabs) {
        page.button->onResized();  // HACKHACK: framework, setWidthToContent() does not update string metrics
        page.button->setWidthToContent(static_cast<int>(20 * dpiScale));
        tabWidth = Mc::max(tabWidth, page.button->getSize().x);
    }
    tabWidth = Mc::min(tabWidth, (this->getSize().x - 2 * margin) / static_cast<f32>(NUM_TABS));

    for(size_t i = 0; i < NUM_TABS; i++) {
        this->tabs[i].button->setSize(tabWidth - 1, stripHeight);
        this->tabs[i].button->setRelPos(this->getSize().x - (margin + static_cast<f32>(NUM_TABS - i) * (tabWidth + 1)),
                                        margin);

        // the pages start below the strip, so scrolled content gets clipped by it instead of
        // drawn underneath it
        this->tabs[i].view->setRelPos(0, stripBottom);
        this->tabs[i].view->setSize(this->getSize().x, static_cast<f32>(osu->getVirtScreenHeight()) + 1 - stripBottom);
    }

    this->update_pos();  // setRelPos() only touches the relative rect

    // only the visible page needs to be in shape, the others get reflowed when they're selected
    this->layoutTab(this->activeTab);
}

void AboutScreen::layoutTab(Tab tab) {
    TabPage &page = this->tabs[static_cast<size_t>(tab)];
    if(!page.built) return;

    const float dpiScale = Osu::getUIScale();

    float yCounter = 20 * dpiScale;

    page.header->onResized();  // HACKHACK: framework, setSizeToContent() does not update string metrics
    page.header->setSizeToContent(0, 0);
    page.header->setRelPos(15 * dpiScale, yCounter);
    yCounter += page.header->getSize().y + 20 * dpiScale;

    if(tab == Tab::CHANGELOG) {
        for(const CHANGELOG_UI &changelog : this->changelogs) {
            changelog.title->onResized();  // HACKHACK: framework, setSizeToContent() does not update string metrics
            changelog.title->setSizeToContent();

            yCounter += changelog.title->getSize().y;
            changelog.title->setRelPos(15 * dpiScale, yCounter);

            layoutLines(changelog.changes, yCounter);

            // gap to previous version
            yCounter += 65 * dpiScale;
        }
    } else {
        layoutLines(page.lines, yCounter);
    }

    // bottom scroll padding: always leave enough room to scroll the last line clear of the back
    // button, which is drawn over the bottom of the page
    page.spacer->setSizeY(Mc::max(240.0f * dpiScale, this->backButton->getSize().y + 40.0f * dpiScale));
    page.spacer->setRelPos(0, yCounter);

    page.view->setScrollSizeToContent(15 * dpiScale);
}

void AboutScreen::onBack() { ui->setScreen(ui->getMainMenuBase()); }

// NOTE: kept at the bottom of the file, it's just a wall of text
void AboutScreen::buildChangelog() {
    std::vector<CHANGELOG> changelogs;

    CHANGELOG v45_06;
    v45_06.title = "45.06 (" CHANGELOG_TIMESTAMP ")";
    v45_06.changes = {
        R"(- Added automatic offset adjustment for audio device latency)",
        R"(  - Stays off if you already had an offset set; you can enable it in Options > Audio > Automatic offset)",
        R"(  - On BASS, uses the same offset as osu!lazer (Windows only))",
        R"(- Merged the scaled and unscaled offset options into one universal offset)",
        R"(- Reduced audio latency with the default output on Windows (WASAPI shared))",
        R"(- Added storyboard support to the editor (View > Storyboard))",
        R"(- Added the HP graph to the results screen)",
        R"(- Improved the frametime display of the FPS counter)",
        R"(- Improved audio quality with neoloud (sinc resampler))",
        R"(- Editing collections now shows a notification instead of scrolling away or opening another collection)",
        R"(- Starting a beatmap no longer freezes the game while its music loads)",
        R"(- Fixed a crash when changing audio devices after switching from BASS to neoloud (Windows))",
        R"(- Fixed some beatmaps with .ogg audio failing to load)",
        R"(- Fixed bleeding edge updates requiring logging in to neomod.net first)",
        R"(- Fixed preview music not starting from the correct spot on some osu!.db-imported maps)",
        R"(- Fixed some almost straight sliders having a broken shape)",
        R"(- Fixed corrupted beatmap backgrounds on OpenGL (Linux with Mesa drivers))",
        R"(- Fixed faint Japanese text on Windows)",
        R"(- Fixed main menu tips and social links showing up in the wrong place after turning them back on)",
        R"(- Fixed song browser menus closing when the leaderboard finished loading)",
        R"(- Fixed not being able to confirm score deletion in the top ranks screen)",
        R"(- Fixed "Remove from Collection" not working when the collection wasn't open)",
        R"(- Fixed multiplayer results missing the beatmap name and showing the wrong date)",
        R"(- Fixed Strict Tracking not doing anything)",
        R"(- Fixed scores and replays not remembering Strict Tracking and Reverse Sliders)",
        R"(- Fixed a "mid-play mod changes" notification showing up after watching a replay to the end)",
        R"(- Input:)",
        R"(  - Clicks and key presses now use the cursor position from the exact moment they happened (sub-frame precision))",
        R"(  - Enabled "Raw keyboard input" by default on Windows)",
        R"(  - Fixed lag spikes when pressing keys with some programs running in the background (Windows))",
        R"(  - Fixed FPoSu clicks not using the exact crosshair position)",
        R"(  - Fixed the cursor jumping when lifting the pen with raw input on sway)",
    };
    changelogs.push_back(std::move(v45_06));

    CHANGELOG v45_05;
    v45_05.title = "45.05 (2026-12-24)";
    v45_05.changes = {
        R"(- The audio engine (neoloud/BASS) can now be switched without restarting the game)",
        R"(- Added more main menu tips)",
        R"(- Added an option to disable storyboards in the main menu)",
        R"(- Added the instant replay key to the fail screen)",
        R"(- Fixed instant replays (and any play after them) freezing when started from the fail screen)",
        R"(- Fixed a crash when right-clicking the first main menu tip)",
        R"(- Fixed skin elements being drawn slightly offset with mipmaps enabled on OpenGL (NVIDIA))",
        R"(- Sped up recalculating star ratings of the song database)",
        R"(- Fixed clicking "Select skin" with no skins installed scrolling to the top of the options menu)",
        R"(- Fixed a possible hang after looking up many files with mismatched filename case on Linux/macOS)",
        R"(- Fixed storyboard sounds going silent after changing the output device on BASS)",
        R"(- Fixed in-game scoreboard entries overlapping and leaving the scoreboard when places change)",
        R"(- Fixed the in-game scoreboard ignoring the HUD and scoreboard scale options)",
        R"(- Fixed "hud_scoreboard_offset_y_percent" not doing anything)",
        R"(- Fixed in-game scoreboard text always being white with a high background dim)",
        R"(- Fixed the default skin's spinner metre showing up in skins with their own spinner)",
        R"(- Fixed bugged key repeats with fcitx5 on Wayland)",
        R"(- Replaced text shadows with outlines)",
        R"(- Made message boxes and the startup settings use the modern dialog style on Windows)",
        R"(- Reduced memory usage and stutter when showing many different characters (e.g. Japanese song titles))",
    };
    changelogs.push_back(std::move(v45_05));

    CHANGELOG v45_04;
    v45_04.title = "45.04 (2026-12-18)";
    v45_04.changes = {
        R"(- Added direct mouse reading for raw input on macOS (Input Monitoring), so high polling rate mice don't lose motion)",
        R"(- Added a performance tester for tearing, frame pacing and input latency (Options > Miscellaneous > Testing))",
        R"(- Added an unsubmittable notification for changing mods mid-play)",
        R"(- Added double/triple-click select to the chat and console)",
        R"(- Added login prompt when trying to download missing beatmaps while offline)",
        R"(- Fixed osu!stable collections showing maps of other gamemodes as missing)",
        R"(- Fixed skins with new-style spinners drawing as old-style)",
        R"(- Fixed unreadable song browser and input overlay text in skins that use the default skin buttons/keys)",
        R"(- Fixed slider artifacts in certain fullscreen setups on OpenGL)",
        R"(- Made friend online/offline status notifications less annoying)",
        R"(- Reduced GPU load of the default renderer)",
    };
    changelogs.push_back(std::move(v45_04));

    CHANGELOG v45_03;
    v45_03.title = "45.03 (2026-12-11)";
    v45_03.changes = {
        R"(- Added new default skin by fennel (thanks ❤️))",
        R"(- Added "AllowSliderTrueEndTint" to skin.ini, to tint "slidertrueend" with the combo color)",
        R"(- Added grouping by date added to the song browser)",
        R"(- Added the BPM next to the speed in the ranking screen tooltip)",
        R"(- Allowed toggling the scoreboard and HUD while paused)",
        R"(- Fixed combos and hit counts above 65535 getting cut off in local scores)",
        R"(- Fixed F5 in the song browser not reporting beatmaps added by osu!stable)",
        R"(- Fixed health drain, spinners and AR/OD with the Timewarp mod)",
        R"(- Fixed old skin sounds not stopping when switching skins)",
        R"(- Fixed "Random skin" not working)",
        R"(- Fixed the game freezing when submitting very long plays)",
        R"(- Fixed various minor UI issues)",
        R"(- Fixed various playfield rotation issues (fail animation, playfield_rotation, mirror + HR))",
        R"(- Improved song browser bottom bar/top bar skin compatibility (scaling/positioning))",
        R"(- Improved image loading safety and speed)",
        R"(- Improved loading speed of maps with many sliders)",
        R"(- Improved rendering performance of heavily self-overlapping sliders)",
        R"(- Leaderboard scores now always show the effective AR/OD (with the speed applied), locked or not)",
        R"(- Replays:)",
        R"(  - Fixed skippable-section looping)",
        R"(  - Fixed the skip button seeking near the end instead of skipping)",
        R"(  - Fixed skipping the intro of osu!stable replays)",
        R"(  - Fixed health draining over skipped sections)",
        R"(  - Fixed seeking playing slider tick and combo break sounds)",
        R"(- Updated updater so that it only updates updated files)",
        R"(- Web: Added support for HiDPI screens on Firefox and Safari)",
        R"(- Web: Fixed logging in and opening links)",
    };
    changelogs.push_back(std::move(v45_03));

    CHANGELOG v45_02;
    v45_02.title = "45.02 (2026-12-02)";
    v45_02.changes = {
        R"(- Added a button to download missing collection maps)",
        R"(- Added "Draw True Slider End" option and "slidertrueend" skin element)",
        R"(  - Also added "SliderTrueEndTint" configurability in the [Colours] section in skin.ini)",
        R"(- Allowed binding mouse buttons in the key bindings)",
        R"(- Allowed binding multiple gameplay actions to the same key (e.g. Click (K1) and Smoke))",
        R"(- Fixed some crashes when loading particular images (old FFmpeg versions, also 32-bit Windows builds))",
        R"(- Fixed issues with common BPM calculation)",
        R"(- Improved beatmap difficulty grouping behavior in the song browser)",
        R"(- Improved full/readonly storage handling)",
        R"(- Reworked cursor smoke to look and behave like osu!stable)",
        R"(  - It no longer fades while paused or draws on the continue screen)",
        R"(  - Fixed it being mirrored with Hard Rock)",
    };
    changelogs.push_back(std::move(v45_02));

    CHANGELOG v45_01;
    v45_01.title = "45.01 (2026-11-28)";
    v45_01.changes = {
        R"(- Added timewarp: hold Shift and scroll to change speed in gameplay/replays)",
        R"(- Added a crash handler)",
        R"(- Renderer and audio engine can now be picked in the options)",
        R"(  - Hold Shift while launching to pick them before startup)",
        R"(- Reworked IME support (Chinese, Japanese, etc.))",
        R"(- Performance improvements)",
        R"(- Online:)",
        R"(  - F9 user list now shows ranks and can be sorted)",
        R"(  - Added "Spectate" button to Discord status)",
        R"(  - Logins are now saved per server)",
        R"(- Options:)",
        R"(  - Options that depend on a disabled option are now hidden)",
        R"(  - Added "Grade Filtering" and "Hardware Cursor")",
        R"(- Skins:)",
        R"(  - Skins reload when their files change)",
        R"(  - Drop a skin element on the window to add it to the skin)",
        R"(  - Added "message-received" and per-grade applause sounds)",
        R"(- Linux: Middle click pastes into text boxes)",
        R"(- Web: Added CJK text support)",
        R"(- Fixed:)",
        R"(  - "Game Pause" key on some screens)",
        R"(  - Approach circles stuttering at very low speeds)",
        R"(  - Flashlight icon on results and multiplayer)",
        R"(  - Freeze Frame approach circles)",
        R"(  - In-game scoreboard showing old score when starting a map)",
        R"(  - Replays desyncing when tapping with Relax)",
        R"(  - Song browser jank especially when browsing collections)",
        R"(  - Strict Tracking slider misses near ticks)",
    };
    changelogs.push_back(std::move(v45_01));

    CHANGELOG v45_00;
    v45_00.title = "45.00 (2026-11-14)";
    v45_00.changes = {
        R"(- Added a beatmap editor)",
        R"(  - Click "Edit" or press "E" to open the editor from the main menu)",
        R"(  - You can also right-click a difficulty in song select and choose "Edit")",
        R"(  - In chat, editor timestamps like 00:12:345 (1,2) and neomod://edit links also work)",
        R"(- Added a search bar to the skin selection dropdown)",
        R"(- Added "Retries" HUD statistic)",
        R"(- Sliders now take their custom sample index and volume from timing points only, like in osu!)",
        R"(- Fixed media volume keys not working)",
        R"(- "Avoid flashing elements" now also stops the break warning arrows from blinking)",
        R"(- Replays: Improved accuracy at hitobject edges)",
        R"(- Spectating: Fixed client sending outdated frames to spectators)",
        R"(- Web: Exported beatmaps and skins are now downloaded)",
        R"(- Text boxes: Added double/triple-click select, and made block-caret-move consistent)",
        R"(- Exported beatmaps are now named "<set ID> Artist - Title.osz" instead of after their folder)",
        R"(- Fixed collection exports including a beatmapset once per difficulty)",
    };
    changelogs.push_back(std::move(v45_00));

    CHANGELOG v44_04;
    v44_04.title = "44.04 (2026-11-09)";
    v44_04.changes = {
        R"(- Fixed scrollwheel on Windows with Raw Input enabled)",
        R"(- Spectating: Fixed a disconnect mid-play turning the spectated play into your own)",
        R"(- Standardized date format to YYYY-MM-DD)",
        R"(- Fixed text boxes staying focused after right-clicking off of them)",
        R"(- Fixed neomod maps not overriding osu!stable ones if they had the same name)",
        R"(- Fixed your online status not updating if it changed while logging in)",
        R"(- Fixed various carousel selection/grouping issues)",
        R"(- Fixed beatmap exports stalling after leaving song select)",
    };
    changelogs.push_back(std::move(v44_04));

    CHANGELOG v44_03;
    v44_03.title = "44.03 (2026-11-08)";
    v44_03.changes = {
        R"(- Added screenshot uploading (hold Shift while taking a screenshot))",
        R"(- Added support for osu!lazer replays)",
        R"(- Fixed adding/removing maps from inside a collection opening another collection)",
        R"(- Fixed "Singletap" and "Alternate" letting any key hit the first two notes of the map)",
        R"(- Fixed "Strict clicks" sometimes breaking combo when clicking during a spinner)",
        R"(- Fixed spinners being too hard to spin)",
        R"(- Fixed the language setting showing "English" when the game was using your system language)",
        R"(- Fixed unsubmitted osu!stable scores not getting imported)",
        R"(- Nightcore/Daycore now change the pitch along with the speed)",
        R"(- Reduced memory usage)",
        R"(- Moved "Target Practice" to experimental mods)",
        R"(- Removed "Actual Flashlight" mod)",
        R"(- Supporters now have a colored username)",
        R"(- Replay playback: Fixed health drain and spinners on DT/HT)",
        R"(- Servers: Added "sv_allow_instafade" and "sv_replay_framerate" convars)",
        R"(- Web: Added a fallback for browsers that don't support multithreaded WASM)",
    };
    changelogs.push_back(std::move(v44_03));

    CHANGELOG v44_02;
    v44_02.title = "44.02 (2026-10-31)";
    v44_02.changes = {
        R"(- Added score submission results and map voting below the ranking screen)",
        R"(- Multiplayer rooms on neomod servers support override sliders and experimental mods)",
        R"(- Storyboard playback improvements:)",
        R"(  - Improved performance of large storyboards)",
        R"(  - Overlapping commands, flickering opacity and combined scaling/movement commands)",
        R"(  - 4:3 storyboards are cut off at their area)",
        R"(  - Storyboards starting before the song or going on after the last object play in full (the end is skippable))",
        R"(  - Fixed storyboard trigger sprites only reacting while their own commands run)",
        R"(  - Fixed storyboard samples with a different file extension than written not playing)",
        R"(  - Fixed "UseSkinSprites" storyboards preferring skin images over the beatmap's own)",
        R"(- Score submission is now retried until the server accepts or rejects the score)",
        R"(- Scores that are still being submitted are now shown as such in the leaderboard)",
        R"(- Fixed the pp change on the user card not showing when the stats changed on another screen)",
        R"(- Fixed importing skins zipped with the macOS archive utility (outside of macOS))",
        R"(- Fixed beatmaps from watched online replays merging into one beatmapset)",
        R"(- Fixed leaderboards sorted by pp sometimes showing scores out of order)",
        R"(- Online leaderboards now show your personal best on the server instead of the best local score)",
        R"(- Replaced default skin cursor)",
        R"(- Usernames of players who are live on Twitch are shown in purple)",
        R"(- ScoreV2: fixed sliders downgraded by missed ticks or ends not showing their result)",
        R"(- Fixed beatmapsets named with a leading number (e.g. "07th Expansion") taking it as their set ID, which could import them into an unrelated set)",
        R"(- Fixed beatmap backgrounds and videos named without quotes but with an offset not being found)",
        R"(- Fixed the multiplayer room list not scaling with DPI (overlapping text, cut off "Join room" button))",
    };
    changelogs.push_back(std::move(v44_02));

    CHANGELOG v44_01;
    v44_01.title = "44.01 (2026-10-23)";
    v44_01.changes = {
        R"(- Added nightcore beats (only plays if your skin has them))",
        R"(- Added Brazilian Portuguese, Indonesian, Italian, Korean, Simplified Chinese, Spanish, Turkish and Ukrainian translations)",
        R"(- Improved existing translations)",
        R"(- Added per-beatmap settings panel)",
        R"(  - Adjust "map_settings_hold_time" to change the beatmap start delay)",
        R"(- Chat usernames and F9 user cards now highlight on hover)",
        R"(- The seeking timeline now shows where 100s, 50s and misses happened)",
        R"(- Fixed followpoint animation being half invisible)",
        R"(- Fixed skins opened with neomod not getting selected)",
        R"(- Fixed skins being listed twice when they're in both the neomod and osu! skins folders)",
        R"(- Fixed various spinner inaccuracies (sound, metre, scoring))",
        R"(- Fixed being able to type in chat while silenced)",
        R"(- Fixed Shift+F2 not selecting the previous random beatmap in the main menu)",
        R"(- Fixed the F9 user list briefly showing disconnected users when opening chat)",
        R"(- Fixed seeking in replays reacting to clicks in options menu or outside the window)",
        R"(- Fixed the song sometimes restarting at the end of a map)",
        R"(- ScoreV2: slider judgements are now shown on the slider head instead of the tail)",
        R"(- Web: Added hardware cursor to reduce visual latency)",
        R"(- Web: Fixed score links incorrectly using lazer format)",
    };
    changelogs.push_back(std::move(v44_01));

    CHANGELOG v44_0;
    v44_0.title = "44.0 (2026-10-19)";
    v44_0.changes = {
        R"(- Added support for storyboards)",
        R"(- Added support for beatmap skins (sounds/images))",
        R"(  - Disabled by default, enable them in the skins section in the options menu)",
        R"(- Added skin exporting ("Export Skin" in the skin options, or "skin_export" in the console))",
        R"(- Allowed force disabling skins from setting convars)",
        R"(- Improved the online beatmaps screen)",
        R"(  - Added a preview panel)",
        R"(  - Added audio previews (you can disable them by setting "direct_autoplay_preview 0" if you really want to))",
        R"(  - Exposed "direct_autoselect" behavior as a checkbox)",
        R"(- Added music controls to main menu)",
        R"(- Made chat text selectable)",
        R"(- Added Shift+arrow selection and word jumping in text boxes)",
        R"(- Added "-width"/"-height" launch options)",
        R"(- "Use Mods" now no longer changes options menu settings)",
        R"(- Improved gameplay accuracy)",
        R"(  - Fixed various slider inaccuracies (shape, hitreg, judgements))",
        R"(  - Fixed hit windows being off by 1ms depending on OD)",
        R"(  - Fixed combo handling after breaks and spinners)",
        R"(  - Fixed 0-duration spinners failing instead of passing)",
        R"(- Improved replay playback)",
        R"(- Improved audio)",
        R"(  - Improved audio quality at playback rates above 1.0x (especially vocals))",
        R"(  - Fixed some slider edge/tick hitsounds using the wrong samples)",
        R"(  - Fixed inexact seeking in .ogg files)",
        R"(  - Fixed the wrong audio playing when changing beatmap selection very quickly)",
        R"(  - Fixed music not resuming where it was after an audio device change)",
        R"(  - Fixed volume temporarily changing while loading the database)",
        R"(  - Fixed scrolling in chat changing the volume)",
        R"(- Improved performance)",
        R"(  - Improved slider rendering performance)",
        R"(  - Fixed a hitch when starting the first beatmap)",
        R"(  - Reduced draw calls with SDL_gpu)",
        R"(- Improved song browser)",
        R"(  - Edits to .osu files while the game is running are now picked up without losing scores/collections)",
        R"(  - Fixed scroll position being broken when searching the selected beatmap)",
        R"(  - Fixed missing beatmaps after importing)",
        R"(  - Fixed search box sometimes being offscreen)",
        R"(  - Fixed map start sound sometimes being super loud)",
        R"(- Improved tablet/pen support)",
        R"(  - Fixed tablets drifting or lagging behind the pen with "Raw Mouse Input" enabled)",
        R"(  - Fixed pen taps counting as touchscreen input (TD mod))",
        R"(  - Fixed pen side buttons not acting as mouse buttons)",
        R"(- Fixed .osu parsing edge cases (byte order marks, quotes in metadata, old timing point formats, kiai))",
        R"(- Fixed multiplayer room beatmap info being stale on newly downloaded/imported maps)",
        R"(- Fixed not leaving the multiplayer room on disconnect)",
        R"(- Fixed combo number and combo colors being wrong on some maps)",
        R"(- Fixed multiple instance of neomod opening when "Open with" is used with multiple files at once)",
        R"(- Fixed options menu being too small for some languages)",
        R"(- Fixed updater not working with renamed executables)",
        R"(- Score tooltip now shows the actual mod name instead of the convar)",
        R"(- (macOS) Fixed some beatmaps/skins failing to extract)",
        R"(- (Web) Added screenshots)",
    };
    changelogs.push_back(std::move(v44_0));

    CHANGELOG v43_13;
    v43_13.title = "43.13 (2026-09-13)";
    v43_13.changes = {
        R"(- Added ASIO output support for SoLoud (Windows))",
        R"(  - If you were previously using BASSASIO, try SoLoud and give feedback on latency/stability!)",
        R"(- Improved beatmap import/storage capabilities)",
        R"(  - Unsubmitted beatmaps (no beatmapset ID) can now be imported)",
        R"(  - Allows for deleting beatmap(set)s by right clicking in song browser)",
        R"(  - Song browser will now reflect the contents of the maps/ folder more closely (i.e. adding/removing folders and .osu files))",
        R"(  - Expect a longer initial database load when first updating to this version)",
        R"(- Added a proper console window (Shift+F1))",
        R"(- Improved audio quality at playback rates below 1.0x)",
        R"(- Fixed spinner skinning issues, mostly)",
        R"(- Fixed offset issues on SoLoud after seeking/looping music)",
        R"(- Fixed "P"/"Enter" on main menu also being typed search or starting the selected map)",
        R"(- Updated osu! version to b20260711.1)",
    };
    changelogs.push_back(std::move(v43_13));

    CHANGELOG v43_12;
    v43_12.title = "43.12 (2026-08-15)";
    v43_12.changes = {
        R"(- Updated difficulty/PPv2 calculation algorithm to 20260706 (latest))",
        R"(  - See https://osu.ppy.sh/home/news/2026-07-03-performance-points-star-rating-updates)",
        R"(- Added "View beatmap" button to Discord RPC panel)",
        R"(- Added "creator=" beatmap search filter in song browser)",
        R"(- Added "By Date Played" as a map ordering option)",
        R"(- Added "Change online settings" as a user button dropdown option)",
        R"(- Added "Spectate" as a user button dropdown option)",
        R"(- Changed default renderer to SDL_gpu (D3D12 on Windows, Vulkan on Linux))",
        R"(  - On Windows, Vulkan (-sdlgpu vulkan) and D3D11 (-dx11) are also available)",
        R"(  - Switch back to OpenGL by appending -opengl to launch arguments)",
        R"(- Added "options_reset_search_on_close" ConVar and functionality)",
        R"(- Exposed period size adjustment for SoLoud's MiniAudio backend ("Lower Latency" option in options menu))",
        R"(- Fixed song browser group/sorting button dropdown focus)",
    };
    changelogs.push_back(std::move(v43_12));

    CHANGELOG v43_11;
    v43_11.title = "43.11 (2026-07-10)";
    v43_11.changes = {
        R"(- Re-implemented offline user switcher (song browser user button context menu))",
        R"(- Added scrolling input visualizer to key overlay (disabled by default))",
        R"(  - Extra customizability through the "hud_inputoverlay_trail"-prefixed ConVars (you can set ConVars through the [neomod] section in skin.ini!))",
        R"(- Online beatmaps screen:)",
        R"(  - Added direct_autoselect ConVar to configure post-download behavior)",
        R"(  - Added right-click-to-open-beatmapset)",
        R"(  - Fixed various beatmap card overflow behaviors)",
        R"(- Fixed skin dropdown in options menu blocking drag-scrolling)",
        R"(- Implemented SDF-based slider rendering for improved quality & performance)",
        R"(  - Enabled by default, set slider_body_sdf 0 to disable (please report any issues on Discord or GitHub!))",
        R"(- Updated mod selector screen in song browser to be transparent)",
        R"(- Added setting to disable beatmap backgrounds in the main menu)",
        R"(- Fixed followpoint drawing conditions not respecting playfield scaling factors)",
        R"(- Refactored and improved UI element focus behavior overall (please report bugs/regressions))",
    };
    changelogs.push_back(std::move(v43_11));

    CHANGELOG v43_10;
    v43_10.title = "43.10 (2026-06-17)";
    v43_10.changes = {
        R"(- Added credits and license info below changelog)",
        R"(- Added support for UI translations. Please contribute if you can!)",
        R"(- Fixed broken slider bodies during slider snaking with the SDL_gpu renderer)",
        R"(- Fixed restart-after-update sometimes not working on Linux)",
        R"(- Settings forced by a skin or a server are now grayed out in the options menu)",
        R"(- Improved beatmap importing:)",
        R"(  - Online beatmap downloads now continue in the background even if navigating away from download)",
        R"(  - Added import progress indicators)",
        R"(  - Imports are now done mostly asynchronously instead of freezing the game)",
        R"(- Updated osu! version to b20260612.3)",
        R"(- (Web) URL now updates to match current page)",
    };
    changelogs.push_back(std::move(v43_10));

    CHANGELOG v43_09;
    v43_09.title = "43.09 (2026-05-02)";
    v43_09.changes = {
        R"(- Added support for touchscreen devices)",
        R"(  - Includes lazer-style multi-touch tapping (with up to 4 fingers))",
        R"(  - If you use the "finger gun" playstyle, disable mouse buttons to avoid the pp nerf)",
        R"(- Fixed beatmaps with "manually lengthened" sliders (e.g. https://osu.ppy.sh/s/755651))",
        R"(- Fixed online functionality for users with spaces in username)",
        R"(- Replays are now saved in .osr file format)",
        R"(- Removed hit300 elements from default skin)",
        R"(- Removed scary Jigsaw button from mod menu)",
        R"(- Improved appearance of online beatmaps screen (text outlines + difficulty icon colors))",
    };
    changelogs.push_back(std::move(v43_09));

    CHANGELOG v43_08;
    v43_08.title = "43.08 (2026-03-31)";
    v43_08.changes = {
        R"(- Added DKS experimental mod)",
        R"(- Added nicer text rendering effects)",
        R"(- Cursor now fades out after 15 seconds of inactivity)",
        R"(- Fixed dying with no pausing mod changing song browser music pitch)",
        R"(- Fixed getting disconnected from bancho.py servers after 60 seconds)",
        R"(- Fixed mod selector being instantly closeable after pressing the mod select button)",
        R"(- Fixed Discord rich presence integration)",
    };
    changelogs.push_back(std::move(v43_08));

    CHANGELOG v43_07;
    v43_07.title = "43.07 (2026-03-18)";
    v43_07.changes = {
        R"(- Added emoji support)",
        R"(- Added support for copying screenshots to clipboard)",
        R"(- Added reset buttons to key binds)",
        R"(- Reduced friend status update notification spam)",
        R"(- Added support for loading some more image formats)",
        R"(- Improved the appearance of unskinned buttons in the UI)",
        R"(- Fixed issues with "Freeze Frame" mod rendering)",
        R"(- Fixed an issue with the mod selector not reflecting changes to override sliders properly)",
        R"(- Started adding some main menu tips)",
        R"(- Updated Discord app ID (for neosu->neomod rename))",
        R"(- Made release downloads smaller)",
    };
    changelogs.push_back(std::move(v43_07));

    CHANGELOG v43_06;
    v43_06.title = "43.06 (2026-03-07)";
    v43_06.changes = {
        R"(- Added "Freeze Frame" and "Traceable" mods)",
        R"(  - Currently experimental (does not affect score/PP))",
        R"(  - Note: compatibility with Hidden is intentional!)",
        R"(- Added "pausemenu_button_delay" ConVar to prevent accidental insta-retry/quit)",
        R"(- Added ingame scoreboard preview for HUD options adjustments)",
        R"(- Slightly improved progress indicator (pie chart) positioning behavior)",
        R"(- Fixed WebSocket connection closures being ignored on native client)",
        R"(- Fixed cases where "click to continue" became unclickable)",
        R"(- Fixed volume overlay eating pause menu up/down inputs)",
    };
    changelogs.push_back(std::move(v43_06));

    CHANGELOG v43_05;
    v43_05.title = "43.05 (2026-02-24)";
    v43_05.changes = {
        R"(- Added support for customizing the skin used for fallback/missing elements (shift+click on a skin in the skin list))",
        R"(- Added "Download maps" button in multiplayer rooms)",
        R"(- Improved performance with the SDL_gpu renderer)",
        R"(- Fixed pausing not working if done within 5 seconds of finishing a previous map)",
        R"(- Fixed updater not setting executable permissions on Linux)",
        R"(- Fixed keylock behaving differently when using mouse instead of keyboard binds)",
        R"(- Fixed quick-seek jumping by milliseconds instead of seconds)",
        R"(- Fixed multiplayer lobby showing duplicate rooms)",
        R"(- Fixed multiplayer map not updating while player is looking at the score screen)",
        R"(- Fixed WebSocket connections silently dying)",
    };
    changelogs.push_back(std::move(v43_05));

    CHANGELOG v43_04;
    v43_04.title = "43.04 (2026-02-19)";
    v43_04.changes = {
        R"(- Added support for WebSocket connections)",
        R"(- Client will now leave multiplayer when the match gets closed)",
        R"(- Fixed scores getting saved even when leaving a map early)",
        R"(- Made slider keylock more lenient to match stable)",
    };
    changelogs.push_back(std::move(v43_04));

    CHANGELOG v43_03;
    v43_03.title = "43.03 (2026-02-19)";
    v43_03.changes = {
        R"(- Fixed overwriting externally-imported McOsu configs (sorry))",
        R"(- Fixed !mp abort not sending the player back to the match room)",
        R"(- Fixed sliders playing hitsounds incorrectly)",
        R"(- Fixed slider hit animations (support multiple at once on head/tail))",
    };
    changelogs.push_back(std::move(v43_03));

    CHANGELOG v43_02;
    v43_02.title = "43.02 (2026-02-17)";
    v43_02.changes = {
        R"(- Renamed neosu to neomod (https://neomod.net/))",
        R"(- Added "notify" and "toast" commands for servers)",
        R"(- Client now sends multiplayer death packet immediately)",
        R"(- Fixed avatar loading getting stuck)",
        R"(- Fixed song browser leaderboards being jittery)",
        R"(- Fixed users list not getting filled on login)",
        R"(- Unsquished beatmap thumbnails in download screen)",
    };
    changelogs.push_back(std::move(v43_02));

    CHANGELOG v43_01;
    v43_01.title = "43.01 (2026-02-15)";
    v43_01.changes = {
        R"(- Fixed not being able to select a map in multiplayer)",
        R"(- (Windows/Web) Fixed score/combo number text not working at all)",
        R"(- (Web) Fixed not being able to press left/right mouse button at the same time)",
    };
    changelogs.push_back(std::move(v43_01));

    CHANGELOG v43_00;
    v43_00.title = "43.00 (2026-02-15)";
    v43_00.changes = {
        R"(- Added initial support for pre-calculating star rating for various mod/rate combinations)",
        R"(  - Currently included: 9 rates between 0.75x and 1.5x, and for each rate, 6 unique mod combinations (valid combos of nomod/HR/HD/EZ))",
        R"(- Added an SDL_gpu-based renderer (Vulkan or D3D12))",
        R"(  - Currently requires "-sdlgpu" or "-gpu" to be passed as a launch option; use "-sdlgpu vulkan" to prefer Vulkan over D3D12 on Windows)",
        R"(- Added WASM releases (https://neomod.net/online/))",
        R"(- Improved OAuth login flow)",
        R"(- Improved user avatar/direct screen thumbnail loading responsiveness)",
        R"(- Made "Click on the orange cursor to continue play!" actually accurate)",
        R"(- Fixed notification toasts getting drawn in the wrong order)",
        R"(- Fixed selected collection jumping around unexpectedly)",
        R"(- Updated BASS to fix some offset issues (e.g. https://osu.ppy.sh/beatmapsets/246733 ))",
    };
    changelogs.push_back(std::move(v43_00));

    CHANGELOG v42_01;
    v42_01.title = "42.01 (2026-02-03)";
    v42_01.changes = {
        R"(- Added loudness normalization for SoLoud)",
        R"(- Added -headless launch option to start without a visible window)",
        R"(- Fixed missing 'x' on combo indicator)",
        R"(- Fixed multiple crashes)",
        R"(- Fixed some skin elements failing to load)",
        R"(- Reduced overall memory usage)",
        R"(- Tweaked SoLoud audio offset to match lazer)",
    };
    changelogs.push_back(std::move(v42_01));

    CHANGELOG v42_00;
    v42_00.title = "42.00 (2026-01-30)";
    v42_00.changes = {
        R"(- Added Song Browser right click->Export Collection and Export Beatmapset)",
        R"(  - Note that all of the difficulties from the beatmapset in a collection will be archived, not just the difficulty in the collection itself.)",
        R"(- Added button to import McOsu collections/scores/settings (from Steam or by manual folder selection))",
        R"(- Added Linux ARM64 releases)",
        R"(- Visual updates:)",
        R"(  - Fixed carousel buttons' menu-button-background image being incorrectly scaled)",
        R"(  - Updated song browser group/sort label appearance and improved button positioning at various UI scales)",
        R"(  - Improved font rendering performance and fixed characters being cut off around the edges at higher UI scales)",
        R"(  - Added thousands separators for score/combo text everywhere)",
        R"(  - Changed tooltip backgrounds to be semi-transparent)",
        R"(  - Improved fullscreening behavior (probably))",
        R"(- Audio updates:)",
        R"(  - Added asio_freq convar to allow custom sample rates on BASSASIO)",
        R"(  - Added universal_offset_norate convar and options menu option to set a constant, unscaled music offset)",
        R"(  - Improved SoLoud audio offset behavior to better match BASS (fixed desync when changing rates))",
        R"(  - Optimized SoLoud rate changing to help with audio crackling on lower-end setups or small buffer sizes)",
        R"(- Misc. bug fixes:)",
        R"(  - Fixed crashing when trying to enter song browser with an empty osu! folder)",
        R"(  - Fixed crashing when deleting entire collections)",
        R"(  - Fixed map downloads not starting until all map thumbnails are loaded)",
        R"(  - Fixed issues related to handling scores with the exact same submission timestamp)",
        R"(  - Fixed loading of skin elements with mismatched combo/score/hitcircle prefix (from skin.ini) casing on Linux)",
        R"(- Added CPU/RAM usage tracking to VProf (Shift+F11->CTRL+Tab))",
    };
    changelogs.push_back(std::move(v42_00));

    CHANGELOG v41_14;
    v41_14.title = "41.14 (2026-01-10)";
    v41_14.changes = {
        R"(- Song browser:)",
        R"(  - Fixed carousel buttons being cut off when using skins with a transparent top/bottom bar)",
        R"(  - Updated carousel to scroll to the currently selected beatmap when changing collection/grouping mode)",
        R"(  - Improved performance further, especially with "Prefer metadata in original language" enabled)",
        R"(- Database/beatmap importing:)",
        R"(  - Added detection for corrupt osu!.db beatmap databases and fixed some other database save/load issues)",
        R"(  - Fixed newly-imported beatmaps not being saved if the database is reloaded (with F5))",
        R"(  - Fixed duplicate neomod_maps.db entries being saved)",
        R"(  - Fixed a crash that occurred when only a single beatmap is installed)",
        R"(  - Fixed an issue causing "Alphanumeric group wasn't initialized!" logs to show up when auto-importing .osz files)",
        R"(- Fixed issues causing fullscreen to not work properly in some cases)",
        R"(- Improved more incorrect/unexpected UI behavior in general (e.g. right click context menu focus for song buttons))",
        R"(- Fixed tablet motion being ignored with raw input enabled)",
        R"(- Fixed mod selector reset/close buttons no longer working)",
    };
    changelogs.push_back(std::move(v41_14));

    CHANGELOG v41_13;
    v41_13.title = "41.13 (2026-01-02)";
    v41_13.changes = {
        R"(- Song browser:)",
        R"( - Improved scrolling behavior and performance)",
        R"( - Updated top-left artist/title font for sharper text)",
        R"( - Merged some nice features from McOsu (from @McKay))",
        R"(  - Added Options > Songbrowser > "Song Buttons Velocity Animation)",
        R"(  - Added Options > Songbrowser > "Song Buttons Curved Layout)",
        R"(  - Updated song buttons to have the velocity animation disabled by default)",
        R"(  - Updated "Sort by Artist" to secondarily sort by title)",
        R"(- Score results screen:)",
        R"(  - Better match stable skin behavior for 300/100/50 hiresult images (use non-animated variants if possible))",
        R"(  - Fix incorrect AR/CS/HP/OD being shown for most mod combinations)",
        R"(- In-game scoreboard can now also be sorted by pp, misscount, accuracy or combo))",
        R"(- Multiplayer matches now always have the "No Pausing" mod enabled)",
        R"(- Online Beatmaps screen:)",
        R"(  - Added a checkbox to only see ranked beatmaps)",
        R"(  - Added a hoverable icon for each beatmapset difficulty)",
        R"(  - Added background thumbnails)",
        R"(  - Fixed results after map 100 not getting fetched correctly)",
        R"(  - Improved performance)",
        R"(- Replay viewer now auto-skips sections that the player has skipped)",
        R"(- Fixed issues with mouse scroll events being applied to layered UI elements simultaneously)",
        R"(- Fixed icons (options menu categories, etc.) being offset when changing DPI)",
    };
    changelogs.push_back(std::move(v41_13));

    CHANGELOG v41_12;
    v41_12.title = "41.12 (2025-12-27)";
    v41_12.changes = {
        R"(- Added loading spinner for online beatmap search queries)",
        R"(- Fixed map backgrounds being drawn in places they shouldn't be)",
        R"(- Fixed online beatmaps screen not always detecting installed beatmaps)",
        R"(- Fixed some 2B drawing issues (e.g. : https://osu.ppy.sh/beatmapsets/613791#osu/1294898 ))",
        R"(- Fixed some edge case map loading issues (e.g. : https://osu.ppy.sh/beatmapsets/1397110/#osu/2883509 ))",
        R"(- Fixed beatmaps being stuck on old PPv2 versions (bumped database version))",
        R"(- Fixed slightly incorrect PP sorting in the user stats screen)",
        R"(- Improved songbrowser performance when song grouping is active)",
        R"(- Improved background star/PPv2 calc performance, and lowered memory usage)",
    };
    changelogs.push_back(std::move(v41_12));

    CHANGELOG v41_11;
    v41_11.title = "41.11 (2025-12-24)";
    v41_11.changes = {
        R"(- Merged updated PPv2 ver. 20251007 from McOsu (thanks @Givikap120))",
        R"(  - See https://osu.ppy.sh/home/news/2025-10-29-performance-points-star-rating-updates)",
        R"(- Added "Boost hitsound volume" option to make hitsounds slightly louder than usual)",
        R"(- Added online beatmap browsing/downloading screen)",
        R"(- Re-added DT/NC/HT labels when speed override is exactly 1.5x/0.75x)",
        R"(- Fixed inaccurate beatmap BPM values)",
        R"(- Fixed song browser up/down arrow key navigation)",
    };
    changelogs.push_back(std::move(v41_11));

    CHANGELOG v41_10;
    v41_10.title = "41.10 (2025-12-05)";
    v41_10.changes = {
        R"(- Added -console launch option to open a separate console window on Windows)",
        R"(- Added -info launch option to print OpenGL information)",
        R"(- Added support for media keyboard buttons (play/pause/prev/next))",
        R"(- Fixed being unable to chat during gameplay)",
        R"(- Fixed colors being wrong in fullscreen on Windows on AMD cards)",
        R"(- Fixed mod selection animations)",
        R"(- Fixed restarting a map not keeping nightcore pitch)",
        R"(- Fixed multiple SoLoud specific issues:)",
        R"(  - Clicking/popping when looping a song)",
        R"(  - Rare deadlock/freeze when switching devices)",
        R"(  - Selected audio device not always getting saved)",
        R"(  - Volume sometimes getting set to 100% when switching devices)",
        R"(- Improved login error messages)",
        R"(- Made window resizing smoother)",
        R"(- Updated osu! version to b20251128.1)",
    };
    changelogs.push_back(std::move(v41_10));

    CHANGELOG v41_09;
    v41_09.title = "41.09 (2025-11-28)";
    v41_09.changes = {
        R"(- Added "snd_rate_transpose_algorithm" ConVar to adjust rate changer quality)",
        R"(- Added option to draw map backgrounds in discord rich presence)",
        R"(- Added environment variables "SOLOUD_MINIAUDIO_DRIVER" and "SOLOUD_SDL_DRIVER" to control OS-level output backend)",
        R"(  - Mainly relevant to non-Windows users: https://github.com/whrvt/neoloud/commit/5dd9074f159cc1462f3f2146f67b33bd56d54911)",
        R"(- Various performance and audio latency improvements)",
        R"(- Removed combobreak sound when pressing wrong key with Alternate mod)",
        R"(- Renamed Full Alternate to Alternate)",
        R"(- Improved the reliability of avatar images showing up when they're supposed to)",
        R"(- Improved gameplay animation smoothness (position interpolator fixes))",
        R"(- Fixed incorrect beatmap hitsound volumes and samplesets being used)",
        R"(- Fixed some replay playback bugs)",
        R"(- Fixed multiplayer matches failing to start)",
        R"(- Fixed multiplayer room screen missing ready button and freemods checkbox)",
        R"(- Fixed nightcore/daycore not speeding up/slowing down the map with SoLoud)",
        R"(- Fixed multiple songbrowser and collection management issues:)",
        R"(  - Beatmap difficulties are now properly grouped by mapset when searching in "No Grouping" mode)",
        R"(  - All collections are now sorted alphabetically)",
        R"(  - Deleting/renaming collections now works properly)",
        R"(- Fixed audio clicks/pops with certain looped sounds when using SoLoud (e.g. some spinner-spin sounds))",
        R"(- Fixed some options menu/back button layout issues)",
        R"(- Fixed crashing when importing beatmaps during gameplay)",
        R"(- Fixed some cases of memory corruption from certain database import combinations)",
    };
    changelogs.push_back(std::move(v41_09));

    CHANGELOG v41_08;
    v41_08.title = "41.08 (2025-11-14)";
    v41_08.changes = {
        R"(- .osk/.osz files in the maps/ and skins/ directories are now automatically imported)",
        R"(- Added option to enable raw keyboard input on Windows)",
        R"(- Added ConVar to select resampler used for SoLoud (snd_soloud_resampler: "point", "linear", "catmull-rom"))",
        R"(- Added "No pausing" mod)",
        R"(- Background thumbnails will no longer show in Discord Rich Presence if they are disabled in-game)",
        R"(- Fixed command convars like "help" and "find" not working)",
        R"(- Fixed options menu focus in multiplayer rooms)",
        R"(- Fixed UI scaling bugs)",
        R"(- Updated SDL to fix Windows 32-bit builds)",
        R"(- Added "fps_limiter_nobusywait" ConVar (don't use it))",
    };
    changelogs.push_back(std::move(v41_08));

    CHANGELOG v41_07;
    v41_07.title = "41.07 (2025-11-09)";
    v41_07.changes = {
        R"(- Added crash dump generation support (send us the .dmp file next to neomod.exe if the game crashes))",
        R"(- Added option to use BASSWASAPI event callbacks (similar to https://github.com/ppy/osu-framework/pull/6651 ))",
        R"(- Added the experimental DirectX11 renderer to the regular build configuration (run with the -dx11 launch option to test))",
        R"(- Center cursor when starting a map with FPoSu)",
        R"(- Improved resampling algorithm for SoLoud (now Catmull-Rom vs linear))",
        R"(- Improved performance with raw input enabled on Windows)",
        R"(- Allowed UI scales under 100% (if set from console/config))",
        R"(- Fixed spinner transparency and uncentered spinner approach circles)",
        R"(- Fixed sliderslide sounds never playing)",
        R"(- Fixed font size/scaling not updating when DPI scale changed)",
        R"(- Fixed options menu not being transparent enough)",
        R"(- Fixed large skin back buttons covering up the options menu)",
        R"(- Fixed auto-updater for the third time)",
        R"(- Fixed cursor visibility when pausing autoplay)",
        R"(- Fixed pp strain graphs not updating)",
        R"(- Fixed windowed resolution not getting saved)",
        R"(- Updated FPS counter to use colors based on monitor refresh rate)",
        R"(- Updated osu! version to b20251102.1)",
    };
    changelogs.push_back(std::move(v41_07));

    CHANGELOG v41_06;
    v41_06.title = "41.06 (2025-10-30)";
    v41_06.changes = {
        R"(- Added timestamped inputs (aka. "Click Between Frames"))",
        R"(- Added WASAPI exclusive support to SoLoud when using MiniAudio)",
        R"(- Added "Team" leaderboard filter)",
        R"(- Fixed "CursorExpand: 1" skins)",
        R"(- Fixed a crash when switching skins)",
        R"(- Fixed a rare case where music would desync on SoLoud)",
        R"(- Fixed background brightness flashbang)",
        R"(- Fixed NoFail staying on after seeking)",
        R"(- Fixed glitchy seeking/restarting on BASS)",
        R"(- Fixed keyboard not registering after quickly exiting a map before it starts)",
        R"(- Fixed slider hitreg)",
        R"(- Fixed unpause confirmation circle being clickable on the same frame as the continue button (configurable as "unpause_continue_delay")",
        R"(- Improved ingame statistics font rendering at small sizes)",
        R"(- Improved skin support for spinners (still lots more to fix))",
        R"(- Improved window minimize/refocus behavior)",
        R"(- Screenshots taken in letterboxed mode will now be cropped by default)",
        R"(- Updated FPS counter to support frametimes above 10,000 fps)",
    };
    changelogs.push_back(std::move(v41_06));

    CHANGELOG v41_05;
    v41_05.title = "41.05 (2025-10-22)";
    v41_05.changes = {
        R"(- Fixed cursor being visible at screen edges)",
        R"(- Fixed random crashes while online)",
        R"(- Fixed some skins not loading properly)",
    };
    changelogs.push_back(std::move(v41_05));

    CHANGELOG v41_04;
    v41_04.title = "41.04 (2025-10-21)";
    v41_04.changes = {
        R"(- Added "Singletap" and "No keylock" mods (for 1 key and 3/4 key players))",
        R"(- Merged updated PPv2 ver. 20250306 from McOsu (current))",
        R"(- Added an option/ConVar to disable HP drain entirely (disables online score submission))",
        R"(- Added an experimental DirectX11 renderer backend (for Windows, and Linux through dxvk-native))",
        R"(  - If the build has both OpenGL and DirectX11, OpenGL will be used by default, the -dx11 launch argument can choose DX11)",
        R"(  - Not currently enabled for release builds, due to extra dependencies (to be ironed out in the future!))",
        R"(- Fixed ingame total stars/total pp statistics not updating)",
        R"(- Added file logging (in logs/ subdirectory); improved logging performance)",
        R"(- Improved text rendering performance (e.g. statistics, song browser info))",
    };
    changelogs.push_back(std::move(v41_04));

    CHANGELOG v41_03;
    v41_03.title = "41.03 (2025-09-22)";
    v41_03.changes = {
        R"(- Added Escape confirmation for leaving multiplayer room)",
        R"(- Changed some default settings to be less annoying)",
        R"(- Fixed accuracy-restricting mods not working)",
        R"(- Fixed beatmap downloads not working)",
        R"(- Fixed chat not switching to new channels automatically)",
        R"(- Fixed incorrect number of search matches)",
        R"(- Fixed main menu backrgound showing missing texture)",
        R"(- Fixed own messages being shown in chat ticker)",
        R"(- Fixed some HiDPI issues)",
        R"(- Moved settings to more intuitive locations)",
        R"(- Multiplayer matches will now show [no map] instead of a red username)",
        R"(- Reduced status change notification spam)",
        R"(- Scaled setting icons to not get hidden behind the back button in some skins)",
    };
    changelogs.push_back(std::move(v41_03));

    CHANGELOG v41_02;
    v41_02.title = "41.02 (2025-09-20)";
    v41_02.changes = {
        R"(- Added "Open Beatmap Folder" context menu option)",
        R"(- Added transition animation for main menu background)",
        R"(- Fixed beatmap combo color setting not getting imported)",
        R"(- Fixed pressing F8/F9 while offline not opening settings menu)",
        R"(- Fixed score submission warning showing more than once while seeking)",
        R"(- Moved "Online" section to the top of the settings menu)",
        R"(- Score filtering method is now saved across restarts)",
        R"(- Shift-hovering a score now shows which client created it)",
        R"(- More rendering performance optimizations)",
    };
    changelogs.push_back(std::move(v41_02));

    CHANGELOG v41_01;
    v41_01.title = "41.01 (2025-09-17)";
    v41_01.changes = {
        R"(- Fixed multiple easy-to-trigger crashes while logged in)",
        R"(- Fixed online leaderboards from ez-pp.farm)",
        R"(- Fixed some song select performance issues with new user profiles)",
        R"(- Fixed some audio-related issues)",
        R"(  - Users on very low end PCs with audio dropouts can try the "-sound soloud-nt" (or "-sound bass") executable launch argument)",
        R"(- Added a new "pen_input" ConVar as a way to potentially work around tablet issues on Wayland)",
        R"(  - On by default, you probably don't need to touch this)",
    };
    changelogs.push_back(std::move(v41_01));

    CHANGELOG v41_00;
    v41_00.title = "41.00 (2025-09-17)";
    v41_00.changes = {
        R"(- Added leaderboard filters)",
        R"(- Added support for OAuth login servers)",
        R"(- Added ability for servers to override game settings)",
        R"(- Added ability for skins to override game settings)",
        R"(- Added support for tablet/pen input without OpenTabletDriver (e.g. native tablet drivers))",
        R"(- Changed default server to neomod.net)",
        R"(- Changed default sound engine to SoLoud)",
        R"(  - BASS can still be used from the neomod-BASS shortcut, or running with "-sound bass" appended to launch options)",
        R"(- Re-added integration for file/url associations on Windows)",
        R"(- Added support for Discord integration on Linux (thanks @NelloKudo))",
        R"(- Fixed crashes when loading song folders directly without an osu!.db)",
        R"(- Fixed crash when reloading songs list)",
        R"(- Fixed leaderboards pp not using correct AR/OD values)",
        R"(- Fixed multiplayer mod selection menu)",
        R"(- Fixed user presence/stats getting requested too often)",
        R"(- More rendering performance optimizations)",
    };
    changelogs.push_back(std::move(v41_00));

    CHANGELOG v40_03;
    v40_03.title = "40.03 (2025-08-27)";
    v40_03.changes = {
        R"(- Fixed certain maps failing to load correctly (hitsound parsing problems))",
        R"(- Fixed HP drain and geki/katu hit results (new combo always started at 2))",
        R"(- Small audio improvements and fixes (for BASS and SoLoud))",
    };
    changelogs.push_back(std::move(v40_03));

    CHANGELOG v40_02;
    v40_02.title = "40.02 (2025-08-25)";
    v40_02.changes = {
        R"(- Added setting to display map titles in their original language)",
        R"(- Added support for per-hitobject hitsounds, sample sets and volume)",
        R"(- Fixed pause loop playing after quitting a map)",
        R"(- Fixed Shift+F2 not working in song browser)",
        R"(- Fixed seeking or restarting sometimes resulting in bugged hitobjects)",
        R"(- Fixed speed mods not always getting applied)",
        R"(- Fixed strain graphs in seeking overlay)",
        R"(- Improved performance)",
        R"(- Reduced input lag by 1 frame)",
        R"(- Seeking during gameplay will now enable NoFail)",
    };
    changelogs.push_back(std::move(v40_02));

    CHANGELOG v40_01;
    v40_01.title = "40.01 (2025-08-16)";
    v40_01.changes = {
        R"(- Added cursor smoke)",
        R"(- Added a new command line launch option to enable global MSAA)",
        R"(  - Run neomod with "-aa 2" (in the "Target" field for the shortcut on Windows) for 2x MSAA; up to 16x is supported)",
        R"(- Fixed chat toasts always being visible during gameplay)",
        R"(- Fixed beatmapset difficulties not always being sorted by difficulty)",
        R"(- Fixed tablet/mouse breakage)",
        R"(- Improved the quality of the main menu cube)",
        R"(- Updated osu! version to b20250815)",
    };
    changelogs.push_back(std::move(v40_01));

    CHANGELOG v40_00;
    v40_00.title = "40.00 (2025-08-09)";
    v40_00.changes = {
        R"(- Added chat ticker)",
        R"(- Added chat/screenshot/status notifications)",
        R"(- Re-added local user stats)",
        R"(- Re-added FPoSu 3D skybox support)",
        R"(- Fixed avatar downloads getting stuck)",
        R"(- Fixed crash when skin is missing spinner sounds)",
        R"(- Fixed circles not being clickable while spinner is active)",
        R"(- Fixed extended chat console flickering)",
        R"(- Switched to SDL3 platform backend)",
    };
    changelogs.push_back(std::move(v40_00));

    CHANGELOG v39_02;
    v39_02.title = "39.02 (2025-08-02)";
    v39_02.changes = {
        R"(- Fixed crash when saving score (and others))",
        R"(- Fixed auto-updater failing to update)",
    };
    changelogs.push_back(std::move(v39_02));

    CHANGELOG v39_01;
    v39_01.title = "39.01 (2025-08-02)";
    v39_01.changes = {
        R"(- Added "bleedingedge" release stream)",
        R"(- Added a "keep me signed in" checkbox next to the login button)",
        R"(- Added ability to import McOsu/neomod/stable collections and scores from database files)",
        R"(- Adjusted hit windows to match stable)",
        R"(- Added fps_max_menu setting, to limit framerate differently in menus and gameplay)",
        R"(- Added customizable chat word ignore list)",
        R"(- Added setting to keep chat visible during gameplay)",
        R"(- Added setting to hide spectator list)",
        R"(- Added setting to automatically send currently played map to spectators)",
        R"(- Fixed collections not displaying all available maps)",
        R"(- Fixed keys being counted before first hitobject)",
        R"(- Fixed "RawInputBuffer" option on Windows, should work much more reliably)",
        R"(- Fixed search text being hidden under some skin elements)",
    };
    changelogs.push_back(std::move(v39_01));

    CHANGELOG v39_00;
    v39_00.title = "39.00 (2025-07-27)";
    v39_00.changes = {
        R"(- Added the SoLoud audio backend, as an alternative to BASS)",
        R"(  - Currently selectable by passing "-sound soloud" to the launch arguments, Windows builds have shortcuts provided to do so)",
        R"(  - Latency should be much lower than regular BASS)",
        R"(  - BASS will remain as default for the foreseeable future, but testing is highly encouraged)",
        R"(  - No exclusive mode support or loudness normalization yet)",
        R"(- Added support for parsing McOsu "scores.db" databases for local scores, just put the scores.db in the same folder as neomod)",
        R"(- Added initial support for loading beatmaps without an osu!.db (raw loading))",
        R"(  - Used either when an osu!.db doesn't exist in the selected osu! folder, or when the "osu_database_enabled" ConVar is set to 0)",
        R"(  - The osu folder should be set somewhere that contains "Skins/" and "Songs/" as subfolders)",
        R"(- Added "Max Queued Frames" slider to options menu (and associated renderer logic), for lower input lag)",
        R"(- Crop screenshots to the internal/letterboxed osu! resolution, instead of keeping the black borders)",
        R"(- Added "Sort Skins Alphabetically" option, for sorting skins in a different order (ignoring prefixes))",
        R"(- Added support for filtering by "creator=" in the song browser)",
        R"(- Re-added support for FPoSu in multiplayer matches)",
        R"(- Implemented support for canceling login attempts by right clicking loading button)",
        R"(  - Login request timeouts should usually be detected and automatically canceled, but this may not always be possible)",
        R"(- Stop storing passwords as plaintext)",
        R"(- Optimized song browser initial load time)",
        R"(- Optimized ingame HUD rendering performance)",
        R"(- Fixed networking-related crashes)",
        R"(- Fixed many memory leaks and reduced memory usage)",
    };
    changelogs.push_back(std::move(v39_00));

    CHANGELOG v38_00;
    v38_00.title = "38.00 (2025-07-13)";
    v38_00.changes = {
        R"_(- Added user list interface (F9, aka. "Extended Chat Console"))_",
        R"(- Added support for older osu!.db versions (~2014))",
        R"(- Fixed beatmap downloads sometimes not getting saved correctly)",
        R"(- Fixed LOGOUT packet triggering errors on some servers)",
        R"(- Greatly optimized skin dropdown list performance, for users with many skins)",
        R"(- Improved clarity of beatmap background thumbnails (enabled mipmapping to reduce aliasing))",
        R"(- Added CJK/Unicode font support (skin dropdowns, chat, other text))",
        R"(  - Missing font fallback list is currently hardcoded, will be expanded and improved in the future)",
        R"(- Added support for raw input/sensitivity on Linux)",
        R"_(- Added option to disable cursor confinement during gameplay - "Confine Cursor (NEVER)")_",
        R"(- Allowed left/right CTRL/ALT/SHIFT keys to be mapped independently)",
        R"(- Fixed letterboxed mode cutting off GUI/HUD elements strangely)",
        R"(- Fixed crashing on partially corrupt scores databases)",
        R"(- Fixed rate change slider having a much smaller range than it should)",
        R"(- Fixed leaderboard scores showing the wrong AR/OD for non-HT/DT rate-changed plays)",
        R"(- Updated osu! version to b20250702.1)",
    };
    changelogs.push_back(std::move(v38_00));

    CHANGELOG v37_03;
    v37_03.title = "37.03 (2025-03-09)";
    v37_03.changes = {
        R"(- Added missing mode-osu.png)",
        R"(- Fixed search bar not being visible on some resolutions)",
        R"(- Updated osu! version to b20250309.2)",
    };
    changelogs.push_back(std::move(v37_03));

    CHANGELOG v37_02;
    v37_02.title = "37.02 (2025-01-28)";
    v37_02.changes = {
        R"(- Added support for mode-osu skin element)",
        R"(- Fixed "Draw Background Thumbnails in SongBrowser" setting)",
        R"(- Fixed UR bar scaling setting being imported incorrectly)",
        R"(- Improved rendering of scores list)",
        R"(- Removed back button height limit)",
    };
    changelogs.push_back(std::move(v37_02));

    CHANGELOG v37_01;
    v37_01.title = "37.01 (2025-01-27)";
    v37_01.changes = {
        R"(- Added support for back button skin hacks)",
        R"(- Added windowed_resolution convar (window size will now be saved))",
        R"(- Changed user card to be compatible with more skins)",
        R"(- Improved rendering of grade/ranking skin elements)",
        R"(- Improved rendering of song info text/background)",
    };
    changelogs.push_back(std::move(v37_01));

    CHANGELOG v37_00;
    v37_00.title = "37.00 (2025-01-26)";
    v37_00.changes = {
        R"(- Added support for song browser skin elements)",
        R"(- Added file handlers for .osk, .osr, and .osz formats)",
        R"(- Fixed interface animations not playing at the correct speed)",
        R"(- Fixed crash when starting beatmap with live pp/stars enabled)",
        R"(- Fixed dropdowns in the options menu (such as skin select))",
        R"(- Updated osu! folder detection)",
        R"(- Updated osu! version to b20250122.1)",
    };
    changelogs.push_back(std::move(v37_00));

    CHANGELOG v36_06;
    v36_06.title = "36.06 (2025-01-08)";
    v36_06.changes = {
        R"(- Added support for new osu!.db format)",
    };
    changelogs.push_back(std::move(v36_06));

    CHANGELOG v36_05;
    v36_05.title = "36.05 (2024-12-26)";
    v36_05.changes = {
        R"(- Fixed crash when loading old scores)",
        R"(- Fixed crash when alt-tabbing)",
        R"(- Improved Discord integration)",
        R"(- Linux: Fixed osu!stable settings import)",
    };
    changelogs.push_back(std::move(v36_05));

    CHANGELOG v36_04;
    v36_04.title = "36.04 (2024-12-11)";
    v36_04.changes = {
        R"(- Settings will now auto-import from osu!stable on first launch)",
        R"(- You can also re-import them manually from the settings menu)",
        R"(- Fixed Discord integration being retarded)",
        R"(- Linux: Fixed crash when osu!folder wasn't set)",
    };
    changelogs.push_back(std::move(v36_04));

    CHANGELOG v36_03;
    v36_03.title = "36.03 (2024-11-24)";
    v36_03.changes = {
        R"(- Added checkbox to disable auto-updater)",
        R"(- Added Discord Rich Presence integration)",
        R"(- Fixed live pp calculations)",
        R"(- Updated neomod icon)",
    };
    changelogs.push_back(std::move(v36_03));

    CHANGELOG v36_02;
    v36_02.title = "36.02 (2024-11-16)";
    v36_02.changes = {
        R"(- Added toast notifications)",
        R"(- Updated star/pp algorithms (thanks @Khangaroo and @McKay))",
        R"(- Updated osu! version to b20241030)",
    };
    changelogs.push_back(std::move(v36_02));

    CHANGELOG v36_01;
    v36_01.title = "36.01 (2024-09-25)";
    v36_01.changes = {
        R"(- Fixed crash when opening song browser)",
    };
    changelogs.push_back(std::move(v36_01));

    CHANGELOG v36_00;
    v36_00.title = "36.00 (2024-09-24)";
    v36_00.changes = {
        R"(- Added "Actual Flashlight" mod)",
        R"(- Added "Rank Achieved" sort option)",
        R"(- Added BPM song grouping)",
        R"(- Added keybind to open skin selection menu)",
        R"(- Added option to change pitch based on hit accuracy)",
        R"(- Added retry/watch buttons on score screen)",
        R"(- Added slider instafade setting)",
        R"(- Fixed "Personal Best" score button not being clickable)",
        R"(- Fixed local scores not saving avatar)",
        R"(- Fixed song buttons not always displaying best grade)",
        R"(- Fixed map settings (like local offset) not getting saved)",
        R"(- Fixed Nightcore getting auto-selected instead of Double Time in some cases)",
        R"(- Improved loudness normalization)",
        R"(- Merged pp calculation optimizations from McOsu)",
        R"(- Optimized database loading)",
        R"(- Removed custom HP drain (use nofail instead))",
        R"(- Removed mandala mod, random mod)",
        R"(- Removed rosu-pp)",
        R"(- Updated osu! version to b20240820.1)",
        R"(- Linux: Fixed "Skin.ini" failing to load)",
        R"(- Windows: Fixed collections/maps/scores not getting saved)",
    };
    changelogs.push_back(std::move(v36_00));

    CHANGELOG v35_09;
    v35_09.title = "35.09 (2024-07-03)";
    v35_09.changes = {
        R"(- Added keybind to toggle current map background)",
        R"(- Fixed beatmaps not getting selected properly in some cases)",
        R"(- Fixed crash when osu! folder couldn't be found)",
        R"(- Fixed mod selection not being restored properly)",
        R"(- Fixed skin selection menu being drawn behind back button)",
    };
    changelogs.push_back(std::move(v35_09));

    CHANGELOG v35_08;
    v35_08.title = "35.08 (2024-06-28)";
    v35_08.changes = {
        R"(- Added ability to import .osk and .osz files (drop them onto the neomod window))",
        R"(- Added persistent map database (downloaded or imported maps stay after restarting the game))",
        R"(- Added skin folder)",
        R"(- Now publishing 32-bit releases (for PCs running Windows 7))",
        R"(- Fixed songs failing to restart)",
    };
    changelogs.push_back(std::move(v35_08));

    CHANGELOG v35_07;
    v35_07.title = "35.07 (2024-06-27)";
    v35_07.changes = {
        R"(- Added sort_skins_by_name convar)",
        R"(- Added setting to prevent servers from replacing the main menu logo)",
        R"(- Chat: added missing chat commands)",
        R"(- Chat: added missing keyboard shortcuts)",
        R"(- Chat: added support for user links)",
        R"(- Chat: improved map link support)",
        R"(- Fixed freeze when switching between songs in song browser)",
        R"(- Lowered audio latency for default (not ASIO/WASAPI) output)",
    };
    changelogs.push_back(std::move(v35_07));

    CHANGELOG v35_06;
    v35_06.title = "35.06 (2024-06-17)";
    v35_06.changes = {
        R"(- Added cursor trail customization settings)",
        R"(- Added instafade checkbox)",
        R"(- Added more UI sounds)",
        R"(- Added submit_after_pause convar)",
        R"(- Chat: added support for /me command)",
        R"(- Chat: added support for links)",
        R"(- Chat: added support for map links (auto-downloads))",
        R"(- Chat: added support for multiplayer invite links)",
        R"(- FPS counter will now display worst frametime instead of current frametime)",
        R"(- Improved song browser performance)",
        R"(- Skins are now sorted alphabetically, ignoring meme characters)",
        R"(- Unlocked osu_drain_kill convar)",
    };
    changelogs.push_back(std::move(v35_06));

    CHANGELOG v35_05;
    v35_05.title = "35.05 (2024-06-13)";
    v35_05.changes = {
        R"(- Fixed Artist/Creator/Title sorting to be in A-Z order)",
        R"(- Improved sound engine reliability)",
        R"(- Removed herobrine)",
    };
    changelogs.push_back(std::move(v35_05));

    CHANGELOG v35_04;
    v35_04.title = "35.04 (2024-06-11)";
    v35_04.changes = {
        R"(- Changed "Open Skins folder" button to open the currently selected skin's folder)",
        R"(- Fixed master volume control not working on exclusive WASAPI)",
        R"(- Fixed screenshots failing to save)",
        R"(- Fixed skins with non-ANSI folder names failing to open on Windows)",
        R"(- Fixed sliderslide and spinnerspin sounds not looping)",
        R"(- Improved sound engine reliability)",
        R"(- Re-added strain graphs)",
        R"(- Removed sliderhead fadeout animation (set osu_slider_sliderhead_fadeout to 1 for old behavior))",
    };
    changelogs.push_back(std::move(v35_04));

    CHANGELOG v35_03;
    v35_03.title = "35.03 (2024-06-10)";
    v35_03.changes = {
        R"(- Added SoundEngine auto-restart settings)",
        R"(- Disabled FPoSu noclip by default)",
        R"(- Fixed auto mod staying on after Ctrl+clicking a map)",
        R"(- Fixed downloads sometimes failing on Windows)",
        R"(- Fixed recent score times not being visible in leaderboards)",
        R"(- Fixed restarting map while watching a replay)",
        R"(- Improved sound engine reliability)",
        R"(- Re-added win_snd_wasapi_exclusive convar)",
        R"(- User mods will no longer change when watching a replay or joining a multiplayer room)",
    };
    changelogs.push_back(std::move(v35_03));

    CHANGELOG v35_02;
    v35_02.title = "35.02 (2024-06-08)";
    v35_02.changes = {
        R"(- Fixed online leaderboards displaying incorrect values)",
    };
    changelogs.push_back(std::move(v35_02));

    CHANGELOG v35_01;
    v35_01.title = "35.01 (2024-06-08)";
    v35_01.changes = {
        R"(- Added ability to get spectated)",
        R"(- Added use_https convar (to support plain HTTP servers))",
        R"(- Added restart_sound_engine_before_playing convar ("fixes" sound engine lagging after a while))",
        R"(- Fixed chat channels being unread after joining)",
        R"(- Fixed flashlight mod)",
        R"(- Fixed FPoSu mode)",
        R"(- Fixed playfield borders not being visible)",
        R"(- Fixed sound engine not being restartable during gameplay or while paused)",
        R"(- Fixed missing window icon)",
        R"(- Hid password cvar from console command list)",
        R"(- Now making 64-bit MSVC builds)",
        R"(- Now using rosu-pp for some pp calculations)",
        R"(- Removed DirectX, Software, Vulkan renderers)",
        R"(- Removed OpenCL support)",
        R"(- Removed user stats screen)",
    };
    changelogs.push_back(std::move(v35_01));

    CHANGELOG v35_00;
    v35_00.title = "35.00 (2024-05-05)";
    v35_00.changes = {
        R"(- Renamed 'McOsu Multiplayer' to 'neosu')",
        R"(- Added option to normalize loudness across songs)",
        R"(- Added server logo to main menu button)",
        R"(- Added instant_replay_duration convar)",
        R"(- Added ability to remove beatmaps from osu!stable collections (only affects neosu))",
        R"(- Allowed singleplayer cheats when the server doesn't accept score submissions)",
        R"(- Changed scoreboard name color to red for friends)",
        R"(- Changed default instant replay key to F2 to avoid conflicts with mod selector)",
        R"(- Disabled score submission when mods are toggled mid-game)",
        R"(- Fixed ALT key not working on linux)",
        R"(- Fixed chat layout updating while chat was hidden)",
        R"(- Fixed experimental mods not getting set while watching replays)",
        R"(- Fixed FPoSu camera not following cursor while watching replays)",
        R"(- Fixed FPoSu mod not being included in score data)",
        R"(- Fixed level bar always being at 0%)",
        R"(- Fixed music pausing on first song database load)",
        R"(- Fixed not being able to adjust volume while song database was loading)",
        R"(- Fixed pause button not working after cancelling database load)",
        R"(- Fixed replay playback starting too fast)",
        R"(- Fixed restarting SoundEngine not kicking the player out of play mode)",
        R"(- Improved audio engine)",
        R"(- Improved overall stability)",
        R"(- Optimized song database loading speed (a lot))",
        R"(- Optimized collection processing speed)",
        R"(- Removed support for the Nintendo Switch)",
        R"(- Updated protocol version)",
    };
    changelogs.push_back(std::move(v35_00));

    CHANGELOG v34_10;
    v34_10.title = "34.10 (2024-04-14)";
    v34_10.changes = {
        R"(- Fixed replays not saving/submitting correctly)",
        R"(- Fixed scores, collections and stars/pp cache not saving correctly)",
    };
    changelogs.push_back(std::move(v34_10));

    CHANGELOG v34_09;
    v34_09.title = "34.09 (2024-04-13)";
    v34_09.changes = {
        R"(- Added replay viewer)",
        R"(- Added instant replay (press F1 while paused or after failing))",
        R"(- Added option to disable in-game scoreboard animations)",
        R"(- Added start_first_main_menu_song_at_preview_point convar (it does what it says))",
        R"(- Added extra slot to in-game scoreboard)",
        R"(- Fixed hitobjects being hittable after failing)",
        R"(- Fixed login packet sending incorrect adapters list)",
        R"(- Removed VR support)",
        R"(- Updated protocol and database version to b20240411.1)",
    };
    changelogs.push_back(std::move(v34_09));

    CHANGELOG v34_08;
    v34_08.title = "34.08 (2024-03-30)";
    v34_08.changes = {
        R"(- Added animations for the in-game scoreboard)",
        R"(- Added option to always pick Nightcore mod first)",
        R"(- Added osu_animation_speed_override cheat convar (code by Givikap120))",
        R"(- Added flashlight_always_hard convar to lock flashlight radius to the 200+ combo size)",
        R"(- Allowed scores to submit when using mirror mods)",
        R"(- Now playing a random song on game launch)",
        R"(- Small UI improvements)",
        R"(- Updated protocol and database version to b20240330.2)",
    };
    changelogs.push_back(std::move(v34_08));

    CHANGELOG v34_07;
    v34_07.title = "34.07 (2024-03-28)";
    v34_07.changes = {
        R"(- Added Flashlight mod)",
        R"(- Fixed a few bugs)",
    };
    changelogs.push_back(std::move(v34_07));

    CHANGELOG v34_06;
    v34_06.title = "34.06 (2024-03-12)";
    v34_06.changes = {
        R"(- Fixed pausing not working correctly)",
    };
    changelogs.push_back(std::move(v34_06));

    CHANGELOG v34_05;
    v34_05.title = "34.05 (2024-03-12)";
    v34_05.changes = {
        R"(- Added support for ASIO output)",
        R"(- Disabled ability to fail when using Relax (online))",
        R"(- Enabled non-vanilla mods (disables score submission))",
        R"(- Fixed speed modifications not getting applied to song previews when switching songs)",
        R"(- Improved Nightcore/Daycore audio quality)",
        R"(- Improved behavior of speed modifier mod selection)",
        R"(- Improved WASAPI output latency)",
    };
    changelogs.push_back(std::move(v34_05));

    CHANGELOG v34_04;
    v34_04.title = "34.04 (2024-03-03)";
    v34_04.changes = {
        R"(- Fixed replays having incorrect tickrate when using speed modifying mods (again))",
        R"(- Fixed auto-updater not working)",
        R"(- Fixed scores getting submitted for 0-score plays)",
        R"(- Replay frames will now be written for slider ticks/ends)",
        R"(- When using Relax, replay frames will now also be written for every hitcircle)",
        R"(- Improved beatmap database loading performance)",
        R"(- Improved build process)",
    };
    changelogs.push_back(std::move(v34_04));

    CHANGELOG v34_03;
    v34_03.title = "34.03 (2024-02-29)";
    v34_03.changes = {
        R"(- Fixed replays having incorrect tickrate when using speed modifying mods)",
    };
    changelogs.push_back(std::move(v34_03));

    CHANGELOG v34_02;
    v34_02.title = "34.02 (2024-02-27)";
    v34_02.changes = {
        R"(- Added score submission (for servers that allow it via the x-mcosu-features header))",
        R"(- Added [quit] indicator next to users who quit a match)",
        R"(- Made main menu shuffle through songs instead of looping over the same one)",
        R"(- Fixed "No records set!" banner display)",
        R"(- Fixed "Server has restarted" loop after a login error)",
        R"(- Fixed chat being force-hid during breaks and before map start)",
        R"(- Fixed chat not supporting expected keyboard navigation)",
        R"(- Fixed text selection for password field)",
        R"(- Fixed version header not being sent on login)",
    };
    changelogs.push_back(std::move(v34_02));

    CHANGELOG v34_01;
    v34_01.title = "34.01 (2024-02-18)";
    v34_01.changes = {
        R"(- Added ability to close chat channels with /close)",
        R"(- Added "Force Start" button to avoid host accidentally starting the match)",
        R"(- Disabled force start when there are only two players in the room)",
        R"(- Made tab button switch between endpoint, username and password fields in options menu)",
        R"(- Fixed not being visible on peppy client when starting a match as host)",
        R"(- Fixed Daycore, Nightcore and Perfect mod selection)",
        R"(- Fixed mod selection sound playing twice)",
        R"(- Fixed client not realizing when it gets kicked from a room)",
        R"(- Fixed room settings not updating immediately)",
        R"(- Fixed login failing with "No account by the username '?' exists.")",
        R"(- Removed Steam Workshop button)",
    };
    changelogs.push_back(std::move(v34_01));

    CHANGELOG v34_00;
    v34_00.title = "34.00 (2024-02-16)";
    v34_00.changes = {
        R"(- Added ability to connect to servers using Bancho protocol)",
        R"(- Added ability to see, join and play in multiplayer rooms)",
        R"(- Added online leaderboards)",
        R"(- Added chat)",
        R"(- Added automatic map downloads for multiplayer rooms)",
    };
    changelogs.push_back(std::move(v34_00));

    this->addAllChangelogs(std::move(changelogs));
}
