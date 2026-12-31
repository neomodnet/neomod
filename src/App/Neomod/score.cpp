// Copyright (c) 2015, PG, All rights reserved.
#include "score.h"
#include "GameplayJudge.h"

#include "Bancho.h"
#include "BanchoProtocol.h"
#include "BeatmapInterface.h"
#include "OsuConVars.h"
#include "DatabaseBeatmap.h"
#include "Engine.h"
#include "GameRules.h"
#include "HUD.h"
#include "ReplayFile.h"
#include "Osu.h"
#include "ModFlags.h"
#include "RoomScreen.h"
#include "AsyncPPCalculator.h"
#include "Logging.h"
#include "UI.h"
#include "Algorithms.h"

using namespace neomod;

LiveScore::LiveScore(bool simulating) {
    this->simulating = simulating;
    this->reset();
}

void LiveScore::reset() {
    this->hitresults.clear();
    this->hitdeltas.clear();

    this->grade = ScoreGrade::N;
    if(!this->simulating) {
        this->mods = Replay::Mods::from_cvars();
    }

    this->fStarsTomTotal = 0.0f;
    this->fStarsTomAim = 0.0f;
    this->fStarsTomSpeed = 0.0f;
    this->fPPv2 = 0.0f;
    this->iIndex = -1;

    this->iScoreV1 = 0;
    this->iScoreV2 = 0;
    this->iScoreV2ComboPortion = 0;
    this->iBonusPoints = 0;
    this->iCombo = 0;
    this->iComboMax = 0;
    this->iComboFull = 0;
    this->iComboEndBitmask = 0;
    this->fAccuracy = 1.0f;
    this->fHitErrorAvgMin = 0.0f;
    this->fHitErrorAvgMax = 0.0f;
    this->fHitErrorAvgCustomMin = 0.0f;
    this->fHitErrorAvgCustomMax = 0.0f;
    this->fUnstableRate = 0.0f;
    this->bHitErrorStatsDirty = false;

    this->iNumMisses = 0;
    this->iNumSliderBreaks = 0;
    this->iNum50s = 0;
    this->iNum100s = 0;
    this->iNum100ks = 0;
    this->iNum300s = 0;
    this->iNum300gs = 0;

    this->bDead = false;
    this->bDied = false;

    this->iNumK1 = 0;
    this->iNumK2 = 0;
    this->iNumM1 = 0;
    this->iNumM2 = 0;

    this->iNumEZRetries = 2;
    this->bIsUnranked = false;

    this->onScoreChange();
}

f64 LiveScore::getScoreMultiplier() const { return this->mods.get_scorev1_multiplier(); }

