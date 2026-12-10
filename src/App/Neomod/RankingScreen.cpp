// Copyright (c) 2016, PG, All rights reserved.
#include "RankingScreen.h"
#include "Algorithms.h"

#include <array>
#include <cmath>
#include <utility>
#include <vector>

#include "AnimationHandler.h"
#include "BackgroundImageHandler.h"
#include "Bancho.h"
#include "BanchoApi.h"
#include "BanchoSubmitter.h"
#include "BeatmapInterface.h"
#include "CBaseUIContainer.h"
#include "CBaseUIImage.h"
#include "CBaseUILabel.h"
#include "CBaseUIScrollView.h"
#include "Chat.h"
#include "OsuConVars.h"
#include "Graphics.h"
#include "Database.h"
#include "DatabaseBeatmap.h"
#include "Engine.h"
#include "GameRules.h"
#include "i18n.h"
#include "Font.h"
#include "Sound.h"
#include "Keyboard.h"
#include "ReplayFile.h"
#include "MakeDelegateWrapper.h"
#include "NetworkHandler.h"
#include "Mouse.h"
#include "OptionsOverlay.h"
#include "Osu.h"
#include "Parsing.h"
#include "ResourceManager.h"
#include "Timing.h"
#include "RoomScreen.h"
#include "Skin.h"
#include "SkinImage.h"
#include "AsyncPPCalculator.h"
#include "SongBrowser/ScoreButton.h"
#include "SongBrowser/SongBrowser.h"
#include "SoundEngine.h"
#include "SString.h"
#include "SyncStoptoken.h"
#include "SpectatorScreen.h"
#include "TooltipOverlay.h"
#include "UI.h"
#include "UIButton.h"
#include "UIBackButton.h"
#include "UIRankingScreenInfoLabel.h"
#include "UIRankingScreenRankingPanel.h"
#include "URLHistory.h"
#include "score.h"

namespace {
constexpr vec2 RANKING_PANEL_STATS_SIZE{622, 505};

class RankingScreenIndexLabel final : public CBaseUILabel {
   public:
    RankingScreenIndexLabel() : CBaseUILabel(-1, 0, 0, 0, "", _("You achieved the #1 score on local rankings!")) {
        this->bVisible2 = false;
    }

    void draw() override {
        if(!this->bVisible || !this->bVisible2) return;

        // draw background gradient
        const Color topColor = rgba(0x634e13, 0xdd);
        const Color bottomColor = rgba(0x785f15, 0xdd);
        g->fillGradient(this->getPos(), this->getSize(), topColor, topColor, bottomColor, bottomColor);

        // draw ranking index text
        const float textScale = 0.45f;
        g->pushTransform();
        {
            const float scale = (this->getSize().y / this->fStringHeight) * textScale;

            g->scale(scale, scale);
            g->translate((int)(this->getPos().x + this->getSize().x / 2 - this->fStringWidth * scale / 2),
                         (int)(this->getPos().y + this->getSize().y / 2 + this->font->getHeight() * scale / 2));
            g->translate(1, 1);
            g->setColor(Colors::BLACK);
            g->drawString(this->font, this->sText);
            g->translate(-1, -1);
            g->setColor(this->getTextColor());
            g->drawString(this->font, this->sText);
        }
        g->popTransform();
    }

    void setVisible2(bool visible2) { this->bVisible2 = visible2; }

    [[nodiscard]] inline bool isVisible2() const { return this->bVisible2; }

   private:
    bool bVisible2;
};

class RankingScreenBottomElement final : public CBaseUILabel {
   public:
    RankingScreenBottomElement() : CBaseUILabel(-1, 0, 0, 0, "", "") { this->bVisible2 = false; }

    void draw() override {
        if(!this->bVisible || !this->bVisible2) return;

        // draw background gradient
        const Color topColor = rgba(0x3a2e0c, 0xdd);
        const Color bottomColor = rgba(0x493a0f, 0xdd);
        g->fillGradient(this->getPos(), this->getSize(), topColor, topColor, bottomColor, bottomColor);
    }

    void setVisible2(bool visible2) { this->bVisible2 = visible2; }

    [[nodiscard]] inline bool isVisible2() const { return this->bVisible2; }

   private:
    bool bVisible2;
};

// the online ranking below the score: a status line, the stat changes, and the map rating
class RankingScreenOnlinePanel final : public CBaseUIElement {
   public:
    struct Row {
        std::string label;
        std::string value;
        Color valueColor;
    };
    struct Column {
        std::string title;
        std::vector<Row> rows;
    };

    RankingScreenOnlinePanel() : CBaseUIElement(0, 0, 0, 0, "") {}

