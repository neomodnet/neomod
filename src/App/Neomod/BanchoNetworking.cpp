// Copyright (c) 2023, kiwec, All rights reserved.
#include "BanchoNetworking.h"

#include "ContainerRanges.h"
#include "Osu.h"
#include "Accounts.h"
#include "Bancho.h"
#include "BanchoProtocol.h"
#include "BanchoSubmitter.h"
#include "BanchoUsers.h"
#include "BeatmapInstaller.h"
#include "BeatmapInterface.h"
#include "DatabaseBeatmap.h"
#include "Chat.h"
#include "OsuConVars.h"
#include "ConVarHandler.h"
#include "Database.h"
#include "Downloader.h"
#include "Engine.h"
#include "Environment.h"
#include "File.h"
#include "Image.h"
#include "Lobby.h"
#include "NeomodUrl.h"
#include "NetworkHandler.h"
#include "OptionsOverlay.h"
#include "ResourceManager.h"
#include "RichPresence.h"
#include "RoomScreen.h"
#include "SongBrowser.h"
#include "SpectatorScreen.h"
#include "SString.h"
#include "SyncStoptoken.h"
#include "Timing.h"
#include "UserCard.h"
#include "UI.h"
#include "Logging.h"
#include "crypto.h"

#include "fmt/ranges.h"
#include "Span.h"

#include <ctime>
#include <utility>
#include <vector>

// Bancho protocol