void LiveScore::addHitResult(GameplayJudge *judge, LiveHitResult hit, i32 delta, bool ignoreOnHitErrorBar,
                             bool hitErrorBarOnly, bool ignoreCombo, bool ignoreScore) {
    // current combo, excluding the current hitobject which caused the addHitResult() call
    const int scoreComboMultiplier = Mc::max(this->iCombo - 1, 0);

    if(hit == LiveHitResult::HIT_MISS) {
        this->iCombo = 0;

        if(!this->simulating && !ignoreOnHitErrorBar && cv::hiterrorbar_misses.getBool() &&
           delta <= (i32)judge->getHitWindow50()) {
            ui->getHUD()->addHitError(delta, true);
        }
    } else {
        if(!ignoreOnHitErrorBar) {
            this->hitdeltas.push_back((int)delta);
            if(!this->simulating) ui->getHUD()->addHitError(delta);
        }

        if(!ignoreCombo) {
            this->iCombo++;
            if(!this->simulating) ui->getHUD()->animateCombo();
        }
    }

    // keep track of the maximum possible combo at this time, for live pp calculation
    if(!ignoreCombo) this->iComboFull++;

    // store the result, get hit value
    u64 hitValue = 0;
    if(!hitErrorBarOnly) {
        this->hitresults.push_back({.result = hit, .timeMS = judge->getCurMusicPos()});

        switch(hit) {
            case LiveHitResult::HIT_MISS:
                this->iNumMisses++;
                this->iComboEndBitmask |= 2;
                break;

            case LiveHitResult::HIT_50:
                this->iNum50s++;
                hitValue = 50;
                this->iComboEndBitmask |= 2;
                break;

            case LiveHitResult::HIT_100:
                this->iNum100s++;
                hitValue = 100;
                this->iComboEndBitmask |= 1;
                break;

            case LiveHitResult::HIT_300:
                this->iNum300s++;
                hitValue = 300;
                break;

            default:
                debugLog("Unexpected hitresult {:d}", static_cast<unsigned int>(hit));
                break;
        }
    }

    // add hitValue to score, recalculate score v1
    if(!ignoreScore) {
        const int difficultyMultiplier = judge->getScoreV1DifficultyMultiplier();
        this->iScoreV1 += hitValue;
        this->iScoreV1 += ((hitValue * (u32)((f64)scoreComboMultiplier * (f64)difficultyMultiplier *
                                             (f64)this->getScoreMultiplier())) /
                           (u32)25);
    }

    const float totalHitPoints = this->iNum50s * (1.0f / 6.0f) + this->iNum100s * (2.0f / 6.0f) + this->iNum300s;
    const float totalNumHits = this->iNumMisses + this->iNum50s + this->iNum100s + this->iNum300s;

    const float percent300s = this->iNum300s / totalNumHits;
    const float percent50s = this->iNum50s / totalNumHits;

    // recalculate accuracy
    if(((totalHitPoints == 0.0f || totalNumHits == 0.0f) && this->hitresults.size() < 1) || totalNumHits <= 0.0f)
        this->fAccuracy = 1.0f;
    else
        this->fAccuracy = totalHitPoints / totalNumHits;

    // recalculate score v2
    this->iScoreV2ComboPortion += (u64)((double)hitValue * (1.0 + (double)scoreComboMultiplier / 10.0));
    if(this->mods.has(ModFlags::ScoreV2)) {
        const double maximumAccurateHits = judge->nb_hitobjects;

        if(totalNumHits > 0) {
            this->iScoreV2 =
                (u64)(((f64)this->iScoreV2ComboPortion / (f64)judge->iScoreV2ComboPortionMaximum * 700000.0 +
                       pow((f64)this->fAccuracy, 10.0) * ((f64)totalNumHits / maximumAccurateHits) * 300000.0 +
                       (f64)this->iBonusPoints) *
                      (f64)this->getScoreMultiplier());
        }
    }

    // recalculate grade
    this->grade = ScoreGrade::D;

    bool hd = this->mods.has(ModFlags::Hidden);
    bool fl = this->mods.has(ModFlags::Flashlight);

    if(percent300s > 0.6f) this->grade = ScoreGrade::C;
    if((percent300s > 0.7f && this->iNumMisses == 0) || (percent300s > 0.8f)) this->grade = ScoreGrade::B;
    if((percent300s > 0.8f && this->iNumMisses == 0) || (percent300s > 0.9f)) this->grade = ScoreGrade::A;
    if(percent300s > 0.9f && percent50s <= 0.01f && this->iNumMisses == 0) {
        this->grade = (hd || fl) ? ScoreGrade::SH : ScoreGrade::S;
    }
    if(this->iNumMisses == 0 && this->iNum50s == 0 && this->iNum100s == 0) {
        this->grade = (hd || fl) ? ScoreGrade::XH : ScoreGrade::X;
    }

    this->fUnstableRateSpeedMultiplier = judge->getSpeedMultiplier();
    this->bHitErrorStatsDirty = true;

    // recalculate max combo
    if(this->iCombo > this->iComboMax) this->iComboMax = this->iCombo;

    if(!this->simulating) {
        this->onScoreChange();
    }
}

