// Copyright (c) 2024, kiwec, 2025, WH, All rights reserved.
#include "LivePPCalc.h"

#include "Logging.h"

#include "Osu.h"
#include "BeatmapInterface.h"
#include "GameplayJudge.h"
#include "DatabaseBeatmap.h"
#include "DifficultyCalculator.h"
#include "MD5Hash.h"
#include "uwu.h"
#include "ConVar.h"

#include <memory>
#include <vector>

using namespace neomod;

namespace cv {
extern ConVar debug_pp;
}

struct LivePPCalc::LivePPCalcImpl {
    NOCOPY_NOMOVE(LivePPCalcImpl);

   public:
    struct LazyPPRes {  // to know what we are actually up-to-date with
        AsyncPPC::pp_res res{};
        i32 calc_index{-1};
    };
    BeatmapInterface *m_bmi;  // parent instance

    f32 m_live_stars{0.f};
    f32 m_live_pp{0.f};

    i32 m_last_calculated{-1};
    i32 m_last_queued{-1};

    bool m_calculated_valid{false};
    bool m_queued_valid{false};

    // returns whether the live values changed
    inline bool update_calc_res(i32 curIdx, const LazyPPRes &resPair) {
        m_calculated_valid = (resPair.calc_index == curIdx);
        m_last_calculated = resPair.calc_index;

        const bool changed = m_live_pp != resPair.res.pp || m_live_stars != resPair.res.total_stars;
        m_live_pp = resPair.res.pp;
        m_live_stars = resPair.res.total_stars;
        return changed;
    }
    inline void update_queued_idx(i32 queuedIdx) { m_last_queued = queuedIdx; }

    [[nodiscard]] inline bool needs_update(i32 curIdx) const {
        return !m_calculated_valid || (curIdx != m_last_calculated && curIdx >= 0);
    }

    inline bool needs_queue(i32 curIdx) {
        const bool was_invalid = !m_queued_valid;
        if(was_invalid) m_queued_valid = true;  // only force queue once
        return was_invalid || (curIdx != m_last_queued && curIdx >= 0);
    }

    // only accessed async
    struct LazyCalcParamCache {
        MD5Hash md5{};
        f32 AR{0.f}, CS{0.f};
        f32 speed_multiplier{0.f};
        bool hardRock{false};  // stacking offset direction
        DiffCalc::LOAD_DIFFOBJ_RESULT diffres{};
    } m_param_cache;

    struct LazyCalcParams {
        // the map as the play read it
        std::shared_ptr<const std::vector<u8>> data;
        MD5Hash md5;
        u64 legacy_total_score;
        f32 CS, AR, HP, OD;
        f32 speed_multiplier;
        int current_hitobject;
        int nb_circles, nb_sliders, nb_spinners;
        int highest_combo, nb_misses;
        int nb_300s, nb_100s, nb_50s;
        Replay::Mods mods;

        // to avoid rebuilding diffres unless something changes
        // (the star calc detects OD/autopilot changes itself via diffres.strainState)
        [[nodiscard]] LazyCalcParamCache &get_latest_cached(LazyCalcParamCache &c) const {
            const bool hardRock = flags::has<ModFlags::HardRock>(this->mods.flags);

            // rebuild as necessary
            if(c.md5 != this->md5 || c.AR != this->AR || c.CS != this->CS ||
               c.speed_multiplier != this->speed_multiplier || c.hardRock != hardRock) {
                c.md5 = this->md5;
                c.AR = this->AR;
                c.CS = this->CS;
                c.speed_multiplier = this->speed_multiplier;
                c.hardRock = hardRock;
                // get new diffres
                c.diffres = DatabaseBeatmap::loadDifficultyHitObjects(*this->data, this->AR, this->CS,
                                                                      this->speed_multiplier, hardRock);
            }
            return c;
        }
    };

    uwu::lazy_promise<std::function<LazyPPRes()>> m_calc_inst{{}};

    LivePPCalcImpl() = delete;
    LivePPCalcImpl(BeatmapInterface *parent) : m_bmi(parent) {}
    ~LivePPCalcImpl() = default;