namespace BANCHO::Net {
namespace {  // static namespace

// the packets queued for the next request, already in wire form (see append_to_batch)
Packet outgoing;
u64 last_packet_ms{0};
double seconds_between_pings{1.0};
double pong_expected_before{-1.};
std::string auth_token = "";
bool use_websockets = false;
std::shared_ptr<Mc::Net::WSInstance> websocket{nullptr};
double login_poll_timeout{-1.};

// armed per login/oauth-poll request so disconnect() can cancel an in-flight attempt.
// at most one login-related request is ever in flight at a time, so a single source suffices.
Sync::stop_source login_cancel;

// the wire form of a packet: id, compression flag (never set), payload length, payload
void append_to_batch(Packet &batch, const Packet &packet) {
    batch.write<u16>(packet.id);
    batch.write<u8>(0);
    batch.write<u32>(packet.data.size());
    batch.write_bytes(packet.data);
}

void parse_packets(Mc::span<const u8> packet_data) {
    PacketReader batch{packet_data};

    // Treat packet_data as a PONG even if it's empty
    // For HTTP polling, this makes sense (bancho.py sends nothing to save bandwidth)
    // And on websockets, we only call parse_packets() when it's not empty
    pong_expected_before = -1.0;

    // + 7 for packet header
    while(batch.remaining() >= 7) {
        u16 packet_id = batch.read<u16>();
        batch.skip<u8>();  // compression flag
        u32 packet_len = batch.read<u32>();

        if(packet_len > 10485760) {
            debugLog("Received a packet over 10Mb! Dropping response.");
            break;
        }

        if(packet_len > batch.remaining()) break;

        PacketReader incoming{batch.read_span(packet_len), packet_id};
        BanchoState::handle_packet(incoming);
        if(!incoming.good()) {
            logIfCV(debug_network, "{:d} ({:s}) was shorter than expected ({:d} bytes)", packet_id,
                    IncomingPackets_to_string((IncomingPackets)packet_id), packet_len);
        }

        // When we receive actual data, start polling fast again
        if(packet_id != INP_PONG) {
            seconds_between_pings = 1.0;
        }
    }

    // once per batch, so the friends online at login get one toast
    BANCHO::User::notify_status_changes();
}

void attempt_logging_in() {
    assert(!BanchoState::is_online());

    Mc::Net::RequestOptions options{
        .post_data = BanchoState::build_login_packet(),
        .user_agent = "osu!",
        .timeout = 30,
        .connect_timeout = 5,
    };

    options.headers["x-mcosu-ver"] = BanchoState::neomod_version;

    last_packet_ms = Timing::getTicksMS();

    // arm cancellation so disconnect() can abort this in-flight login attempt
    login_cancel = {};
    options.cancel_token = login_cancel.get_token();

    networkHandler->httpRequestAsync(BanchoState::game_endpoint, std::move(options), [](Mc::Net::Response response) {
        if(!response.success) {
            auto errmsg = fmt::format("Failed to log in: {}", response.error_msg);
            ui->getNotificationOverlay()->addToast(errmsg, ToastClr::ERROR);
            BanchoState::update_online_status(OnlineStatus::LOGGED_OUT);

            if(Env::cfg(OS::WASM) && response.response_code == 0) {
                // Provide extra guidance since "Connection failed" isn't very descriptive
                ui->getNotificationOverlay()->addToast(
                    "Either you are offline, or the server doesn't support the web version of " PACKAGE_NAME ".",
                    ToastClr::ERROR);
            }

            return;
        }

        // Update auth token
        if(const auto &cho_token_it = response.headers.find("cho-token"); cho_token_it != response.headers.end()) {
            auth_token = cho_token_it->second;

            // Emscripten seems to add a space at the start of the header... This is obviously wrong.
            // Maybe we shouldn't trim spaces at the *end*, but surely no server uses such weird tokens.
            SString::trim_inplace(auth_token);

            BanchoState::cho_token = auth_token;
            use_websockets = cv::prefer_websockets.getBool();
        }

        if(const auto &features_it = response.headers.find("x-mcosu-features"); features_it != response.headers.end()) {
            const auto &mcosu_features = features_it->second;
            if(mcosu_features.contains("submit=0")) {
                BanchoState::score_submission_policy = ServerPolicy::NO;
                debugLog("Server doesn't want score submission. :(");
            } else if(mcosu_features.contains("submit=1")) {
                BanchoState::score_submission_policy = ServerPolicy::YES;
                debugLog("Server wants score submission! :D");
            }
        }

        parse_packets(response.body);
    });
}

void send_bancho_packet_http(Mc::span<const u8> batch) {
    if(auth_token.empty()) return;

    Mc::Net::RequestOptions options{
        .user_agent = "osu!",
        .timeout = 30,
        .connect_timeout = 5,
    };

    options.headers["x-mcosu-ver"] = BanchoState::neomod_version;
    options.headers["osu-token"] = auth_token;

    // copy outgoing packet data for POST
    options.post_data.assign(batch.begin(), batch.end());

    networkHandler->httpRequestAsync(BanchoState::game_endpoint, std::move(options), [](Mc::Net::Response response) {
        if(!response.success) {
            debugLog("Failed to send packet, HTTP error {}", response.response_code);
            return;
        }

        parse_packets(response.body);
    });
}

void send_bancho_packet_ws(Mc::span<const u8> batch) {
    if(auth_token.empty()) return;

    if(websocket == nullptr || websocket->status.load(std::memory_order_relaxed) == Mc::Net::WSStatus::DISCONNECTED) {
        // We have been disconnected in less than 5 seconds.
        // Don't try to reconnect, server clearly doesn't want us to.
        // (without this, we would be spamming retries every frame)
        if(websocket && websocket->time_created + 5.0 > engine->getTime()) {
            // XXX: dropping websocket->out here
            use_websockets = false;
            send_bancho_packet_http(batch);
            return;
        }

        BanchoState::reconnect_websocket();
    }

    if(!websocket || websocket->status.load(std::memory_order_relaxed) == Mc::Net::WSStatus::UNSUPPORTED) {
        // fallback to http!
        if(websocket) {
            websocket = nullptr;
            use_websockets = false;
        }
        send_bancho_packet_http(batch);
    } else {
        // enqueue packets to be sent
        websocket->write(batch);
    }
}

}  // namespace

void update_networking() {
    // fake-online test sessions have no server: keep the network layer fully inert
    if(BanchoState::fake_online) return;

    // Rate limit to every 1ms at most
    static double last_update = 0;
    const double current_time = engine->getTime();
    if(current_time - last_update < 0.001) return;
    last_update = current_time;

    // Initialize last_packet_tms on first call
    if(last_packet_ms == 0) {
        last_packet_ms = Timing::getTicksMS();
    }

    // Poll login if we need to
    if(login_poll_timeout > 0 && current_time > login_poll_timeout) {
        login_poll_timeout = -1.;
        BanchoState::poll_login();
    }

    if(!BanchoState::is_online()) return;

    update_submissions();

    // Append missing presence/stats request packets
    // XXX: Rather than every second, this should be done once, and only once
    //      (if we remove the check, right now it could spam 1000x/second)
    static f64 last_presence_request = current_time;
    if(current_time > last_presence_request + 1.f) {
        last_presence_request = current_time;

        BANCHO::User::request_presence_batch();
        BANCHO::User::request_stats_batch();
    }

    // Set polling interval (depends on how "active" the player is)
    // This mimics stable, as measured by counting seconds in my head and looking at server logs
    if(osu && ui->getLobby()->isVisible()) seconds_between_pings = 1;
    if(BanchoState::spectating) seconds_between_pings = 1;
    if(BanchoState::is_in_a_multi_room() && seconds_between_pings > 3) seconds_between_pings = 3;
    if(use_websockets) seconds_between_pings = 30;

    // Send PING packet
    // - On HTTP, this is used to poll for new data.
    //   bancho.py accepts empty HTTP bodies, but some other servers require an actual PING packet.
    // - On Websockets, this is used as a keepalive mechanism.
    //   If you're implementing a server, make sure to send PONGs when using CloudFlare
    //   to keep the connection open for longer.
    const bool should_ping = Timing::getTicksMS() - last_packet_ms > (u64)(seconds_between_pings * 1000);
    if(should_ping && outgoing.data.empty()) {
        pong_expected_before = current_time + 10.0;

        append_to_batch(outgoing, Packet{OUTP_PING});

        // Polling gets slower over time, but resets when we receive new data
        if(seconds_between_pings < 30.0) {
            seconds_between_pings += 1.0;
        }
    }

    // Server timed out
    if(pong_expected_before > 0.0 && current_time > pong_expected_before) {
        pong_expected_before = -1.;

        if(use_websockets) {
            // cloudflare might have silently dropped the connection, try opening a new websocket
            if(websocket) websocket->status.store(Mc::Net::WSStatus::DISCONNECTED, std::memory_order_relaxed);
            websocket = nullptr;
        } else {
            BanchoState::disconnect();
            return;
        }
    }

    if(!outgoing.data.empty()) {
        last_packet_ms = Timing::getTicksMS();

        Packet out = std::exchange(outgoing, {});

        if(cv::debug_network.getBool()) {
            // DEBUG: If we're not sending the right amount of bytes, bancho.py just
            // chugs along! To try to detect it faster, we'll send two packets per request.
            append_to_batch(out, Packet{OUTP_PING});
        }

        if(use_websockets) {
            send_bancho_packet_ws(out.data);
        } else {
            send_bancho_packet_http(out.data);
        }
    }

    if(websocket) {
        auto received = websocket->read();
        if(!received.empty()) {
            parse_packets(received);
        }
    }
}

void send_packet(const Packet &packet) {
    // Don't queue any packets until we're logged in (or in a server-less fake session)
    if(!BanchoState::is_online() || BanchoState::fake_online) return;

    logIfCV(debug_network, "{:d} ({:s}): {:02x}", packet.id, OutgoingPackets_to_string((OutgoingPackets)packet.id),
            fmt::join(packet.data, " "));

    // We're not sending it immediately, instead we just add it to the pile of
    // packets to send
    append_to_batch(outgoing, packet);
}

void cleanup_networking() {
    // no thread to kill, just cleanup any remaining state
    auth_token = "";
    outgoing = {};
    cleanup_submissions();
}

}  // namespace BANCHO::Net