void LiveScore::updateHitErrorStats() const {
    if(!this->bHitErrorStatsDirty) return;
    this->bHitErrorStatsDirty = false;

    float averageDelta = 0.0f;
    this->fUnstableRate = 0.0f;
    this->fHitErrorAvgMin = 0.0f;
    this->fHitErrorAvgMax = 0.0f;
    this->fHitErrorAvgCustomMin = 0.0f;
    this->fHitErrorAvgCustomMax = 0.0f;
    if(this->hitdeltas.size() > 0) {
        int numPositives = 0;
        int numNegatives = 0;
        int numCustomPositives = 0;
        int numCustomNegatives = 0;

        int customStartIndex = -1;
        if(cv::hud_statistics_hitdelta_chunksize.getInt() >= 0) {
            customStartIndex +=
                Mc::max(0, (int)this->hitdeltas.size() - cv::hud_statistics_hitdelta_chunksize.getInt());
        }

        for(int i = 0; i < this->hitdeltas.size(); i++) {
            averageDelta += (float)this->hitdeltas[i];

            if(this->hitdeltas[i] > 0) {
                // positive
                this->fHitErrorAvgMax += (float)this->hitdeltas[i];
                numPositives++;

                if(i > customStartIndex) {
                    this->fHitErrorAvgCustomMax += (float)this->hitdeltas[i];
                    numCustomPositives++;
                }
            } else if(this->hitdeltas[i] < 0) {
                // negative
                this->fHitErrorAvgMin += (float)this->hitdeltas[i];
                numNegatives++;

                if(i > customStartIndex) {
                    this->fHitErrorAvgCustomMin += (float)this->hitdeltas[i];
                    numCustomNegatives++;
                }
            } else {
                // perfect
                numPositives++;
                numNegatives++;

                if(i > customStartIndex) {
                    numCustomPositives++;
                    numCustomNegatives++;
                }
            }
        }
        averageDelta /= (float)this->hitdeltas.size();
        this->fHitErrorAvgMin = (numNegatives > 0 ? this->fHitErrorAvgMin / (float)numNegatives : 0.0f);
        this->fHitErrorAvgMax = (numPositives > 0 ? this->fHitErrorAvgMax / (float)numPositives : 0.0f);
        this->fHitErrorAvgCustomMin =
            (numCustomNegatives > 0 ? this->fHitErrorAvgCustomMin / (float)numCustomNegatives : 0.0f);
        this->fHitErrorAvgCustomMax =
            (numCustomPositives > 0 ? this->fHitErrorAvgCustomMax / (float)numCustomPositives : 0.0f);

        for(int hitdelta : this->hitdeltas) {
            this->fUnstableRate += ((float)hitdelta - averageDelta) * ((float)hitdelta - averageDelta);
        }
        this->fUnstableRate /= (float)this->hitdeltas.size();
        this->fUnstableRate = std::sqrt(this->fUnstableRate) * 10;

        // compensate for speed
        this->fUnstableRate /= this->fUnstableRateSpeedMultiplier;
    }
}

float LiveScore::getUnstableRate() const {
    this->updateHitErrorStats();
    return this->fUnstableRate;
}

float LiveScore::getHitErrorAvgMin() const {
    this->updateHitErrorStats();
    return this->fHitErrorAvgMin;
}

float LiveScore::getHitErrorAvgMax() const {
    this->updateHitErrorStats();
    return this->fHitErrorAvgMax;
}

float LiveScore::getHitErrorAvgCustomMin() const {
    this->updateHitErrorStats();
    return this->fHitErrorAvgCustomMin;
}

float LiveScore::getHitErrorAvgCustomMax() const {
    this->updateHitErrorStats();
    return this->fHitErrorAvgCustomMax;
}

void LiveScore::addHitResultComboEnd(LiveHitResult hit) {
    switch(hit) {
        case LiveHitResult::HIT_100K:
        case LiveHitResult::HIT_300K:
            this->iNum100ks++;
            break;

        case LiveHitResult::HIT_300G:
            this->iNum300gs++;
            break;

        default:
            break;
    }
}

