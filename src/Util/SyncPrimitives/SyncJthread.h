// Copyright (c) 2025-2026, WH, All rights reserved.
#pragma once
// jthreads (+ stop token support)

#include "config.h"
#include "SyncStoptoken.h"

#ifdef MCENGINE_PLATFORM_WASM

#include <thread>

namespace Sync {
using jthread = std::jthread;
}

#else

#include <cstddef>
#include <cstdint>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>

// fwd decls to avoid including SDL things here
#ifndef CDECLCALL
#if defined(MCENGINE_PLATFORM_WINDOWS) && !defined(__GNUC__)
#define CDECLCALL __cdecl
#else
#define CDECLCALL
#endif
#endif

// TODO: should probably turn Sync::jthread into McThread since we don't really
// do anything nsync-specific here
namespace McThread {
extern void on_thread_init() noexcept;
}

typedef struct SDL_Thread SDL_Thread;
typedef uint64_t SDL_ThreadID;

namespace Sync {

// ===================================================================
// sdl_jthread: thread with stop_token support + 8MB stack size
// ===================================================================
class sdl_jthread {
   private:
    SDL_Thread* m_thread{nullptr};
    stop_source m_stop_source;

    static SDL_Thread* create_thread_internal(void* ctx, void* entry) noexcept;

    template <typename F, typename... Args>
    struct thread_context {
        F func;
        std::tuple<Args...> args;
        stop_token token;

        template <size_t... I>
        static int CDECLCALL entry(void* data) {
            // as of now, just sets up some thread-local state we want for every thread created
            // (like DAZ + CTZ for SSE / FTZ for ARM)
            McThread::on_thread_init();

            auto* ctx = static_cast<thread_context*>(data);

            // call with or without stop_token depending on signature
            if constexpr(std::is_invocable_v<F, stop_token, Args...>) {
                std::move(ctx->func)(std::move(ctx->token), std::get<I>(std::move(ctx->args))...);
            } else {
                std::move(ctx->func)(std::get<I>(std::move(ctx->args))...);
            }

            delete ctx;
            return 0;
        }
    };

   public:
    using id = SDL_ThreadID;
    using native_handle_type = SDL_Thread*;

    sdl_jthread() noexcept = default;

    template <typename F, typename... Args>
    explicit sdl_jthread(F&& f, Args&&... args) {
        using context = thread_context<std::decay_t<F>, std::decay_t<Args>...>;

        // allocate the context/arg wrapper
        auto* ctx = new context{std::forward<F>(f), {std::forward<Args>(args)...}, m_stop_source.get_token()};

        m_thread = [ctx]<size_t... I>(std::index_sequence<I...>) {
            return create_thread_internal(ctx, (void*)&context::template entry<I...>);
        }(std::index_sequence_for<Args...>{});

        if(!m_thread) {
            delete ctx;  // cleanup on failure
        }
    }

    // member pointers have no call syntax of their own
    template <typename M, typename C, typename... Args>
    explicit sdl_jthread(M C::* member, Args&&... args)
        : sdl_jthread(std::mem_fn(member), std::forward<Args>(args)...) {}

    ~sdl_jthread() {
        if(joinable()) {
            request_stop();
            join();
        }
    }

    sdl_jthread(const sdl_jthread&) = delete;
    sdl_jthread(sdl_jthread&& other) noexcept
        : m_thread(other.m_thread), m_stop_source(std::move(other.m_stop_source)) {
        other.m_thread = nullptr;
    }
    sdl_jthread& operator=(const sdl_jthread&) = delete;
    sdl_jthread& operator=(sdl_jthread&& other) noexcept {
        if(this != &other) {
            if(joinable()) {
                request_stop();
                join();
            }

            m_thread = other.m_thread;
            other.m_thread = nullptr;
            m_stop_source = std::move(other.m_stop_source);
        }
        return *this;
    }

    void swap(sdl_jthread& other) noexcept {
        auto last = m_thread;
        m_thread = other.m_thread;
        other.m_thread = last;
        m_stop_source.swap(other.m_stop_source);
    }

    [[nodiscard]] bool joinable() const noexcept;

    void join();

    void detach();

    [[nodiscard]] id get_id() const noexcept;

    [[nodiscard]] native_handle_type native_handle() { return m_thread; }

    [[nodiscard]] static unsigned int hardware_concurrency() noexcept;

    // stop token functionality
    [[nodiscard]] stop_source& get_stop_source() noexcept { return m_stop_source; }

    [[nodiscard]] stop_token get_stop_token() noexcept { return m_stop_source.get_token(); }

    bool request_stop() noexcept { return m_stop_source.request_stop(); }
};

using jthread = sdl_jthread;

}  // namespace Sync

#endif