    // designed in a way that most of the heavy lifting is done off-thread (inside the calc_inst invocation)
    bool update(const LiveScore &score) {
        const GameplayJudge *judge = m_bmi->getJudge();
        if(!judge) return false;
        const i32 cur_hobj = judge->getCurrentHitObjectIndex();

        if(!needs_update(cur_hobj)) {
            return false;
        }

        // get most recent results and update hud
        bool changed = false;
        if(auto maybe_res = m_calc_inst.try_get(); maybe_res != std::nullopt) {
            changed = update_calc_res(cur_hobj, *maybe_res);
        }

        if(!needs_queue(cur_hobj)) {
            return changed;
        }

        update_queued_idx(cur_hobj);

        const PlayedMap *played = judge->getMapData();
        m_calc_inst.enqueue([p =
                                 LazyCalcParams{
                                     .data = played ? played->data : nullptr,          //
                                     .md5 = played ? played->md5 : MD5Hash{},          //
                                     .legacy_total_score = score.getScore(),           //
                                     .CS = m_bmi->getCS(),                             //
                                     .AR = m_bmi->getAR(),                             //
                                     .HP = m_bmi->getHP(),                             //
                                     .OD = m_bmi->getOD(),                             //
                                     .speed_multiplier = m_bmi->getSpeedMultiplier(),  //
                                     .current_hitobject = cur_hobj,                    //
                                     .nb_circles = judge->getNumCirclesFinished(),     //
                                     .nb_sliders = judge->getNumSlidersFinished(),     //
                                     .nb_spinners = judge->getNumSpinnersFinished(),   //
                                     .highest_combo = score.getComboMax(),             //
                                     .nb_misses = score.getNumMisses(),                //
                                     .nb_300s = score.getNum300s(),                    //
                                     .nb_100s = score.getNum100s(),                    //
                                     .nb_50s = score.getNum50s(),                      //
                                     .mods = score.mods,                               //
                                 },
                             &old_cache = m_param_cache](void) -> LazyPPRes {
            LazyPPRes result;

            if(!p.data) return result;

            AsyncPPC::pp_res &retInfo = result.res;

            auto &cache = p.get_latest_cached(old_cache);
            DiffCalc::LOAD_DIFFOBJ_RESULT &diffres = cache.diffres;

            if(diffres.error.errc) return result;  // uh-oh

            const bool relax = flags::has<ModFlags::Relax>(p.mods.flags);
            const bool td = flags::has<ModFlags::TouchDevice>(p.mods.flags);
            const bool hidden = flags::has<ModFlags::Hidden>(p.mods.flags);
            const bool autopilot = flags::has<ModFlags::Autopilot>(p.mods.flags);
            const bool flashlight = flags::has<ModFlags::Flashlight>(p.mods.flags);
            const bool modAuto = flags::has<ModFlags::Autoplay>(p.mods.flags);

            DiffCalc::BeatmapDiffcalcData diffcalcData{.sortedHitObjects = diffres.diffobjects,
                                                       .CS = p.CS,
                                                       .HP = p.HP,
                                                       .AR = p.AR,
                                                       .OD = p.OD,
                                                       .fileCS = diffres.fileCS,
                                                       .fileHP = diffres.fileHP,
                                                       .fileOD = diffres.fileOD,
                                                       .hidden = hidden,
                                                       .relax = relax,
                                                       .autopilot = autopilot,
                                                       .touchDevice = td,
                                                       .flashlight = flashlight,
                                                       .speedMultiplier = p.speed_multiplier,
                                                       .breakDuration = diffres.totalBreakDuration};

            DiffCalc::DifficultyAttributes diffattrsOut{};

            // the first call computes the per-object fields for the whole map, later calls with a
            // larger upToObjectIndex reuse them via diffres.strainState
            DiffCalc::StarCalcParams params{.outAttributes = &diffattrsOut,
                                            .beatmapData = diffcalcData,
                                            .outAimStrains = nullptr,
                                            .outSpeedStrains = nullptr,
                                            .upToObjectIndex = p.current_hitobject,
                                            .cancelCheck = {},
                                            .strainState = &diffres.strainState};

            retInfo.total_stars = DiffCalc::calculateStarDiffForHitObjects(params);

            retInfo.aim_stars = diffattrsOut.AimDifficulty;
            retInfo.aim_slider_factor = diffattrsOut.SliderFactor;
            retInfo.difficult_aim_sliders = diffattrsOut.AimDifficultSliderCount;
            retInfo.difficult_aim_strains = diffattrsOut.AimDifficultStrainCount;
            retInfo.speed_stars = diffattrsOut.SpeedDifficulty;
            retInfo.speed_notes = diffattrsOut.SpeedNoteCount;
            retInfo.difficult_speed_strains = diffattrsOut.SpeedDifficultStrainCount;

            DiffCalc::PPv2CalcParams ppv2pars{
                .attributes = diffattrsOut,
                .modFlags = p.mods.flags,
                .timescale = p.mods.speed,
                .ar = p.AR,
                .od = p.OD,
                .numHitObjects = p.current_hitobject,
                .numCircles = p.nb_circles,
                .numSliders = p.nb_sliders,
                .numSpinners = p.nb_spinners,
                .maxPossibleCombo = (i32)diffres.getMaxComboAtIndex(p.current_hitobject < 0 ? 0 : p.current_hitobject),
                .combo = p.highest_combo,
                .misses = p.nb_misses,
                .c300 = p.nb_300s,
                .c100 = p.nb_100s,
                .c50 = p.nb_50s,
                .legacyTotalScore = (u32)p.legacy_total_score,
                .isMcOsuImported = false};

            // HACKHACK: for auto, just ignore reality and calculate maximum pp of a perfect play up until this point
            // this allows calculation after seeking and dropping combo
            // need to re-simulate the play up until that point to be accurate
            if(modAuto) {
                ppv2pars.combo = ppv2pars.maxPossibleCombo;
                ppv2pars.c300 = ppv2pars.numHitObjects;
                ppv2pars.c100 = ppv2pars.c50 = ppv2pars.misses = 0;
                ppv2pars.legacyTotalScore = 0;  // no score-based misscount
            }

            retInfo.pp = DiffCalc::calculatePPv2(ppv2pars);

            if(cv::debug_pp.getBool()) {
                logRaw("[LivePPCalc] PP: {} params (post):\n{}", retInfo.pp,
                       DiffCalc::PPv2CalcParamsToString(ppv2pars));
            }

            result.calc_index = p.current_hitobject;
            return result;
        });
        return changed;
    }

    void invalidate() {
        m_last_calculated = -1;
        m_last_queued = -1;
        m_calculated_valid = false;
        m_queued_valid = false;

        m_live_pp = 0.f;
        m_live_stars = 0.f;
    }
};

LivePPCalc::LivePPCalc(BeatmapInterface *parent) : pImpl(parent) {}
LivePPCalc::~LivePPCalc() = default;

bool LivePPCalc::update(const LiveScore &score) { return pImpl->update(score); }
void LivePPCalc::invalidate() { return pImpl->invalidate(); }

float LivePPCalc::get_stars() const { return pImpl->m_live_stars; }
float LivePPCalc::get_pp() const { return pImpl->m_live_pp; }