void LiveScore::addSliderBreak() {
    this->iCombo = 0;
    this->iNumSliderBreaks++;

    this->onScoreChange();
}

void LiveScore::addPoints(int points, bool isSpinner) {
    this->iScoreV1 += (u64)points;

    if(isSpinner) this->iBonusPoints += points;  // only used for scorev2 calculation currently

    this->onScoreChange();
}

void LiveScore::setDead(bool dead) {
    if(this->bDead == dead) return;

    this->bDead = dead;

    if(this->bDead) this->bDied = true;

    this->onScoreChange();
}

void LiveScore::setTouchDevice() {
    using namespace flags::operators;
    this->mods.flags |= ModFlags::TouchDevice;
}

void LiveScore::addKeyCount(GameplayKeys key_flag) {
    switch(key_flag) {
        case GameplayKeys::K1:
            this->iNumK1++;
            break;
        case GameplayKeys::K2:
            this->iNumK2++;
            break;
        case GameplayKeys::M1:
            this->iNumM1++;
            break;
        case GameplayKeys::M2:
            this->iNumM2++;
            break;
        default:
            std::unreachable();
            break;
    }
}

std::vector<HealthSample> LiveScore::getHealthGraph() const {
    static constexpr i32 SPACING_MS = 2000;

    std::vector<HealthSample> graph;
    i32 spanStartMS = 0;
    for(const auto &hit : this->hitresults) {
        // the first one, then the lowest one of every span, so that short drops still show
        if(graph.size() < 2 || hit.timeMS - spanStartMS > SPACING_MS) {
            spanStartMS = hit.timeMS;
            graph.push_back({.timeMS = hit.timeMS, .health = hit.health});
        } else if(hit.health < graph.back().health) {
            graph.back() = {.timeMS = hit.timeMS, .health = hit.health};
        }
    }

    if(!graph.empty() && graph.back().timeMS < this->hitresults.back().timeMS) {
        graph.push_back({.timeMS = this->hitresults.back().timeMS, .health = this->hitresults.back().health});
    }
    return graph;
}

double LiveScore::getHealthIncrease(GameplayJudge *judge, LiveHitResult hit) {
    return getHealthIncrease(hit, judge->getHP(), judge->fHpMultiplierNormal, judge->fHpMultiplierComboEnd, 200.0);
}

double LiveScore::getHealthIncrease(LiveHitResult hit, double HP, double hpMultiplierNormal,
                                    double hpMultiplierComboEnd, double hpBarMaximumForNormalization) {
    using enum LiveHitResult;

    switch(hit) {
        case HIT_MISS:
            return (GameRules::mapDifficultyRange(HP, -6.0, -25.0, -40.0) / hpBarMaximumForNormalization);

        case HIT_50:
            return (hpMultiplierNormal * GameRules::mapDifficultyRange(HP, 0.4 * 8.0, 0.4, 0.4) /
                    hpBarMaximumForNormalization);

        case HIT_100:
            return (hpMultiplierNormal * GameRules::mapDifficultyRange(HP, 2.2 * 8.0, 2.2, 2.2) /
                    hpBarMaximumForNormalization);

        case HIT_300:
            return (hpMultiplierNormal * 6.0 / hpBarMaximumForNormalization);

        case HIT_MISS_SLIDERBREAK:
            return (GameRules::mapDifficultyRange(HP, -4.0, -15.0, -28.0) / hpBarMaximumForNormalization);

        case HIT_MU:
            return (hpMultiplierComboEnd * 6.0 / hpBarMaximumForNormalization);

        case HIT_100K:  // fallthrough (TODO: is this correct?)
        case HIT_300K:
            return (hpMultiplierComboEnd * 10.0 / hpBarMaximumForNormalization);

        case HIT_300G:
            return (hpMultiplierComboEnd * 14.0 / hpBarMaximumForNormalization);

        case HIT_SLIDER10:
            return (hpMultiplierNormal * 3.0 / hpBarMaximumForNormalization);

        case HIT_SLIDER30:
            return (hpMultiplierNormal * 4.0 / hpBarMaximumForNormalization);

        case HIT_SPINNERSPIN:
            return (hpMultiplierNormal * 1.7 / hpBarMaximumForNormalization);

        case HIT_SPINNERBONUS:
            return (hpMultiplierNormal * 2.0 / hpBarMaximumForNormalization);

        default:
            return 0.f;
    }
}

