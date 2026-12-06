#pragma once
// Copyright (c) 2015, PG & 2025, WH & 2025, kiwec, All rights reserved.
#include "config.h"

#include "noinclude.h"
#include "Registration.h"
#include "types.h"
#include "StaticPImpl.h"
#include "Hashing.h"
#include "SyncMutex.h"
#include "SyncStoptoken.h"

#include <string>
#include <string_view>
#include <functional>
#include <memory>
#include <atomic>
#include <vector>
#include <span>

// forward defs
#if defined(MCENGINE_FEATURE_NETWORKING) && !defined(MCENGINE_PLATFORM_WASM)
typedef void CURL;
typedef void CURLM;
#endif
class Engine;

// generic networking things, not BANCHO::Net
namespace Mc::Net {
struct NetworkImpl;

// standalone helper
// Fully URL-encodes a string, including slashes
[[nodiscard]] std::string urlEncode(std::string_view unencodedString) noexcept;

// public defs
enum class WSStatus : u8 {
    CONNECTING,
    CONNECTED,
    DISCONNECTED,
    UNSUPPORTED,
};

struct WSOptions {
    Hash::unstable_stringmap<std::string> headers;
    std::string user_agent;
    long connect_timeout{5};
};

struct WSInstance {
   private:
    NOCOPY_NOMOVE(WSInstance)
    friend class NetworkHandler;
    friend struct NetworkImpl;

   public:
    WSInstance() = default;
    // handle cleanup is managed by the network thread (Request owns the CurlEasy)
    ~WSInstance();

    std::atomic<WSStatus> status{WSStatus::CONNECTING};
    f64 time_created{0.f};

    // thread-safe I/O (on native, websocket I/O runs on the network thread)
    void write(std::span<const u8> data);
    [[nodiscard]] std::vector<u8> read();
    [[nodiscard]] std::vector<u8> drain_output();

   private:
    std::vector<u8> in;
    std::vector<u8> out;

#if defined(MCENGINE_FEATURE_NETWORKING) && defined(MCENGINE_PLATFORM_WASM)
    int handle{0};
#elif defined(MCENGINE_FEATURE_NETWORKING)
    CURL* handle{nullptr};
    Sync::mutex io_mutex;
    std::atomic<CURLM*> multi_wakeup{nullptr};  // CURLM*; set when connected, for waking poll on write()

    // Servers can send fragmented packets, we want to only append them
    // to "in" once the packets are complete.
    std::vector<u8> in_partial;
#endif
};

// async request options
struct RequestOptions {
    friend class NetworkHandler;
    friend struct NetworkImpl;

    struct MimePart {
        std::string filename{};
        std::string name{};
        std::vector<u8> data{};
    };

    Hash::unstable_stringmap<std::string> headers{};
    std::string post_data{};
    std::string user_agent{};
    std::vector<MimePart> mime_parts{};
    // upload progress while a request body is being sent, download progress after that.
    // the wasm backend only reports download progress.
    std::function<void(float)> progress_callback{nullptr};
    long timeout{5};
    long connect_timeout{5};

    // NOTE: not all flags are supported by all APIs/implementations
    static constexpr u8 FOLLOW_REDIRECTS = 1 << 0;
    static constexpr u8 WEBSOCKET = 1 << 1;  // TODO: remove this
    // KEEPALIVE: for httpRequestSynchronous, use a non-blocking fire-and-forget request
    // that survives page unload. on WASM this uses fetch(keepalive); on native it's a no-op
    // (the synchronous request already completes reliably).
    static constexpr u8 KEEPALIVE = 1 << 2;
    u8 flags{0};

    // optional cancellation: if a token is set and stop is requested before the request
    // finishes, the in-flight transfer is aborted and the callback is never invoked.
    // a native synchronous request returns a failed response instead (the wasm one ignores this).
    // the canceller keeps the matching Sync::stop_source alive and calls request_stop() to cancel.
    Sync::stop_token cancel_token{};
};

// async response data
struct Response {
   public:
    long response_code{0};
    std::vector<u8> body;
    std::string error_msg;
    Hash::unstable_stringmap<std::string> headers;
    bool success{false};

    // textual view of the body, for callers consuming text responses
    [[nodiscard]] std::string_view text() const noexcept {
        return {reinterpret_cast<const char*>(this->body.data()), this->body.size()};
    }
};

using AsyncCallback = std::function<void(Response response)>;

// NOTE: do not prepend url with https:// or http:// (or wss:// ws:// for initWebsocket), this will be auto-prepended depending on the use_https ConVar
class NetworkHandler {
    NOCOPY_NOMOVE(NetworkHandler)
   public:
    NetworkHandler();
    ~NetworkHandler();

    // synchronous requests
    Response httpRequestSynchronous(std::string_view url, RequestOptions options);

    // asynchronous API
    MC_UNREVOCABLE void httpRequestAsync(std::string_view url, RequestOptions options, AsyncCallback callback = {});

    // websockets
    // TODO: consolidate websocket/http to avoid needing this entirely
    // (should be able to just choose the implementation based off of http(s):// or ws(s):// protocol prefix)
    std::shared_ptr<WSInstance> initWebsocket(std::string_view url, const WSOptions& options);

   private:
    // callback update tick
    friend class ::Engine;
    void update();

    // implementation details
    friend struct NetworkImpl;
#if !defined(MCENGINE_FEATURE_NETWORKING)
    StaticPImpl<NetworkImpl, 48> pImpl;
#elif defined(MCENGINE_PLATFORM_WASM)
    StaticPImpl<NetworkImpl, 128> pImpl;
#else
    StaticPImpl<NetworkImpl, 704> pImpl;
#endif
};

}  // namespace Mc::Net

using Mc::Net::NetworkHandler;
extern NetworkHandler* networkHandler;