    void draw() override {
        if(!this->bVisible) return;

        const Color topColor = rgba(0x3a2e0c, 0xdd);
        const Color bottomColor = rgba(0x493a0f, 0xdd);
        g->fillGradient(this->getPos(), this->getSize(), topColor, topColor, bottomColor, bottomColor);

        McFont *titleFont = osu->getSongBrowserFontBold();
        McFont *font = osu->getSubTitleFont();
        const f32 padding = Osu::getUIScale(20.f);
        const auto drawText = [](McFont *textFont, std::string_view text, f32 x, f32 y,
                                 Color color = rgb(255, 255, 255)) {
            g->pushTransform();
            g->translate((int)x, (int)y);
            g->drawString(textFont, text, TextFX{.col_text = color, .offs_px = 1.f});
            g->popTransform();
        };
        const f32 centerX = this->getPos().x + this->getSize().x / 2.f;

        f32 y = this->getPos().y + padding + titleFont->getHeight();
        const std::string_view title = _("Online Ranking");
        drawText(titleFont, title, centerX - titleFont->getStringWidth(title) / 2.f, y);
        y += padding;

        if(!this->status.empty()) {
            y += font->getHeight() * 1.5f;
            drawText(font, this->status, centerX - font->getStringWidth(this->status) / 2.f, y);
        }

        const f32 columnWidth = Mc::min((this->getSize().x - padding * 3.f) / 2.f, Osu::getUIScale(400.f));
        const f32 columnsX = centerX - columnWidth - padding / 2.f;
        for(size_t i = 0; i < this->columns.size(); i++) {
            const Column &column = this->columns[i];
            if(column.rows.empty()) continue;

            const f32 x = columnsX + (f32)i * (columnWidth + padding);
            f32 rowY = y + titleFont->getHeight() * 1.5f;
            drawText(titleFont, column.title, x, rowY);
            rowY += font->getHeight() * 0.75f;
            for(const Row &row : column.rows) {
                rowY += font->getHeight() * 1.6f;
                drawText(font, row.label, x, rowY);
                drawText(font, row.value, x + columnWidth - font->getStringWidth(row.value), rowY, row.valueColor);
            }
        }

        if(!this->rating.empty()) {
            const f32 ratingY = this->getPos().y + this->getSize().y * 0.75f;
            drawText(font, this->rating, centerX - font->getStringWidth(this->rating) / 2.f, ratingY);
        }
    }

    std::string status;
    std::array<Column, 2> columns;
    std::string rating;
};
}  // namespace

struct RankingScreen::RankingScreenImpl {
    RankingScreenImpl(RankingScreen *parent) {
        this->rankings = new CBaseUIScrollView(-1, 0, 0, 0, "");
        this->rankings->setHorizontalScrolling(false);
        this->rankings->setVerticalScrolling(false);
        this->rankings->setDrawFrame(false);
        this->rankings->setDrawBackground(false);
        this->rankings->setDrawScrollbars(false);
        parent->addBaseUIElement(this->rankings);

        this->songInfo = new UIRankingScreenInfoLabel(5, 5, 0, 0, "");
        parent->addBaseUIElement(this->songInfo);

        this->rankingTitle = new CBaseUIImage(osu->getSkin()->i_ranking_title.getName(), 0, 0, 0, 0, "");
        this->rankingTitle->setDrawBackground(false);
        this->rankingTitle->setDrawFrame(false);
        parent->addBaseUIElement(this->rankingTitle);

        this->rankingPanel = new UIRankingScreenRankingPanel();
        this->rankingPanel->setDrawBackground(false);
        this->rankingPanel->setDrawFrame(false);
        this->rankings->container.addBaseUIElement(this->rankingPanel);

        this->rankingGrade = new CBaseUIImage(osu->getSkin()->i_ranking_a.getName(), 0, 0, 0, 0, "");
        this->rankingGrade->setDrawBackground(false);
        this->rankingGrade->setDrawFrame(false);
        this->rankings->container.addBaseUIElement(this->rankingGrade);

        this->rankingBottom = new RankingScreenBottomElement();
        this->rankings->container.addBaseUIElement(this->rankingBottom);

        this->rankingIndex = new RankingScreenIndexLabel();
        this->rankingIndex->setDrawFrame(false);
        this->rankingIndex->setTextJustification(TEXT_JUSTIFICATION::CENTERED);
        this->rankingIndex->setTextColor(rgb(0xffcb21));
        this->rankings->container.addBaseUIElement(this->rankingIndex);

        this->retry_btn = new UIButton(0, 0, 0, 0, "", _("Retry"));
        this->retry_btn->setClickCallback(SA::MakeDelegate<&RankingScreen::onRetryClicked>(parent));
        this->rankings->container.addBaseUIElement(this->retry_btn);
        this->watch_btn = new UIButton(0, 0, 0, 0, "", _("Watch replay"));
        this->watch_btn->setClickCallback(SA::MakeDelegate<&RankingScreen::onWatchClicked>(parent));
        this->rankings->container.addBaseUIElement(this->watch_btn);

        this->onlinePanel = new RankingScreenOnlinePanel();
        this->rankings->container.addBaseUIElement(this->onlinePanel);

        this->like_btn = new UIButton(0, 0, 0, 0, "", _("Like"));
        this->like_btn->setClickCallback([parent] { parent->requestRating(10); });
        this->rankings->container.addBaseUIElement(this->like_btn);
        this->dislike_btn = new UIButton(0, 0, 0, 0, "", _("Dislike"));
        this->dislike_btn->setClickCallback([parent] { parent->requestRating(1); });
        this->rankings->container.addBaseUIElement(this->dislike_btn);

        parent->setGrade(ScoreGrade::D);
        parent->setIndex(0);  // TEMP

        this->fUnstableRate = 0.0f;
        this->fHitErrorAvgMin = 0.0f;
        this->fHitErrorAvgMax = 0.0f;

        this->bIsUnranked = false;
    }
    CBaseUIScrollView *rankings;

