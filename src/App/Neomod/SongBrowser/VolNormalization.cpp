// Copyright (c) 2024, kiwec, All rights reserved.
#include "VolNormalization.h"

#include "OsuConVars.h"
#include "DatabaseBeatmap.h"
#include "Database.h"
#include "Osu.h"
#include "Engine.h"
#include "LoudnessMeter.h"
#include "Thread.h"
#include "Timing.h"
#include "Logging.h"
#include "SyncJthread.h"
#include "SyncCV.h"
#include "SyncMutex.h"
#include "ContainerRanges.h"
#include "Hashing.h"
#include "Algorithms.h"
#include "UniquePtr.h"

#include <atomic>
#include <deque>
#include <vector>
#include <unordered_map>
#include <utility>

namespace VolNormalization {
namespace {
// per-worker scratch state: the meter, and the dedup cache for the audio file we just measured (different diffs in a
// beatmapset share an audio file)
struct WorkerCtx {
    LoudnessMeter meter;
    std::string last_song;
    f32 last_loudness{0.f};
};

// the integrated loudness of an audio file (real, or the fallback if it can't be measured). never returns 0.f, so
// storing it in DatabaseBeatmap::loudness unambiguously means "calculated".
f32 calc_one(const std::string &song_path, WorkerCtx &ctx) {
    const f32 fallback = cv::loudness_fallback.getFloat();

    // (nothing to measure, and it would match a fresh worker's empty dedup cache)
    if(song_path.empty()) return fallback;
    if(song_path == ctx.last_song) return ctx.last_loudness;

    ctx.last_song = song_path;
    ctx.last_loudness = ctx.meter.measure(song_path).value_or(fallback);
    return ctx.last_loudness;
}

struct LoudnessCalcThread {
    NOCOPY_NOMOVE(LoudnessCalcThread)
   public:
    std::atomic<u32> nb_computed{0};
    std::atomic<u32> nb_total;

    LoudnessCalcThread(std::vector<DatabaseBeatmap *> maps_to_calc)
        : nb_total(maps_to_calc.size() + 1),
          maps(std::move(maps_to_calc)),
          thr([this](const Sync::stop_token &stoken) { return this->run(stoken); }) {}
    ~LoudnessCalcThread() = default;

   private:
    std::vector<DatabaseBeatmap *> maps;
    Sync::jthread thr;

    void run(const Sync::stop_token &stoken) {
        McThread::set_current_thread_name("loudness_calc");
        McThread::set_current_thread_prio(McThread::Priority::LOW);

        WorkerCtx ctx;

        for(auto *map : this->maps) {
            while(osu->shouldPauseBGThreads() && !stoken.stop_requested()) {
                Timing::sleepMS(100);
            }
            Timing::sleep(0);

            if(stoken.stop_requested()) return;

            // (abort() joins this thread before the maps can go away)
            if(map->loudness.load(std::memory_order_acquire) == 0.f) {
                map->loudness.store(calc_one(map->getFullSoundFilePath(), ctx), std::memory_order_release);
            }
            this->nb_computed++;
        }

        this->nb_computed++;
    }
};

// persistent priority worker: a single long-lived thread that serves one-off requests
// queued by request_priority(). bypasses shouldPauseBGThreads() since these are on the
// critical path of "user clicks map -> hears music".
struct PriorityWorker {
    NOCOPY_NOMOVE(PriorityWorker)
   public:
    PriorityWorker() : thr([this](const Sync::stop_token &stoken) { return this->run(stoken); }) {}

    // members are destroyed in reverse declaration order: thr first, whose destructor calls
    // request_stop() + join(). the stop request wakes the stop_token wait, so no manual notify is needed.
    ~PriorityWorker() = default;

    void enqueue(DatabaseBeatmap *map) {
        if(!map) return;
        if(map->loudness.load(std::memory_order_acquire) != 0.f) return;

        {
            Sync::unique_lock lock(this->mtx);
            if(this->queued.contains(map)) return;
            this->queue.push_back(map);
            this->queued.insert(map);
        }
        this->cv.notify_one();
    }

    void drop_pending() {
        Sync::unique_lock lock(this->mtx);
        this->queue.clear();
        this->queued.clear();
        // the calculation can't be interrupted, but its result is dropped
        this->calculating = nullptr;
    }

   private:
    Sync::mutex mtx;
    Sync::condition_variable_any cv;
    std::deque<DatabaseBeatmap *> queue;
    Hash::flat::set<DatabaseBeatmap *> queued;  // dedup against in-flight queue contents
    // (the owners of requested maps call drop_pending() before freeing them, so a map is only known to be alive while
    // it's queued or this, with mtx held)
    DatabaseBeatmap *calculating{nullptr};
    Sync::jthread thr;

