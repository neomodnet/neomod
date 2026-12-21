// Copyright (c) 2024, kiwec, All rights reserved.
#include "BanchoSubmitter.h"

#include "AsyncPool.h"
#include "ContainerRanges.h"
#include "Database.h"
#include "Bancho.h"
#include "BanchoAes.h"
#include "BanchoNetworking.h"
#include "OsuConVars.h"
#include "ReplayFile.h"
#include "DatabaseBeatmap.h"
#include "Engine.h"
#include "NetworkHandler.h"
#include "NotificationOverlay.h"
#include "Parsing.h"
#include "RankingScreen.h"
#include "SongBrowser/SongBrowser.h"
#include "SString.h"
#include "SyncStoptoken.h"
#include "crypto.h"
#include "Logging.h"
#include "Timing.h"
#include "UI.h"
#include "i18n.h"
#include "score.h"
#include "Algorithms.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace {  // static namespace

struct PendingSubmission {
    FinishedScore score;  // without replay frames, those are only sent compressed
    Async::Future<std::vector<u8>> compressing;
    std::vector<u8> compressed_replay;
    u64 id;
    f64 next_attempt_time{0.0};
    u32 failed_attempts{0};
    bool in_flight{false};
};

// scores the server has neither accepted nor rejected yet
std::vector<PendingSubmission> pending;
u64 next_submission_id{0};

// aborts the requests in flight when the queue is dropped
Sync::stop_source submit_cancel;

// the answer is "key:value" entries separated by '|'. the entries after "chartId:<name>" belong to that chart,
// and its stats come as "<stat>Before" and "<stat>After" pairs.
BANCHO::Net::SubmissionResult parse_charts(std::string_view body) {
    using Result = BANCHO::Net::SubmissionResult;
    static constexpr std::array<std::pair<std::string_view, Result::Stat Result::Chart::*>, 6> STATS{{
        {"rank", &Result::Chart::rank},
        {"rankedScore", &Result::Chart::ranked_score},
        {"totalScore", &Result::Chart::total_score},
        {"maxCombo", &Result::Chart::max_combo},
        {"accuracy", &Result::Chart::accuracy},
        {"pp", &Result::Chart::pp},
    }};

    Result result;
    Result::Chart *chart = nullptr;
    for(std::string_view entry : SString::split(body, '|')) {
        entry = SString::trimmed(entry);
        const size_t colon = entry.find(':');
        if(colon == std::string_view::npos) continue;
        const std::string_view key = entry.substr(0, colon);
        const std::string_view value = entry.substr(colon + 1);

        if(key == "chartId") {
            chart = value == "beatmap" ? &result.beatmap : value == "overall" ? &result.overall : nullptr;
            result.has_charts |= chart != nullptr;
        } else if(key == "onlineScoreId") {
            result.online_score_id = Parsing::strto<i64>(value);
        } else if(chart) {
            for(const auto &[name, stat] : STATS) {
                if(!key.starts_with(name)) continue;
                if(const std::string_view suffix = key.substr(name.size()); suffix == "Before") {
                    (chart->*stat).before = Parsing::strto<f64>(value);
                } else if(suffix == "After") {
                    (chart->*stat).after = Parsing::strto<f64>(value);
                }
            }
        }
    }
    return result;
}

