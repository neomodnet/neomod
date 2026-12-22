// Copyright (c) 2026, WH, All rights reserved.
// no-dependency/stub version of NetworkHandler
#include "config.h"

#include "NetworkHandler.h"
#include "Span.h"

#if !defined(MCENGINE_FEATURE_NETWORKING) || defined(MCENGINE_PLATFORM_WASM)

namespace Mc::Net {

// this function is always available (used for WASM with networking too)
std::string urlEncode(std::string_view input) noexcept {
    std::string result;
    result.reserve(input.size());

    static constexpr char hex[] = "0123456789ABCDEF";
    for(unsigned char c : input) {
        // RFC 3986 unreserved characters
        if((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
           c == '.' || c == '~') {
            result += static_cast<char>(c);
        } else {
            result += '%';
            result += hex[c >> 4];
            result += hex[c & 0x0F];
        }
    }

    return result;
}

}  // namespace Mc::Net

#if !defined(MCENGINE_FEATURE_NETWORKING)  // no networking at all

#include "Engine.h"

#include <utility>

namespace Mc::Net {

WSInstance::~WSInstance() = default;

void WSInstance::write(Mc::span<const u8> data) { this->out.insert(this->out.end(), data.begin(), data.end()); }

std::vector<u8> WSInstance::read() { return std::exchange(this->in, {}); }

std::vector<u8> WSInstance::drain_output() { return std::exchange(this->out, {}); }

namespace {
// what a request to an unreachable host gets
Response connectionFailure() {
    Response res;
    res.error_msg = "Networking is disabled in this build";
    return res;
}
}  // namespace

// fails everything as if offline: callbacks and websocket failures arrive in the next update()
struct NetworkImpl {
    struct FailedRequest {
        AsyncCallback callback;
        Sync::stop_token cancel_token;  // re-checked at dispatch: a cancelled request isn't delivered
    };

    std::vector<FailedRequest> failed_requests;
    std::vector<std::shared_ptr<WSInstance>> connecting_websockets;
};

NetworkHandler::NetworkHandler() : pImpl() {}
NetworkHandler::~NetworkHandler() = default;

// NOLINTNEXTLINE(performance-unnecessary-value-param): callers move into it for the real backends
Response NetworkHandler::httpRequestSynchronous(std::string_view /*url*/, RequestOptions /*options*/) {
    return connectionFailure();
}

void NetworkHandler::httpRequestAsync(std::string_view /*url*/, RequestOptions options, AsyncCallback callback) {
    if(!callback || options.cancel_token.stop_requested()) return;
    pImpl->failed_requests.emplace_back(std::move(callback), std::move(options.cancel_token));
}

std::shared_ptr<WSInstance> NetworkHandler::initWebsocket(std::string_view /*url*/, const WSOptions& /*options*/) {
    auto websocket = std::make_shared<WSInstance>();
    websocket->time_created = engine->getTime();
    pImpl->connecting_websockets.push_back(websocket);
    return websocket;
}

void NetworkHandler::update() {
    // a websocket that never connects ends up UNSUPPORTED, same as a failed upgrade
    for(const auto& websocket : std::exchange(pImpl->connecting_websockets, {})) {
        if(websocket->status.load(std::memory_order_relaxed) == WSStatus::CONNECTING) {
            websocket->status.store(WSStatus::UNSUPPORTED, std::memory_order_relaxed);
        }
    }

    // callbacks may submit new requests, which fail on the next tick
    for(auto& failed : std::exchange(pImpl->failed_requests, {})) {
        if(failed.cancel_token.stop_requested()) continue;
        failed.callback(connectionFailure());
    }
}

}  // namespace Mc::Net

#endif  // !defined(MCENGINE_FEATURE_NETWORKING)

#endif  // !defined(MCENGINE_FEATURE_NETWORKING) || defined(MCENGINE_PLATFORM_WASM)