int LiveScore::getKeyCount(GameplayKeys key_flag) const {
    switch(key_flag) {
        case GameplayKeys::K1:
            return this->iNumK1;
        case GameplayKeys::K2:
            return this->iNumK2;
        case GameplayKeys::M1:
            return this->iNumM1;
        case GameplayKeys::M2:
            return this->iNumM2;
        default:
            std::unreachable();
            break;
    }
    std::unreachable();
}

std::string LiveScore::getModsStringForRichPresence() const {
    std::string modsString;

    if(osu->getModNF()) modsString.append("NF");
    if(osu->getModEZ()) modsString.append("EZ");
    if(osu->getModHD()) modsString.append("HD");
    if(osu->getModHR()) modsString.append("HR");
    if(osu->getModFreezeFrame()) modsString.append("FR");
    if(osu->getModTraceable()) modsString.append("TC");
    if(osu->getModSD()) modsString.append("SD");
    if(osu->getModNC())
        modsString.append("NC");
    else if(osu->getModDT())
        modsString.append("DT");
    if(osu->getModDKS()) modsString.append("DKS");
    if(osu->getModRelax()) modsString.append("RX");
    if(osu->getModHT()) modsString.append("HT");
    if(osu->getModAuto()) modsString.append("AT");
    if(osu->getModSpunout()) modsString.append("SO");
    if(osu->getModAutopilot()) modsString.append("AP");
    if(osu->getModSS()) modsString.append("PF");
    if(osu->getModScorev2()) modsString.append("v2");
    if(osu->getModTarget()) modsString.append("TP");
    if(osu->getModTD()) modsString.append("TD");

    return modsString;
}

void LiveScore::onScoreChange() {
    if(this->simulating || !osu->UIReady()) return;

    ui->getRoomScreen()->onClientScoreChange();

    // only used to block local scores for people who think they are very clever by quickly disabling auto just before
    // the end of a beatmap
    this->bIsUnranked |= (osu->getModAuto() || (osu->getModAutopilot() && osu->getModRelax()));

    if(osu->isInPlayMode()) {
        ui->getHUD()->updateScoreboard(true);
    }
}

float LiveScore::calculateAccuracy(int num300s, int num100s, int num50s, int numMisses) {
    const float totalHitPoints = num50s * (1.0f / 6.0f) + num100s * (2.0f / 6.0f) + num300s;
    const float totalNumHits = numMisses + num50s + num100s + num300s;

    if(totalNumHits > 0.0f) return (totalHitPoints / totalNumHits);

    return 0.0f;
}

// fwd decl to avoid including DifficultyCalculator.h
namespace neomod::DiffCalc {
extern const u32 PP_ALGORITHM_VERSION;
}

f64 FinishedScore::get_or_calc_pp(const DatabaseBeatmap *map) {
    f64 pp = this->get_pp();
    if(pp != -1.0 || !map) return pp;

    AsyncPPC::pp_calc_request request{.modFlags = this->mods.flags,
                                      .speedOverride = this->mods.speed,

                                      .AR = this->mods.get_naive_ar(map),
                                      .HP = this->mods.get_naive_hp(map),
                                      .CS = this->mods.get_naive_cs(map),
                                      .OD = this->mods.get_naive_od(map),

                                      .comboMax = this->comboMax,
                                      .numMisses = this->numMisses,
                                      .num300s = this->num300s,
                                      .num100s = this->num100s,
                                      .num50s = this->num50s,

                                      .legacyTotalScore = (u32)this->score,

                                      .scoreFromMcOsu = this->is_mcosu_imported()};

    auto info = AsyncPPC::query_result(request);
    if(info.pp != -1.0) {
        pp = info.pp;
        this->ppv2_score = info.pp;
        this->ppv2_version = DiffCalc::PP_ALGORITHM_VERSION;
        this->ppv2_total_stars = info.total_stars;
        this->ppv2_aim_stars = info.aim_stars;
        this->ppv2_speed_stars = info.speed_stars;
    }

    return pp;
};