void on_submission_response(u64 id, const Mc::Net::Response &response) {
    const auto it = Mc::ranges::find(pending, id, &PendingSubmission::id);
    if(it == pending.end()) return;
    it->in_flight = false;

    const long code = response.response_code;
    const bool answered = response.success && code >= 200 && code < 300;
    const std::string_view body = answered ? SString::trimmed(response.text()) : std::string_view{};

    // an empty answer means the server doesn't see the player online yet.
    // other client errors than 408 and 429 mean the server will never take this request.
    if(answered ? body.empty() : (code < 300 || code >= 500 || code == 408 || code == 429)) {
        const std::string_view reason =
            answered ? std::string_view{_("not online on the server")} : std::string_view{response.error_msg};
        if(it->failed_attempts == 0) {
            ui->getNotificationOverlay()->addToast(tformat("Score submission failed ({}), retrying...", reason),
                                                   ToastClr::ERROR);
        }

        // 5s, 10s, 20s, 40s, then every minute
        const f64 delay = Mc::min(5.0 * (1 << Mc::min(it->failed_attempts, 4u)), 60.0);
        it->failed_attempts++;
        it->next_attempt_time = engine->getTime() + delay;
        debugLog("Score submission failed ({}), retrying in {}s", reason, delay);
        return;
    }

    BANCHO::Net::SubmissionResult result;
    if(!answered) {
        result.rejection_reason = response.error_msg;
    } else if(body.starts_with("error:")) {
        // "no" is a duplicate: an earlier attempt already got through
        if(const std::string_view reason = SString::trimmed(body.substr(6)); reason != "no") {
            result.rejection_reason = reason;
        }
    } else {
        debugLog("Score submit result: {}", body);
        result = parse_charts(body);
    }

    const FinishedScore score = std::move(it->score);
    pending.erase(it);

    if(!result.rejection_reason.empty()) {
        debugLog("Score submission rejected: {}", result.rejection_reason);
        ui->getNotificationOverlay()->addToast(tformat("Score submission rejected: {}", result.rejection_reason),
                                               ToastClr::ERROR);
    } else if(result.online_score_id != 0) {
        db->setBanchoScoreId(score, result.online_score_id);
    }

    // the leaderboard and the score buttons show which scores are still pending
    db->getOnlineLeaderboards().erase(score.beatmap_hash);
    ui->getSongBrowser()->rebuildScoreButtons();
    ui->getRankingScreen()->onScoreSubmitted(score, result);
}

// builds the request from the current session, so a retry after a reconnect uses the new credentials
void send_submission(PendingSubmission &sub) {
    const FinishedScore &score = sub.score;
    debugLog("Submitting score... (attempt {})", sub.failed_attempts + 1);
    constexpr auto GRADES = std::array{"XH", "SH", "X", "S", "A", "B", "C", "D", "F", "N"};

    std::array<u8, 32> iv;
    crypto::rng::get_rand(iv);

    Mc::Net::RequestOptions options{
        .user_agent = "osu!",
        .timeout = cv::net_transfer_timeout.getVal<long>(),
        .connect_timeout = 5,
        .cancel_token = submit_cancel.get_token(),
    };

    options.headers["token"] = BanchoState::cho_token;

    const auto add_field = [&options](std::string name, std::string_view value) {
        options.mime_parts.push_back({.name = std::move(name), .data = {value.begin(), value.end()}});
    };

    add_field("x", score.ragequit ? "1" : "0");
    add_field("ft", fmt::format("{}", score.passed ? 0 : score.play_time_ms));
    add_field("st", fmt::format("{}", score.passed ? score.play_time_ms : 0));
    add_field("fs", "0");  // the visual settings (TODO: not used by bancho.py)

    MD5String beatmap_hash_str = score.beatmap_hash.to_chars();
    add_field("bmk", beatmap_hash_str.string());
    add_field("sbk", score.storyboard_hash.to_chars().string());

    // supposed to be install_id|disk_uuid but we don't have an install id
    // so we just put disk uuid in both
    add_field("c1", fmt::format("{0}|{0}", BanchoState::get_disk_uuid()));

    add_field("pass", BanchoState::is_oauth ? BanchoState::cho_token : BanchoState::pw_md5.string());
    add_field("osuver", MC_STRINGIZE(OSU_VERSION_DATEONLY));
    add_field("iv", crypto::conv::encode64(iv));
    add_field("s", crypto::conv::encode64(BANCHO::AES::encrypt(iv, BanchoState::client_hashes)));

    {
        std::string score_data;
        score_data.append(beatmap_hash_str.string());
        assert(!score.map || score.map->getMD5().to_chars() == beatmap_hash_str);

        if(BanchoState::is_oauth) {
            score_data.append(":$token");
        } else {
            score_data.append(fmt::format(":{}", BanchoState::get_username()));
        }

        struct tm timeinfo;
        std::time_t timestamp = score.unix_timestamp;
        localtime_x(&timestamp, &timeinfo);

        std::array<char, 80> score_time{};
        strftime(score_time.data(), score_time.size(), "%y%m%d%H%M%S", &timeinfo);

        {
            auto idiot_check = fmt::format("chickenmcnuggets{}", score.num300s + score.num100s);
            idiot_check.append(fmt::format("o15{}{}", score.num50s, score.numGekis));
            idiot_check.append(fmt::format("smustard{}{}", score.numKatus, score.numMisses));
            idiot_check.append(fmt::format("uu{}", beatmap_hash_str.string()));
            idiot_check.append(fmt::format("{}{}", score.comboMax, score.perfect ? "True" : "False"));

            if(BanchoState::is_oauth) {
                idiot_check.append("$token");
            } else {
                idiot_check.append(BanchoState::get_username());
            }

            idiot_check.append(fmt::format("{}{}", score.score, GRADES[(int)score.grade]));
            idiot_check.append(
                fmt::format("{}Q{}", static_cast<u32>(score.mods.to_legacy()), score.passed ? "True" : "False"));
            idiot_check.append(fmt::format("0{}{}", OSU_VERSION_DATEONLY, score_time.data()));
            idiot_check.append(BanchoState::client_hashes);

            const MD5String idiot_hash{crypto::hash::md5(idiot_check)};
            score_data.append(":");
            score_data.append(idiot_hash.string());
        }
        score_data.append(fmt::format(":{}", score.num300s));
        score_data.append(fmt::format(":{}", score.num100s));
        score_data.append(fmt::format(":{}", score.num50s));
        score_data.append(fmt::format(":{}", score.numGekis));
        score_data.append(fmt::format(":{}", score.numKatus));
        score_data.append(fmt::format(":{}", score.numMisses));
        score_data.append(fmt::format(":{}", score.score));
        score_data.append(fmt::format(":{}", score.comboMax));
        score_data.append(fmt::format(":{}", score.perfect ? "True" : "False"));
        score_data.append(fmt::format(":{}", GRADES[(int)score.grade]));
        score_data.append(fmt::format(":{}", static_cast<u32>(score.mods.to_legacy())));
        score_data.append(fmt::format(":{}", score.passed ? "True" : "False"));
        score_data.append(":0");  // gamemode, always std
        score_data.append(fmt::format(":{}", score_time.data()));
        score_data.append(":mcosu");  // anticheat flags

        add_field("score", crypto::conv::encode64(BANCHO::AES::encrypt(iv, score_data)));
    }

    options.mime_parts.push_back({
        .filename = "replay",
        .name = "score",
        .data = sub.compressed_replay,
    });

    {
        Packet packet;
        Replay::Mods::pack_and_write(packet, score.mods);
        add_field("neomod-mods", crypto::conv::encode64(packet.data));
    }

    auto url = fmt::format("osu.{}/web/osu-submit-modular-selector.php", BanchoState::endpoint);
    sub.in_flight = true;
    networkHandler->httpRequestAsync(url, std::move(options), [id = sub.id](const Mc::Net::Response &response) {
        on_submission_response(id, response);
    });
}

}  // namespace