void BanchoState::poll_login() {
    if(BanchoState::get_online_status() != OnlineStatus::POLLING) return;

    auto challenge = Mc::Net::urlEncode(crypto::conv::encode64(BanchoState::oauth_challenge));
    auto proof = Mc::Net::urlEncode(crypto::conv::encode64(BanchoState::oauth_verifier));
    auto url = fmt::format("{}/connect/finish?challenge={}&proof={}", BanchoState::endpoint, challenge, proof);

    Mc::Net::RequestOptions options{
        .user_agent = BanchoState::user_agent,
        .timeout = 30,
        .connect_timeout = 5,
        .flags = Mc::Net::RequestOptions::FOLLOW_REDIRECTS,
    };

    // share the login-cancel source so disconnect() can abort an in-flight poll
    BANCHO::Net::login_cancel = {};
    options.cancel_token = BANCHO::Net::login_cancel.get_token();

    networkHandler->httpRequestAsync(url, std::move(options), [](Mc::Net::Response response) {
        if(response.success) {
            if(response.response_code == 204) {
                // callbacks already run on the main thread
                BANCHO::Net::login_poll_timeout = engine->getTime() + 0.5;
            } else {
                BANCHO::Net::login_poll_timeout = -1.;  // sanity reset
                Accounts::get(BanchoState::endpoint).oauth_token = response.text();
                Accounts::save();
                BanchoState::reconnect();
            }
        } else {
            BanchoState::update_online_status(OnlineStatus::LOGGED_OUT);
            auto errmsg = fmt::format("Failed to log in: {}", response.error_msg);
            ui->getNotificationOverlay()->addToast(errmsg, ToastClr::ERROR);
        }
    });
}