f64 FinishedScore::get_pp() const {
    if(this->ppv2_version < DiffCalc::PP_ALGORITHM_VERSION) {
        return -1.0;
    } else {
        return this->ppv2_score;
    }
}

ScoreGrade FinishedScore::calculate_grade() const {
    float totalNumHits = this->numMisses + this->num50s + this->num100s + this->num300s;
    bool modHidden = (this->mods.has(ModFlags::Hidden));
    bool modFlashlight = (this->mods.has(ModFlags::Flashlight));

    float percent300s = 0.0f;
    float percent50s = 0.0f;
    if(totalNumHits > 0.0f) {
        percent300s = this->num300s / totalNumHits;
        percent50s = this->num50s / totalNumHits;
    }

    ScoreGrade grade = ScoreGrade::D;
    if(percent300s > 0.6f) grade = ScoreGrade::C;
    if((percent300s > 0.7f && this->numMisses == 0) || (percent300s > 0.8f)) grade = ScoreGrade::B;
    if((percent300s > 0.8f && this->numMisses == 0) || (percent300s > 0.9f)) grade = ScoreGrade::A;
    if(percent300s > 0.9f && percent50s <= 0.01f && this->numMisses == 0)
        grade = ((modHidden || modFlashlight) ? ScoreGrade::SH : ScoreGrade::S);
    if(this->numMisses == 0 && this->num50s == 0 && this->num100s == 0)
        grade = ((modHidden || modFlashlight) ? ScoreGrade::XH : ScoreGrade::X);

    return grade;
}

std::string FinishedScore::dbgstr() const {
    return fmt::format(
        R"(MD5Hash beatmap_hash: {}
    Replay::Mods mods.flags: {}
    const DatabaseBeatmap *map: {}
    u64 score: {}
    u64 spinner_bonus: {}
    u64 unixTimestamp: {}
    u64 play_time_ms: {}
    std::string playerName: {}
    std::string client: {}
    std::string server: {}
    std::vector<Replay::Frame> replay.size(): {}
    u64 peppy_replay_tms: {}
    i64 bancho_score_id: {}
    i32 player_id: {}
    int num300s: {}
    int num100s: {}
    int num50s: {}
    int numGekis: {}
    int numKatus: {}
    int numMisses: {}
    int comboMax: {}
    u32 ppv2_version: {}
    float ppv2_score: {}
    float ppv2_total_stars: {}
    float ppv2_aim_stars: {}
    float ppv2_speed_stars: {}
    int numSliderBreaks: {}
    float unstableRate: {}
    float hitErrorAvgMin: {}
    float hitErrorAvgMax: {}
    int maxPossibleCombo: {}
    int numHitObjects: {}
    int numCircles: {}
    ScoreGrade grade: {}
    bool perfect: {}
    bool passed: {}
    bool ragequit: {}
    bool is_online_score: {}
    bool is_online_replay_available: {})",
        beatmap_hash, fmt::underlying(mods.flags), fmt::ptr(map), score, spinner_bonus, unix_timestamp, play_time_ms,
        playerName, client, server, replay.size(), peppy_replay_tms, bancho_score_id, player_id, num300s, num100s,
        num50s, numGekis, numKatus, numMisses, comboMax, ppv2_version, ppv2_score, ppv2_total_stars, ppv2_aim_stars,
        ppv2_speed_stars, numSliderBreaks, unstableRate, hitErrorAvgMin, hitErrorAvgMax, maxPossibleCombo,
        numHitObjects, numCircles, fmt::underlying(grade), perfect, passed, ragequit, is_online_score,
        is_online_replay_available);
}