    UIRankingScreenInfoLabel *songInfo;
    UIRankingScreenRankingPanel *rankingPanel;
    CBaseUIImage *rankingTitle;
    CBaseUIImage *rankingGrade;
    RankingScreenIndexLabel *rankingIndex;
    RankingScreenBottomElement *rankingBottom;

    UIButton *retry_btn;
    UIButton *watch_btn;

    RankingScreenOnlinePanel *onlinePanel;
    UIButton *like_btn;
    UIButton *dislike_btn;

    // NONE: the score is not being submitted, or the player is offline. there is no online ranking to show
    enum class Online : u8 { NONE, SUBMITTING, DONE } online{Online::NONE};
    BANCHO::Net::SubmissionResult submission;

    enum class Rating : u8 { UNAVAILABLE, CAN_RATE, SENDING, RATED } rating{Rating::UNAVAILABLE};
    f64 averageRating{0.0};
    Sync::stop_source ratingCancel;

    ScoreGrade grade{ScoreGrade::D};  // TEMP
    float fUnstableRate;
    float fHitErrorAvgMin;
    float fHitErrorAvgMax;

    std::string sMods;
    std::vector<SkinImage Skin::*> modImages;
    std::vector<std::string> extraMods;

    // custom
    FinishedScore storedScore;
    bool bIsUnranked;
    bool songInfoPending{false};  // the score's map wasn't in the database yet (a play's changed file)
};

RankingScreen::RankingScreen() : ScreenBackable(), m_impl(this) {}
RankingScreen::~RankingScreen() { m_impl->ratingCancel.request_stop(); }

void RankingScreen::draw() {
    if(!this->bVisible) return;

    // draw background image
    if(cv::draw_rankingscreen_background_image.getBool()) {
        osu->getBackgroundImageHandler()->draw(db->getBeatmapDifficulty(m_impl->storedScore.beatmap_hash));

        // draw top black bar
        g->setColor(Colors::BLACK);
        g->fillRect(0, 0, osu->getVirtScreenWidth(),
                    m_impl->rankingTitle->getSize().y * cv::rankingscreen_topbar_height_percent.getFloat());
    }

    ScreenBackable::draw();

    // draw active mods
    const vec2 modPosStart = vec2(m_impl->rankings->getSize().x - Osu::getUIScale(20),
                                  m_impl->rankings->getRelPosY() + Osu::getUIScale(260));
    vec2 modPos = modPosStart;
    vec2 modPosMax{0.f};
    const auto *skin = osu->getSkin();
    for(const auto imgMemb : m_impl->modImages) {
        this->drawModImage(skin->*imgMemb, modPos, modPosMax);
    }

    // draw experimental mods
    if(m_impl->extraMods.size() > 0) {
        McFont *experimentalModFont = osu->getSubTitleFont();
        const std::string prefix = "+ ";

        float maxStringWidth = 0.0f;
        for(auto &enabledExperimentalMod : m_impl->extraMods) {
            const std::string experimentalModName = prefix + enabledExperimentalMod;
            const float width = experimentalModFont->getStringWidth(experimentalModName);
            if(width > maxStringWidth) maxStringWidth = width;
        }

        const int backgroundMargin = 6;
        const float heightMultiplier = 1.25f;
        const int experimentalModHeight = (experimentalModFont->getHeight() * heightMultiplier);
        const vec2 experimentalModPos = vec2(modPosStart.x - maxStringWidth - backgroundMargin,
                                             Mc::max(modPosStart.y, modPosMax.y) + Osu::getUIScale(10) +
                                                 experimentalModFont->getHeight() * heightMultiplier);
        const int backgroundWidth = maxStringWidth + 2 * backgroundMargin;
        const int backgroundHeight = experimentalModHeight * m_impl->extraMods.size() + 2 * backgroundMargin;

        g->setColor(rgba(0x000000, 0x77));
        g->fillRect((int)experimentalModPos.x - backgroundMargin,
                    (int)experimentalModPos.y - experimentalModFont->getHeight() - backgroundMargin, backgroundWidth,
                    backgroundHeight);

        g->pushTransform();
        {
            g->translate((int)experimentalModPos.x, (int)experimentalModPos.y);
            for(auto &enabledExperimentalMod : m_impl->extraMods) {
                const std::string experimentalModName = prefix + enabledExperimentalMod;

                g->translate(1.5f, 1.5f);
                g->setColor(Colors::BLACK);
                g->drawString(experimentalModFont, experimentalModName);
                g->translate(-1.5f, -1.5f);
                g->setColor(Colors::WHITE);
                g->drawString(experimentalModFont, experimentalModName);
                g->translate(0, experimentalModHeight);
            }
        }
        g->popTransform();
    }

    // draw pp left of the retry and watch buttons. it gets smaller when it doesn't fit next to the stats.
    if(const std::string ppString = this->getPPString(); cv::rankingscreen_pp.getBool() && !ppString.empty()) {
        McFont *font = osu->getTitleFont();
        const float gap = 20.f * Osu::getUIScale();
        const vec2 buttonsTop = m_impl->retry_btn->getPos();
        const float buttonsBottom = m_impl->watch_btn->getPos().y + m_impl->watch_btn->getSize().y;
        const float right = buttonsTop.x - gap;
        const float left =
            m_impl->rankingPanel->getPos().x +
            RANKING_PANEL_STATS_SIZE.x * osu->getSkin()->i_ranking_panel.scale() * m_impl->rankingPanel->getScale().x +
            gap;
        const float width = font->getStringWidth(ppString);
        const float scale = Mc::clamp((right - left) / width, 0.5f, 1.f);
        const float baseline = (buttonsTop.y + buttonsBottom + font->getHeight() * scale) / 2;

        g->pushTransform();
        {
            g->scale(scale, scale);
            g->translate((int)(right - width * scale) + 2, (int)baseline + 2);
            g->setColor(Colors::BLACK);
            g->drawString(font, ppString);
            g->translate(-2, -2);
            g->setColor(Colors::WHITE);
            g->drawString(font, ppString);
        }
        g->popTransform();
    }
}