    void run(const Sync::stop_token &stoken) {
        McThread::set_current_thread_name("loudness_prio");
        McThread::set_current_thread_prio(McThread::Priority::LOW);

        WorkerCtx ctx;

        while(!stoken.stop_requested()) {
            DatabaseBeatmap *map = nullptr;
            std::string song_path;
            {
                Sync::unique_lock lock(this->mtx);
                this->cv.wait(lock, stoken, [this] { return !this->queue.empty(); });
                if(stoken.stop_requested()) return;

                map = this->queue.front();
                this->queue.pop_front();
                this->queued.erase(map);
                if(map->loudness.load(std::memory_order_acquire) != 0.f) continue;

                song_path = map->getFullSoundFilePath();
                this->calculating = map;
            }

            // the map isn't touched during the calculation, it can be freed meanwhile
            const f32 loudness = calc_one(song_path, ctx);

            Sync::unique_lock lock(this->mtx);
            if(std::exchange(this->calculating, nullptr) == map) {
                map->loudness.store(loudness, std::memory_order_release);
            }
        }
    }
};

std::vector<Mc::unique_ptr<LoudnessCalcThread>> s_threads;
Mc::unique_ptr<PriorityWorker> s_prio{nullptr};

}  // namespace

void loudness_cb(float new_value) {
    const bool new_bool = !!static_cast<int>(new_value);

    // Restart loudness calc.
    VolNormalization::abort();
    if(db && new_bool) {
        start_calc(db->loudness_to_calc);
    }
}

namespace {
u32 sum_counters(std::atomic<u32> LoudnessCalcThread::*counter) {
    u32 x = 0;
    for(const auto &thr : s_threads) {
        x += ((*thr).*counter).load(std::memory_order_acquire);
    }
    return x;
}
}  // namespace

u32 get_computed() { return sum_counters(&LoudnessCalcThread::nb_computed); }
u32 get_total() { return sum_counters(&LoudnessCalcThread::nb_total); }

void start_calc(std::span<DatabaseBeatmap *const> maps_to_calc) {
    VolNormalization::abort();
#ifdef MCENGINE_FEATURE_NO_THREADS
    // decoding whole songs would freeze the game: maps keep their fallback loudness
    return;
#endif
    if(maps_to_calc.empty()) return;
    if(!cv::normalize_loudness.getBool()) return;

    // group maps by audio file so each file is only decoded once
    // (due to diffs in a beatmapset sharing the same audio file)
    std::unordered_map<std::string, std::vector<DatabaseBeatmap *>> by_file;
    by_file.reserve(maps_to_calc.size());
    for(auto *map : maps_to_calc) {
        by_file[map->getFullSoundFilePath()].push_back(map);
    }

    // flatten into a list of groups, then distribute whole groups across threads
    // so no audio file is split between threads
    std::vector<std::vector<DatabaseBeatmap *>> groups;
    groups.reserve(by_file.size());
    for(auto &[_, maps] : by_file) {
        groups.push_back(std::move(maps));
    }

    i32 nb_threads = cv::loudness_calc_threads.getInt();
    if(nb_threads <= 0) {
        // dividing by 2 still burns cpu if hyperthreading is enabled, let's keep it at a sane amount of threads
        nb_threads = Mc::max(McThread::get_logical_cpu_count() / 3, 1);
    }
    const i32 nb_groups = static_cast<int>(groups.size());
    if(groups.size() < nb_threads) nb_threads = nb_groups;
    int chunk_size = nb_groups / nb_threads;
    int remainder = nb_groups % nb_threads;

    auto it = groups.begin();
    for(int i = 0; i < nb_threads; i++) {
        int cur_chunk_size = chunk_size + (i < remainder ? 1 : 0);

        std::vector<DatabaseBeatmap *> chunk;
        for(int j = 0; j < cur_chunk_size; j++) {
            auto &group = *(it + j);
            Mc::ranges::append(chunk, group);
        }
        it += cur_chunk_size;

        s_threads.emplace_back(Mc::make_unique<LoudnessCalcThread>(std::move(chunk)));
    }
}

void abort() { s_threads.clear(); }

void request_priority(DatabaseBeatmap *map) {
#ifdef MCENGINE_FEATURE_NO_THREADS
    // same as start_calc(), but the music is holding back until the map has a loudness
    if(map) map->loudness.store(cv::loudness_fallback.getFloat(), std::memory_order_release);
    return;
#endif
    if(!map) return;
    if(!cv::normalize_loudness.getBool()) return;
    if(!s_prio) {
        s_prio = Mc::make_unique<PriorityWorker>();
    }
    s_prio->enqueue(map);
}

void flush_priority() {
    if(s_prio) s_prio->drop_pending();
}

void shutdown() {
    VolNormalization::abort();
    s_prio.reset();
}

}  // namespace VolNormalization