void BanchoState::disconnect(bool shutdown) {
    cvars().clearLayer(CvarEditor::SERVER);

    // reset
    BanchoState::nonsubmittable_notification_clicked = false;
    BanchoState::silence_end = 0.0;

    // Logout
    // This is a blocking call, but we *do* want this to block when quitting the game.
    if(BanchoState::is_online() && !BANCHO::Net::auth_token.empty()) {
        Packet logout{OUTP_LOGOUT};
        logout.write<u32>(0);
        Packet batch;
        BANCHO::Net::append_to_batch(batch, logout);

        Mc::Net::RequestOptions options{
            .post_data = std::string(batch.data.begin(), batch.data.end()),
            .user_agent = "osu!",
            .timeout = 5,
            .connect_timeout = 5,
        };

        options.headers["x-mcosu-ver"] = BanchoState::neomod_version;
        options.headers["osu-token"] = BANCHO::Net::auth_token;
        BANCHO::Net::auth_token = "";

        // use sync request for logout on shutdown to make sure it completes.
        // on WASM, KEEPALIVE uses fetch(keepalive) instead of blocking sync XHR.
        if(shutdown) {
            options.flags |= Mc::Net::RequestOptions::KEEPALIVE;
            networkHandler->httpRequestSynchronous(BanchoState::game_endpoint, std::move(options));
        } else {
            networkHandler->httpRequestAsync(BanchoState::game_endpoint, std::move(options));
        }
    } else if(BanchoState::is_logging_in() || BanchoState::get_online_status() == OnlineStatus::POLLING) {
        // cancel the in-flight login/oauth-poll request directly; its callback won't run
        BANCHO::Net::login_cancel.request_stop();
        BANCHO::Net::login_poll_timeout = -1.;
    }

    BANCHO::Net::outgoing = {};
    if(BANCHO::Net::websocket)
        BANCHO::Net::websocket->status.store(Mc::Net::WSStatus::DISCONNECTED, std::memory_order_relaxed);
    BANCHO::Net::websocket = nullptr;
    BANCHO::Net::use_websockets = false;

    BanchoState::set_uid(0);
    osu->getUserButton()->setID(0);

    BanchoState::is_oauth = false;
    BanchoState::fully_supports_neomod = false;
    BanchoState::endpoint = "";
    BanchoState::game_endpoint = "";
    Spectating::forget();
    BanchoState::spectators.clear();
    BanchoState::server_icon_url = "";
    if(BanchoState::server_icon != nullptr) {
        resourceManager->destroyResource(BanchoState::server_icon);
        BanchoState::server_icon = nullptr;
    }
    BanchoState::update_online_status(OnlineStatus::LOGGED_OUT);
    RichPresence::resetBanchoStatus();
    BanchoState::score_submission_policy = ServerPolicy::NO_PREFERENCE;

    BANCHO::User::logout_all_users();
    ui->getChat()->onDisconnect();
    ui->getSongBrowser()->onFilterScoresChange("Local", SongBrowser::LOGIN_STATE_FILTER_ID);

    // Nobody is going to take us out of a multiplayer match/room anymore
    // (we're offline by now, so the packets this would send go nowhere, and no score gets submitted)
    if(BanchoState::is_playing_a_multi_map() && osu->isInPlayMode()) {
        osu->getMapInterface()->stop(true);
    }
    if(BanchoState::is_in_a_multi_room()) {
        ui->getRoomScreen()->ragequit(false);
    }

    // Exit out of any online-only screens
    if(UIScreen *s = ui->getActiveScreen(); (s == ui->getSpectatorScreenBase()) || (s == ui->getLobbyBase()) ||
                                            (s == ui->getOsuDirectScreenBase()) || (s == ui->getRoomScreenBase())) {
        ui->setScreen(ui->getMainMenuBase());
    }

    // consumers check for cancellation where relevant
    Downloader::abort_downloads();

    if(Osu::isDiscordActivity() && !shutdown) ui->getRoomScreen()->showActivityOverlay();
}