void RankingScreen::tick() {
    ScreenBackable::tick();
    if(!this->bVisible || !m_impl->songInfoPending) return;

    // (the database learns about a play's changed file after the play)
    if(const DatabaseBeatmap *map = db->getBeatmapDifficulty(m_impl->storedScore.beatmap_hash)) {
        m_impl->songInfo->setFromBeatmap(map);
        m_impl->songInfoPending = false;
    }
}

void RankingScreen::drawModImage(const SkinImage &image, vec2 &pos, vec2 &max) const {
    g->setColor(Colors::WHITE);
    image.draw(vec2(pos.x - image.getSize().x / 2.0f, pos.y));

    pos.x -= Osu::getUIScale(20);

    if(pos.y + image.getSize().y / 2 > max.y) max.y = pos.y + image.getSize().y / 2;
}

void RankingScreen::updateInput(CBaseUIEventCtx &c) {
    if(!this->bVisible) return;
    ScreenBackable::updateInput(c);

    // tooltip (pp + accuracy + unstable rate), while the score is in view
    const bool scoreInView = m_impl->rankings->getRelPosY() > -m_impl->rankings->getSize().y * 0.25;
    if(scoreInView && !ui->getOptionsOverlay()->isMouseInside() &&
       mouse->getPos().x < osu->getVirtScreenWidth() * 0.5f) {
        auto *tto = ui->getTooltipOverlay();
        tto->begin();
        {
            auto &sc = m_impl->storedScore;
            const DatabaseBeatmap *map = db->getBeatmapDifficulty(sc.beatmap_hash);
            tto->addLine(tformat("{:.2f}pp", sc.get_or_calc_pp(map)));
            if(sc.ppv2_total_stars > 0.0) {
                tto->addLine(tformat("Stars: {:.2f} ({:.2f} aim, {:.2f} speed)", sc.ppv2_total_stars, sc.ppv2_aim_stars,
                                     sc.ppv2_speed_stars));
            }
            std::string speedLine = tformat("Speed: {:.3g}x", sc.mods.speed);
            if(map) {
                const i32 minBPM = map->getMinBPM() * sc.mods.speed;
                const i32 maxBPM = map->getMaxBPM() * sc.mods.speed;
                const i32 mostCommonBPM = map->getMostCommonBPM() * sc.mods.speed;
                speedLine += "  ";
                speedLine += minBPM == maxBPM ? tformat("{} BPM", maxBPM)
                                              : tformat("{} BPM ({}-{})", mostCommonBPM, minBPM, maxBPM);
            }
            tto->addLine(std::move(speedLine));

            if(map) {
                const f32 AR = GameRules::arWithSpeed(sc.mods.get_naive_ar(map), sc.mods.speed);
                const f32 OD = GameRules::odWithSpeed(sc.mods.get_naive_od(map), sc.mods.speed);
                const f32 CS = sc.mods.get_naive_cs(map);
                const f32 HP = sc.mods.get_naive_hp(map);

                tto->addLine(tformat("CS: {:.2f} AR: {:.2f} OD: {:.2f} HP: {:.2f}", CS, AR, OD, HP));
            }

            if(m_impl->sMods.length() > 0) tto->addLine(m_impl->sMods);
            for(const auto &name : m_impl->extraMods) {
                tto->addLine(fmt::format("+ {}", name));
            }
            tto->addLine(tformat("Notelock: {}", ScoreButton::getNotelockNameForDisplay(sc.mods.notelock_type)));

            if(m_impl->fUnstableRate > 0.f) {
                tto->addLine(_("Accuracy:"));
                tto->addLine(
                    tformat("Error: {:.2f}ms - {:.2f}ms avg", m_impl->fHitErrorAvgMin, m_impl->fHitErrorAvgMax));
                tto->addLine(tformat("Unstable Rate: {:.2f}", m_impl->fUnstableRate));
            }
        }
        tto->end();
    }
}