namespace BANCHO::Net {

void submit_score(FinishedScore score) {
    auto compressing = Async::submit(
        [frames = std::exchange(score.replay, {})] { return Replay::compress_frames(frames); }, Lane::Background);
    pending.push_back(PendingSubmission{
        .score = std::move(score),
        .compressing = std::move(compressing),
        .compressed_replay = {},
        .id = next_submission_id++,
    });
    update_submissions();
}

void update_submissions() {
    for(PendingSubmission &sub : pending) {
        if(sub.compressing.valid() && sub.compressing.is_ready()) sub.compressed_replay = sub.compressing.get();
    }
    std::erase_if(pending, [](const PendingSubmission &sub) {
        if(sub.compressing.valid() || sub.compressed_replay.size() > 24) return false;
        debugLog("Replay too small to submit! Compressed size: {:d} bytes", sub.compressed_replay.size());
        return true;
    });

    const f64 now = engine->getTime();
    for(PendingSubmission &sub : pending) {
        if(sub.compressing.valid() || sub.in_flight || now < sub.next_attempt_time) continue;

        // only the account that set the score can submit it
        if(!BanchoState::is_online() || BanchoState::endpoint != sub.score.server ||
           BanchoState::get_uid() != sub.score.player_id) {
            continue;
        }

        send_submission(sub);
    }
}

void cleanup_submissions() {
    submit_cancel.request_stop();
    submit_cancel = {};
    pending.clear();
}

std::vector<FinishedScore> get_pending_scores(const MD5Hash &beatmap_hash) {
    std::vector<FinishedScore> scores;
    for(const PendingSubmission &sub : pending) {
        if(sub.score.beatmap_hash == beatmap_hash) scores.push_back(sub.score);
    }
    return scores;
}

bool is_score_pending(const FinishedScore &score) {
    return Mc::ranges::any_of(pending, [&score](const PendingSubmission &sub) {
        return sub.score.beatmap_hash == score.beatmap_hash && sub.score.unix_timestamp == score.unix_timestamp &&
               sub.score.playerName == score.playerName;
    });
}

}  // namespace BANCHO::Net