void BanchoState::reconnect() {
    BanchoState::disconnect();

    // Disable autologin, in case there's an error while logging in
    // Will be reenabled after the login succeeds
    cv::mp_autologin.setValue(false);

    BanchoState::endpoint = cv::mp_server.getString();
    BanchoState::game_endpoint = "c." + BanchoState::endpoint;

    // the shell gets a new token from discord every time the activity starts
    if(Osu::isDiscordActivity()) {
        Accounts::get(BanchoState::endpoint).oauth_token = Environment::getEnvVariable("NEOMOD_DISCORD_TOKEN");
    }

    const Account *account = Accounts::find(BanchoState::endpoint);
    BanchoState::username = account && !account->username.empty() ? account->username : cv::name.getString();
    BanchoState::pw_md5 =
        account && account->password_md5.size() == 32 ? MD5String{account->password_md5.c_str()} : MD5String{};

    // Admins told me they don't want any clients to connect
    static constexpr const auto server_blacklist = std::array{
        "ppy.sh"sv,  // haven't asked, but the answer is obvious
        "gatari.pw"sv,
    };

    if(Mc::ranges::contains(server_blacklist, BanchoState::endpoint)) {
        ui->getNotificationOverlay()->addToast("This server does not allow " PACKAGE_NAME " clients.", ToastClr::ERROR);
        return;
    }

    // Admins told me they don't want score submission enabled
    static constexpr const auto submit_blacklist = std::array{
        "akatsuki.gg"sv,
        "ripple.moe"sv,
    };

    if(Mc::ranges::contains(submit_blacklist, BanchoState::endpoint)) {
        BanchoState::score_submission_policy = ServerPolicy::NO;
    }

    BanchoState::update_online_status(OnlineStatus::LOGIN_IN_PROGRESS);

    BANCHO::Net::attempt_logging_in();
}

// Close existing websocket and reopen a new one
void BanchoState::reconnect_websocket() {
    if(!BANCHO::Net::use_websockets) return;

    Mc::Net::WSOptions options;
    options.user_agent = "osu!";
    options.headers["x-mcosu-ver"] = BanchoState::neomod_version;
    options.headers["osu-token"] = BANCHO::Net::auth_token;

    const std::string url = BanchoState::game_endpoint + "/ws/";
    auto new_websocket = networkHandler->initWebsocket(url, options);
    if(BANCHO::Net::websocket != nullptr) {
        // don't lose outgoing packet queue
        new_websocket->write(BANCHO::Net::websocket->drain_output());
        BANCHO::Net::websocket->status.store(Mc::Net::WSStatus::DISCONNECTED, std::memory_order_relaxed);
    }
    BANCHO::Net::websocket = std::move(new_websocket);
}

bool BanchoState::fake_online{false};

void BanchoState::set_fake_online(bool enable) {
    if(enable) {
        if(BanchoState::is_online()) return;  // already online (real or fake)

        // minimal logged-in session with no server backing it: just enough state that the
        // online-gated UI behaves as if we're connected. the guards in update_networking()/
        // send_packet() keep this from ever touching the network.
        BanchoState::fake_online = true;
        if(BanchoState::endpoint.empty()) BanchoState::endpoint = "localhost";
        if(BanchoState::game_endpoint.empty()) BanchoState::game_endpoint = "http://localhost";
        BanchoState::cho_token = "fake";

        BanchoState::username = cv::name.getString();
        if(BanchoState::username.empty()) BanchoState::username = "TestUser";

        // set_uid() drives update_online_status() -> login button + options layout + cache dirs
        BanchoState::set_uid(2);  // any is_online_id(); a small positive id is fine without a server
        osu->onUserCardChange(BanchoState::username);
    } else {
        if(!BanchoState::fake_online) return;
        BanchoState::fake_online = false;
        // safe teardown: auth_token is empty in a fake session, so disconnect() sends no logout request
        BanchoState::disconnect();
    }
}

void BanchoState::fake_join_room(bool with_selected_map) {
    if(!BanchoState::is_online()) BanchoState::set_fake_online(true);

    // mirror Lobby::on_create_room_clicked's locally-built room, but hand it straight to
    // on_room_joined() instead of round-tripping a CREATE_ROOM packet through a server.
    Room room;
    room.id = 1;
    room.name = "Test Room";
    room.host_id = BanchoState::get_uid();
    room.slots.resize(1);
    room.slots[0].status = 4;  // not ready (occupied by us)
    room.slots[0].player_id = BanchoState::get_uid();
    room.nb_players = 1;
    room.nb_open_slots = 15;
    room.has_full_mods = BanchoState::fully_supports_neomod;  // (as a neomod server's room)
    // as a server's room with the selected map picked
    if(const auto *map = osu->getMapInterface()->getBeatmap(); with_selected_map && map) {
        room.map_id = map->getID();
        room.map_md5 = map->getMD5();
        room.map_name =
            fmt::format("{:s} - {:s} [{:s}]", map->getArtistLatin(), map->getTitleLatin(), map->getDifficultyName());
    }

    ui->getRoomScreen()->on_room_joined(room);
}