CBaseUIContainer *RankingScreen::setVisible(bool visible) {
    ScreenBackable::setVisible(visible);

    if(this->bVisible) {
        this->backButton->resetAnimation();
        m_impl->rankings->scrollToY(0, false);

        this->updateLayout();
    } else {
        // Stop applause sound
        soundEngine->stop(osu->getSkin()->getApplause(m_impl->grade));
    }

    // update url history
    if(i64 score_id = m_impl->storedScore.bancho_score_id; visible && score_id != 0) {
        Mc::URLHistory::replaceState(
            fmt::format("/scores/{:s}{:d}", m_impl->storedScore.has_legacy_score_id() ? "osu/" : "", score_id));
    } else {
        Mc::URLHistory::replaceState(Osu::isBleedingEdge() ? "/online/bleedingedge/" : "/online/");
    }

    return this;
}

void RankingScreen::onRetryClicked() {
    ui->setScreen(ui->getSongBrowser());
    osu->getMapInterface()->play();
}

void RankingScreen::onWatchClicked() { Replay::load_and_watch(m_impl->storedScore); }

void RankingScreen::setScore(const FinishedScore &newscore) {
    m_impl->storedScore = newscore;
    auto &sc = m_impl->storedScore;

    // the map is looked up by its md5 wherever it's needed: a pointer kept here would outlive a database load that
    // comes back to this screen, and not every score names its map (an instant replay's doesn't)
    sc.map = nullptr;
    const DatabaseBeatmap *map = db->getBeatmapDifficulty(sc.beatmap_hash);
    m_impl->songInfo->setFromBeatmap(map);
    m_impl->songInfoPending = map == nullptr;

    // @PPV3: update m_score.ppv3_score, this->score.ppv3_aim_stars, this->score.ppv3_speed_stars,
    //        m_fHitErrorAvgMin, m_impl->fHitErrorAvgMax, m_impl->fUnstableRate

    // a score named PACKAGE_NAME was just played by autoplay
    bool is_same_player = sc.playerName == BanchoState::get_username() || sc.playerName == PACKAGE_NAME;
    m_impl->retry_btn->bVisible2 = is_same_player && !BanchoState::is_in_a_multi_room();

    if(!sc.has_possible_replay()) {  // e.g. mcosu scores will never have replays
        m_impl->watch_btn->setEnabled(false);
        m_impl->watch_btn->setTextColor(rgb(0x888888));
        m_impl->watch_btn->setTextDarkColor(Colors::BLACK);
    } else {
        m_impl->watch_btn->setEnabled(true);
        // why isnt there just a way to have enabled/disabled buttons present differently
        // instead of manually resetting colors...?
        m_impl->watch_btn->setTextColor(argb(255, 255, 255, 255));
    }

    m_impl->watch_btn->bVisible2 = !BanchoState::is_in_a_multi_room();
    m_impl->bIsUnranked = false;

    struct tm tm;
    std::time_t timestamp = sc.unix_timestamp;
    localtime_x(&timestamp, &tm);

    std::array<char, 64> dateString{};
    size_t written = std::strftime(dateString.data(), dateString.size(), "%Y-%m-%d %H:%M:%S", &tm);

    m_impl->songInfo->setDate(std::string(dateString.data(), written));
    m_impl->songInfo->setPlayer(sc.playerName);

    m_impl->rankingPanel->setScore(sc);
    this->setGrade(sc.calculate_grade());
    this->setIndex(-1);

    m_impl->fUnstableRate = sc.unstableRate;
    m_impl->fHitErrorAvgMin = sc.hitErrorAvgMin;
    m_impl->fHitErrorAvgMax = sc.hitErrorAvgMax;

    const std::string modsString = ScoreButton::getModsStringForDisplay(sc.mods);
    if(modsString.length() > 0) {
        m_impl->sMods = _("Mods: ");
        m_impl->sMods.append(modsString);
    } else
        m_impl->sMods = "";

    m_impl->modImages.clear();
    Skin::getModImagesForMods(m_impl->modImages, sc.mods);

    m_impl->extraMods = ScoreButton::getExtraModNamesForDisplay(sc.mods);

    m_impl->ratingCancel.request_stop();
    m_impl->rating = RankingScreenImpl::Rating::UNAVAILABLE;
    m_impl->online = BanchoState::is_online() && BANCHO::Net::is_score_pending(sc)
                         ? RankingScreenImpl::Online::SUBMITTING
                         : RankingScreenImpl::Online::NONE;
    const bool hasOnlinePanel = m_impl->online != RankingScreenImpl::Online::NONE;
    m_impl->rankings->setVerticalScrolling(hasOnlinePanel);
    m_impl->rankings->scrollToY(0, false);
    m_impl->onlinePanel->setVisible(hasOnlinePanel);
    this->setOnlinePanelText();
}

void RankingScreen::onScoreSubmitted(const FinishedScore &score, const BANCHO::Net::SubmissionResult &result) {
    if(m_impl->online != RankingScreenImpl::Online::SUBMITTING || !(m_impl->storedScore == score)) return;

    m_impl->online = RankingScreenImpl::Online::DONE;
    m_impl->submission = result;
    m_impl->storedScore.bancho_score_id = result.online_score_id;
    if(result.rejection_reason.empty() && result.has_charts) {
        this->requestRating(0);
    }
    this->setOnlinePanelText();
}

void RankingScreen::requestRating(i32 rating) {
    m_impl->ratingCancel.request_stop();
    m_impl->ratingCancel = {};
    if(rating > 0) {
        m_impl->rating = RankingScreenImpl::Rating::SENDING;
        this->setOnlinePanelText();
    }

    std::string url =
        fmt::format("osu.{}/web/osu-rate.php?c={}", BanchoState::endpoint, m_impl->storedScore.beatmap_hash);
    if(rating > 0) url.append(fmt::format("&v={}", rating));
    BANCHO::Api::append_auth_params(url, "u", "p");

    Mc::Net::RequestOptions options{
        .user_agent = "osu!",
        .timeout = 5,
        .connect_timeout = 5,
        .cancel_token = m_impl->ratingCancel.get_token(),
    };
    networkHandler->httpRequestAsync(url, std::move(options),
                                     [this](const Mc::Net::Response &response) { this->onRatingResponse(response); });
}

void RankingScreen::onRatingResponse(const Mc::Net::Response &response) {
    // "ok": the map can be rated. "alreadyvoted\n<average>": it was rated (now, or before)
    // anything else: the map can't be rated (e.g. "not ranked")
    const std::string_view body = response.success ? SString::trimmed(response.text()) : std::string_view{};
    if(body == "ok") {
        m_impl->rating = RankingScreenImpl::Rating::CAN_RATE;
    } else if(body.starts_with("alreadyvoted")) {
        m_impl->rating = RankingScreenImpl::Rating::RATED;
        m_impl->averageRating = Parsing::strto<f64>(SString::trimmed(body.substr(12)));
    } else {
        m_impl->rating = RankingScreenImpl::Rating::UNAVAILABLE;
    }
    this->setOnlinePanelText();
}

void RankingScreen::setOnlinePanelText() {
    using Result = BANCHO::Net::SubmissionResult;
    auto &panel = *m_impl->onlinePanel;
    const Result &result = m_impl->submission;

    panel.columns = {};
    if(m_impl->online == RankingScreenImpl::Online::SUBMITTING) {
        panel.status = _("Submitting score...");
    } else if(!result.rejection_reason.empty()) {
        panel.status = tformat("Score submission rejected: {}", result.rejection_reason);
    } else if(!result.has_charts) {
        panel.status = _("Score submitted");
    } else {
        panel.status.clear();

        // "before -> after", or only "after" when it didn't change (or there was nothing before).
        // a change is green when the number went up and red when it went down (inverted for the rank).
        const auto rows = [](const Result::Chart &chart) {
            std::vector<RankingScreenOnlinePanel::Row> out;
            const auto add = [&out](std::string_view label, const Result::Stat &stat, auto &&format,
                                    bool lowerIsBetter = false) {
                if(stat.after == 0.0) return;
                if(stat.before == 0.0 || stat.before == stat.after) {
                    out.push_back({std::string{label}, format(stat.after), rgb(255, 255, 255)});
                    return;
                }
                const bool improved = (stat.after > stat.before) != lowerIsBetter;
                out.push_back({std::string{label}, fmt::format("{} → {}", format(stat.before), format(stat.after)),
                               improved ? rgb(100, 255, 100) : rgb(255, 100, 100)});
            };
            const auto number = [](f64 v) { return SString::thousands((u64)v); };

            add(_("Rank"), chart.rank, [&number](f64 v) { return "#" + number(v); }, true);
            add(_("Ranked score"), chart.ranked_score, number);
            add(_("Total score"), chart.total_score, number);
            add(_("Max combo"), chart.max_combo, [&number](f64 v) { return number(v) + "x"; });
            add(_("Accuracy"), chart.accuracy, [](f64 v) { return fmt::format("{:.2f}%", v); });
            add(_("Performance"), chart.pp, [&number](f64 v) { return number(std::round(v)) + "pp"; });
            return out;
        };
        panel.columns[0] = {.title = _("Beatmap ranking"), .rows = rows(result.beatmap)};
        panel.columns[1] = {.title = _("Overall ranking"), .rows = rows(result.overall)};
    }

    using Rating = RankingScreenImpl::Rating;
    switch(m_impl->rating) {
        case Rating::UNAVAILABLE:
            panel.rating.clear();
            break;
        case Rating::CAN_RATE:
            panel.rating = _("Did you enjoy this beatmap?");
            break;
        case Rating::SENDING:
            panel.rating = _("Sending rating...");
            break;
        case Rating::RATED:
            panel.rating = tformat("Average rating: {:.1f}/10", m_impl->averageRating);
            break;
    }
    m_impl->like_btn->setVisible(m_impl->rating == Rating::CAN_RATE);
    m_impl->dislike_btn->setVisible(m_impl->rating == Rating::CAN_RATE);
}

const FinishedScore &RankingScreen::getScore() { return m_impl->storedScore; }

void RankingScreen::updateLayout() {
    ScreenBackable::updateLayout();

    const float uiScale = Osu::getRawUIScale();
    const float dpiScale = Osu::getUIScale();

    this->setSize(osu->getVirtScreenSize());

    m_impl->rankingTitle->setImage(osu->getSkin()->i_ranking_title);
    m_impl->rankingTitle->setScale(Osu::getImageScale(m_impl->rankingTitle->getImage(), 75.0f) * uiScale,
                                   Osu::getImageScale(m_impl->rankingTitle->getImage(), 75.0f) * uiScale);
    m_impl->rankingTitle->setSize(m_impl->rankingTitle->getImage()->getWidth() * m_impl->rankingTitle->getScale().x,
                                  m_impl->rankingTitle->getImage()->getHeight() * m_impl->rankingTitle->getScale().y);
    m_impl->rankingTitle->setRelPos(this->getSize().x - m_impl->rankingTitle->getSize().x - Osu::getUIScale(20.0f), 0);

    m_impl->songInfo->setSize(
        osu->getVirtScreenWidth(),
        Mc::max(m_impl->songInfo->getMinimumHeight(),
                m_impl->rankingTitle->getSize().y * cv::rankingscreen_topbar_height_percent.getFloat()));

    m_impl->rankings->setSize(osu->getVirtScreenSize().x + 2,
                              osu->getVirtScreenSize().y - m_impl->songInfo->getSize().y + 3);
    m_impl->rankings->setRelPosY(m_impl->songInfo->getSize().y - 1);

    float btn_width = 150.f * dpiScale;
    float btn_height = 50.f * dpiScale;
    m_impl->retry_btn->setSize(btn_width, btn_height);
    m_impl->watch_btn->setSize(btn_width, btn_height);
    vec2 btn_pos(m_impl->rankings->getSize().x * 0.98f - btn_width, m_impl->rankings->getSize().y * 0.90f - btn_height);
    m_impl->watch_btn->setRelPos(btn_pos);
    btn_pos.y -= btn_height + 5.f * dpiScale;
    m_impl->retry_btn->setRelPos(btn_pos);

    this->update_pos();

    // NOTE: no uiScale for rankingPanel and rankingGrade, doesn't really work due to legacy layout expectations
    const vec2 hardcodedOsuRankingPanelImageSize = RANKING_PANEL_STATS_SIZE * (osu->getSkin()->i_ranking_panel.scale());
    m_impl->rankingPanel->setImage(osu->getSkin()->i_ranking_panel);
    m_impl->rankingPanel->setScale(Osu::getRectScale(hardcodedOsuRankingPanelImageSize, 317.0f),
                                   Osu::getRectScale(hardcodedOsuRankingPanelImageSize, 317.0f));
    m_impl->rankingPanel->setSize(
        Mc::max(hardcodedOsuRankingPanelImageSize.x * m_impl->rankingPanel->getScale().x,
                m_impl->rankingPanel->getImage()->getWidth() * m_impl->rankingPanel->getScale().x),
        Mc::max(hardcodedOsuRankingPanelImageSize.y * m_impl->rankingPanel->getScale().y,
                m_impl->rankingPanel->getImage()->getHeight() * m_impl->rankingPanel->getScale().y));

    m_impl->rankingIndex->setFont(osu->getSongBrowserFont());
    m_impl->rankingIndex->setSize(m_impl->rankings->getSize().x + 2, osu->getVirtScreenHeight() * 0.07f * uiScale);
    m_impl->rankingIndex->setBackgroundColor(rgb(0x745e13));
    m_impl->rankingIndex->setRelPosY(m_impl->rankings->getSize().y + 1);

    m_impl->rankingBottom->setSize(m_impl->rankings->getSize().x + 2, osu->getVirtScreenHeight() * 0.2f);
    m_impl->rankingBottom->setRelPosY(m_impl->rankingIndex->getRelPos().y + m_impl->rankingIndex->getSize().y);

    // the online ranking is one page below the score
    const f32 pageHeight = m_impl->rankings->getSize().y;
    m_impl->onlinePanel->setSize(m_impl->rankings->getSize().x + 2, pageHeight);
    m_impl->onlinePanel->setRelPos(0, pageHeight + 1);

    m_impl->like_btn->setSize(btn_width, btn_height);
    m_impl->dislike_btn->setSize(btn_width, btn_height);
    const f32 rateY = m_impl->onlinePanel->getRelPos().y + pageHeight * 0.75f + 15.f * dpiScale;
    m_impl->like_btn->setRelPos(m_impl->rankings->getSize().x / 2 - btn_width - 5.f * dpiScale, rateY);
    m_impl->dislike_btn->setRelPos(m_impl->rankings->getSize().x / 2 + 5.f * dpiScale, rateY);

    this->setGrade(m_impl->grade);

    this->update_pos();
    m_impl->rankings->container.update_pos();
    m_impl->rankings->setScrollSizeToContent(0);
}

void RankingScreen::onBack() {
    if(BanchoState::is_in_a_multi_room()) {
        ui->setScreen(ui->getRoomScreen());

        // Since we prevented on_map_change() from running while the ranking screen was visible, run it now.
        ui->getRoomScreen()->on_map_change();
    } else if(BanchoState::spectating) {
        ui->setScreen(ui->getSpectatorScreen());
    } else if(!Osu::isKioskMode()) {
        ui->setScreen(ui->getSongBrowser());
    }
}

void RankingScreen::setGrade(ScoreGrade grade) {
    m_impl->grade = grade;

    const auto &gradeImage = osu->getSkin()->getGradeImageLarge(grade);
    if(!gradeImage->isReady()) return;

    const vec2 hardcodedOsuRankingGradeImageSize = vec2(369, 422) * gradeImage.scale();
    m_impl->rankingGrade->setImage(gradeImage);

    const float uiScale = /*Osu::getRawUIScale()*/ 1.0f;  // NOTE: no uiScale for rankingPanel and rankingGrade,
                                                          // doesn't really work due to legacy layout expectations

    const float rankingGradeImageScale = Osu::getRectScale(hardcodedOsuRankingGradeImageSize, 230.0f) * uiScale;
    m_impl->rankingGrade->setScale(rankingGradeImageScale, rankingGradeImageScale);
    m_impl->rankingGrade->setSize(m_impl->rankingGrade->getImage()->getWidth() * m_impl->rankingGrade->getScale().x,
                                  m_impl->rankingGrade->getImage()->getHeight() * m_impl->rankingGrade->getScale().y);
    m_impl->rankingGrade->setRelPos(
        m_impl->rankings->getSize().x - Osu::getUIScale(120) -
            m_impl->rankingGrade->getImage()->getWidth() * m_impl->rankingGrade->getScale().x / 2.0f,
        -m_impl->rankings->getRelPos().y + Osu::getUIScale(osu->getSkin()->version > 1.0f ? 200 : 170) -
            m_impl->rankingGrade->getImage()->getHeight() * m_impl->rankingGrade->getScale().x / 2.0f);
}

void RankingScreen::setIndex(int index) {
    if(!cv::scores_enabled.getBool()) index = -1;

    if(index > -1) {
        m_impl->rankingIndex->setText(tformat("You achieved the #{} score on local rankings!", (index + 1)));
        m_impl->rankingIndex->setVisible2(true);
        m_impl->rankingBottom->setVisible2(true);
    } else {
        m_impl->rankingIndex->setVisible2(false);
        m_impl->rankingBottom->setVisible2(false);
    }
}

std::string RankingScreen::getPPString() const {
    f32 pp = m_impl->storedScore.get_pp();
    if(pp == -1.0f) {
        return {};
    } else {
        return fmt::format("{:d}pp", (int)std::round(pp));
    }
}
