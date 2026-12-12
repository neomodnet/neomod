// Copyright (c) 2025 kiwec, All rights reserved.
#include "DirectoryWatcher.h"

#include "config.h"

#ifdef MCENGINE_PLATFORM_WASM

// nothing outside of the game changes the virtual file system
struct DirWatcherImpl {};

DirectoryWatcher::DirectoryWatcher() : pImpl() {}
DirectoryWatcher::~DirectoryWatcher() = default;
Mc::Registration DirectoryWatcher::watch_directory(std::string /*path*/, FileChangeCallback /*cb*/) { return {}; }
void DirectoryWatcher::update() {}

#else

#include "ContainerRanges.h"
#include "File.h"
#include "Logging.h"
#include "Thread.h"
#include "Hashing.h"
#include "SyncCV.h"
#include "SyncJthread.h"
#include "SyncMutex.h"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <utility>
#include <vector>
#include <atomic>

#ifdef MCENGINE_PLATFORM_WINDOWS
#include "WinDebloatDefs.h"
#include <windows.h>
#include "UniString.h"
#endif

namespace fs = std::filesystem;

// The Windows implementation does not poll, only wakes up when files in folders on disk have changed
struct DirWatcherImpl {
   private:
    NOCOPY_NOMOVE(DirWatcherImpl)
   public:
    DirWatcherImpl() {
        this->init_wakeup_notification();
        this->thr = Sync::jthread([this](const Sync::stop_token& stoken) { return this->worker_loop(stoken); });
    }
    ~DirWatcherImpl() {
        assert(Mc::ranges::all_of(this->watches, &WatchEntry::detached) && "a watch outlived the DirectoryWatcher");
        // (the worker waits on the wakeup notification)
        this->thr.request_stop();
        this->thr.join();
        this->destroy_wakeup_notification();
    }

    u64 watch_directory(std::string path, FileChangeCallback cb) {
        assert(McThread::is_main_thread() && "directory watches belong to the main thread");
        if(!path.ends_with('/')) path.push_back('/');
        if(!Mc::ranges::contains(this->watches, path, &WatchEntry::dir)) {
            {
                Sync::scoped_lock lock(this->directories_mtx);
                this->directories.push_back(path);
                this->directories_changed = true;
            }
            this->notify_thread();
        }
        this->watches.push_back({.id = ++this->last_id, .dir = std::move(path), .cb = std::move(cb)});
        return this->last_id;
    }

    void end_watch(u64 id, Mc::Registration::End how) {
        assert(McThread::is_main_thread() && "directory watches belong to the main thread");
        const auto it = Mc::ranges::find(this->watches, id, &WatchEntry::id);
        if(it == this->watches.end()) return;
        if(how == Mc::Registration::End::DETACH) {
            it->detached = true;
            return;
        }
        const std::string dir = std::move(it->dir);
        this->watches.erase(it);
        if(!Mc::ranges::contains(this->watches, dir, &WatchEntry::dir)) {
            {
                Sync::scoped_lock lock(this->directories_mtx);
                std::erase(this->directories, dir);
                this->directories_changed = true;
            }
            this->notify_thread();
        }
    }

    void update() {
        if(this->finished_events_count.load(std::memory_order_acquire) == 0) return;

        std::vector<std::pair<std::string, FileChangeEvent> > events;
        {
            Sync::scoped_lock lock(this->finished_events_mtx);
            events.swap(this->finished_events);
            this->finished_events_count.store(0, std::memory_order_release);
        }

        // every callback is looked up right before it runs, since the one before it may have stopped any watch.
        // watches started from a callback don't get the events from before they existed (ids only grow)
        const u64 newest = this->last_id;
        for(const auto& [dir, event] : events) {
            for(u64 after = 0;;) {
                const auto it = Mc::ranges::find_if(
                    this->watches, [&](const WatchEntry& w) { return w.id > after && w.id <= newest && w.dir == dir; });
                if(it == this->watches.end()) break;
                after = it->id;
                // (a copy: the callback may stop its own watch)
                const FileChangeCallback cb = it->cb;
                cb(event);
            }
        }
    }

   private:
    struct UnconfirmedEvent {
        UnconfirmedEvent() = default;
        UnconfirmedEvent(FileChangeEvent fevent) : UnconfirmedEvent() { this->event = std::move(fevent); }
        FileChangeEvent event{};
        u8 stable_checks{0};  // consecutive checks where timestamp was stable
#ifdef MCENGINE_PLATFORM_WINDOWS
        fs::file_time_type last_write{};  // what the timestamp was at the last check
#endif
    };

    struct WatchEntry {
        u64 id;
        std::string dir;
        FileChangeCallback cb;
        bool detached{false};  // no Registration left that could stop it
    };
    // main thread only, in the order they were started
    std::vector<WatchEntry> watches;
    u64 last_id{0};

    // what the worker watches: every directory that has a watch
    Sync::mutex directories_mtx;
    std::vector<std::string> directories;
    bool directories_changed{false};

    // the watched directory each event is for
    Sync::mutex finished_events_mtx;
    std::vector<std::pair<std::string, FileChangeEvent> > finished_events;
    std::atomic<uSz> finished_events_count{0};

    Sync::jthread thr;

    // locking here also makes the size store safe against a concurrent update() clearing the vector
    void queue_finished_event(const std::string& dir, FileChangeEvent event) {
        Sync::scoped_lock lock(this->finished_events_mtx);
        this->finished_events.emplace_back(dir, std::move(event));
        this->finished_events_count.store(this->finished_events.size(), std::memory_order_release);
    }

#ifdef MCENGINE_PLATFORM_WINDOWS
   private:
    HANDLE wakeup_event{INVALID_HANDLE_VALUE};

    void init_wakeup_notification() {
        this->wakeup_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        assert(wakeup_event != INVALID_HANDLE_VALUE);
    }
    void destroy_wakeup_notification() { CloseHandle(this->wakeup_event); }
    void notify_thread() { SetEvent(this->wakeup_event); }

    struct DirectoryState {
        Hash::stable_stringmap<UnconfirmedEvent> unconfirmed_events{};

        struct WinDirState {
            WinDirState() = default;
            ~WinDirState() {
                if(this->dir_handle != INVALID_HANDLE_VALUE) {
                    CancelIo(this->dir_handle);
                    CloseHandle(this->dir_handle);
                }
                if(this->overlapped.hEvent) CloseHandle(this->overlapped.hEvent);
            }

            WinDirState(const WinDirState&) = delete;

            WinDirState(WinDirState&& other) noexcept : dir_handle(other.dir_handle), overlapped(other.overlapped) {
                other.dir_handle = INVALID_HANDLE_VALUE;
                other.overlapped = {};
            }

            WinDirState& operator=(const WinDirState&) = delete;

            WinDirState& operator=(WinDirState&& other) noexcept {
                if(this != &other) {
                    if(this->dir_handle != INVALID_HANDLE_VALUE) {
                        CancelIo(this->dir_handle);
                        CloseHandle(this->dir_handle);
                    }
                    this->dir_handle = other.dir_handle;
                    other.dir_handle = INVALID_HANDLE_VALUE;

                    if(this->overlapped.hEvent) CloseHandle(this->overlapped.hEvent);
                    this->overlapped = other.overlapped;
                    other.overlapped = {};
                }
                return *this;
            }

            HANDLE dir_handle{INVALID_HANDLE_VALUE};
            OVERLAPPED overlapped{};
        } w;

        alignas(DWORD) std::array<u8, 4096> buffer{};
        bool read_pending{false};
    };

    void worker_loop(const Sync::stop_token& stoken) {
        McThread::set_current_thread_name("dir_watcher");
        McThread::set_current_thread_prio(McThread::Priority::LOW);

        Hash::stable_stringmap<DirectoryState> active_directories;
        // element pointers: emplace can rehash and invalidate iterators, but not pointers
        std::vector<Hash::stable_stringmap<DirectoryState>::value_type*> directories_to_init;

        // Create manual-reset event for stop signaling
        HANDLE stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if(!stop_event) {
            debugLog("DirectoryWatcher: failed to create stop event");
            return;
        }

        // Signal stop event when stop is requested
        Sync::stop_callback stop_cb(stoken, [stop_event]() { SetEvent(stop_event); });

        while(!stoken.stop_requested()) {
            this->sync_directories(active_directories, directories_to_init);

            // Initialize new directories
            for(const auto& it : directories_to_init) {
                auto& state = it->second;
                const auto& path = it->first;
                const std::wstring uni_path{UniString::to_wide(std::string_view{path})};

                state.w.dir_handle = CreateFileW(
                    uni_path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);

                if(state.w.dir_handle == INVALID_HANDLE_VALUE) {
                    debugLog("DirectoryWatcher: failed to open directory: {}", path);
                    continue;
                }

                state.w.overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                if(!state.w.overlapped.hEvent) {
                    debugLog("DirectoryWatcher: failed to create event for directory: {}", path);
                    CloseHandle(state.w.dir_handle);
                    state.w.dir_handle = INVALID_HANDLE_VALUE;
                    continue;
                }
            }
            directories_to_init.clear();

            // Issue ReadDirectoryChangesW calls for directories that don't have one pending
            for(auto& [path, state] : active_directories) {
                if(state.w.dir_handle == INVALID_HANDLE_VALUE) continue;
                if(state.read_pending) continue;

                ResetEvent(state.w.overlapped.hEvent);
                BOOL result = ReadDirectoryChangesW(state.w.dir_handle, state.buffer.data(),
                                                    static_cast<DWORD>(state.buffer.size()), FALSE,
                                                    FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                                        FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
                                                    nullptr, &state.w.overlapped, nullptr);

                if(result || GetLastError() == ERROR_IO_PENDING) {
                    state.read_pending = true;
                } else {
                    debugLog("DirectoryWatcher: ReadDirectoryChangesW failed for {}: error {}", path, GetLastError());
                }
            }

            // Collect event handles to wait on
            std::vector<HANDLE> wait_handles;

            // Always include stop event and wakeup event
            wait_handles.push_back(stop_event);
            wait_handles.push_back(this->wakeup_event);

            for(auto& [path, state] : active_directories) {
                if(state.read_pending && state.w.overlapped.hEvent) {
                    wait_handles.push_back(state.w.overlapped.hEvent);
                }
            }

            // Check if we have any unconfirmed events that need debouncing
            bool has_unconfirmed = false;
            for(const auto& [path, state] : active_directories) {
                if(!state.unconfirmed_events.empty()) {
                    has_unconfirmed = true;
                    break;
                }
            }

            // Wait for events: use timeout only when we have unconfirmed events to debounce
            DWORD wait_timeout = has_unconfirmed ? 100 : INFINITE;
            DWORD wait_result = WaitForMultipleObjects(static_cast<DWORD>(wait_handles.size()), wait_handles.data(),
                                                       FALSE, wait_timeout);

            // Check if stop was signaled
            if(wait_result == WAIT_OBJECT_0) {
                break;
            }

            // wakeup_event (for directory add/remove) is at index 1, but it's auto-reset so we don't have to do anything

            // Process completed notifications
            for(auto& [path, state] : active_directories) {
                if(!state.read_pending) continue;

                DWORD bytes_transferred = 0;
                BOOL completed =
                    GetOverlappedResult(state.w.dir_handle, &state.w.overlapped, &bytes_transferred, FALSE);

                if(!completed) {
                    if(GetLastError() != ERROR_IO_INCOMPLETE) {
                        debugLog("DirectoryWatcher: GetOverlappedResult failed for {}: error {}", path, GetLastError());
                        state.read_pending = false;
                    }
                    // Still pending, will check next iteration
                    continue;
                }

                state.read_pending = false;

                if(bytes_transferred == 0) continue;

                // Process notifications
                uSz offset = 0;
                FILE_NOTIFY_INFORMATION* notify = nullptr;
                do {
                    notify = reinterpret_cast<FILE_NOTIFY_INFORMATION*>(state.buffer.data() + offset);

                    std::wstring wide_filename{&notify->FileName[0], notify->FileNameLength / sizeof(WCHAR)};

                    // The directory is guaranteed to end with a '/', since we made sure when we added it.
                    std::string std_filepath{fmt::format("{}{}", path, UniString::to_utf8(wide_filename))};
                    std::wstring wide_filepath{UniString::to_wide(std_filepath)};

                    std::error_code ec;
                    auto file_status = fs::status(wide_filepath.c_str(), ec);

                    const bool is_dir = !ec && file_status.type() == fs::file_type::directory;

                    // Handle deletions immediately
                    if(ec || (file_status.type() != fs::file_type::regular && !is_dir)) {
                        if(notify->Action == FILE_ACTION_REMOVED || notify->Action == FILE_ACTION_RENAMED_OLD_NAME) {
                            this->queue_finished_event(
                                path, FileChangeEvent{.path = std_filepath, .type = FileChangeType::DELETED});
                            state.unconfirmed_events.erase(std_filepath);
                        }
                    } else {
                        // For creations and modifications, add to unconfirmed (needs debouncing)
                        auto file_time = fs::last_write_time(wide_filepath.c_str(), ec);
                        if(!ec) {
                            FileChangeType change_type = FileChangeType::MODIFIED;
                            if(notify->Action == FILE_ACTION_ADDED || notify->Action == FILE_ACTION_RENAMED_NEW_NAME) {
                                change_type = FileChangeType::CREATED;
                            }

                            auto it = state.unconfirmed_events.find(std_filepath);
                            if(it != state.unconfirmed_events.end()) {
                                auto& existing = it->second;
                                // File was already an unconfirmed event, so update timestamp and reset stability counter
                                // but preserve CREATED type if that's what we saw first
                                if(existing.event.type != FileChangeType::CREATED) {
                                    existing.event.type = change_type;
                                }
                                existing.last_write = file_time;
                                existing.stable_checks = 0;
                            } else {
                                // New unconfirmed event
                                auto& unconfirmed = state.unconfirmed_events[std_filepath] =
                                    UnconfirmedEvent({.path = std_filepath, .type = change_type, .is_dir = is_dir});
                                unconfirmed.last_write = file_time;
                            }
                        }
                    }

                    offset += notify->NextEntryOffset;
                } while(notify->NextEntryOffset != 0);
            }

            // Check unconfirmed events for stability (debouncing)
            // Require at least 2 consecutive stable checks (200ms) before confirming
            for(auto& [path, state] : active_directories) {
                std::vector<std::string> to_confirm;

                for(auto& [file, unconfirmed] : state.unconfirmed_events) {
                    std::wstring uni_path{UniString::to_wide(file)};
                    std::error_code ec;
                    auto current_time = fs::last_write_time(uni_path.c_str(), ec);

                    if(ec) {
                        // File was deleted or became inaccessible
                        to_confirm.push_back(file);
                        continue;
                    }

                    // Check if timestamp is stable
                    if(current_time == unconfirmed.last_write) {
                        unconfirmed.stable_checks++;

                        // Only confirm after 2+ consecutive stable checks
                        if(unconfirmed.stable_checks >= 2) {
                            to_confirm.push_back(file);
                            this->queue_finished_event(path, unconfirmed.event);
                        }
                    } else {
                        // Timestamp changed, reset counter and update
                        unconfirmed.last_write = current_time;
                        unconfirmed.stable_checks = 0;
                    }
                }

                for(const auto& file : to_confirm) {
                    state.unconfirmed_events.erase(file);
                }
            }
        }

        CloseHandle(stop_event);
    }
#else
   private:
    // Generic implementation (polling)

    // wakes the worker between polls, for a changed watch list (and a stop request)
    Sync::condition_variable_any wakeup_cv;
    void init_wakeup_notification() {}
    void destroy_wakeup_notification() {}
    void notify_thread() { this->wakeup_cv.notify_one(); }

    struct Stamp {
        i64 mtime{0};
        u32 mtime_nsec{0};
        bool is_dir{false};
        bool operator==(const Stamp&) const = default;
    };

    struct DirectoryState {
        Hash::stable_stringmap<UnconfirmedEvent> unconfirmed_events{};
        Hash::stable_stringmap<Stamp> files{};
        fs::file_time_type dir_mtime{};
    };

    void worker_loop(const Sync::stop_token& stoken) {
        McThread::set_current_thread_name("dir_watcher");
        McThread::set_current_thread_prio(McThread::Priority::LOW);

        // Windows & OSX do not provide APIs that tell you when a file is
        // *done* being written to; and thus, they require debouncing, i.e.
        // waiting 100ms to make sure it's no longer getting writes.

        // To keep things "simple" for now, we'll just do the simplest method
        // that works on all platforms: manually checking for changes.

        // The downside is that this doesn't work recursively, so we can't
        // just monitor the entire Skins/ and Songs/ directories.

        static auto getFileTimes = [](const std::string& dir_path) -> Hash::stable_stringmap<Stamp> {
            Hash::stable_stringmap<Stamp> files;

            // files and direct subdirectories: a directory's mtime moves while entries are being added to it,
            // so a folder being copied in debounces just like a file being written. the listing carries the
            // mtimes, so nothing is stat'ed by path
            std::vector<File::DirEntry> entries;
            File::getDirectoryEntries(dir_path, File::DirContents::ALL, entries);
            for(const auto& entry : entries) {
                files[dir_path + entry.name] = {.mtime = entry.mtime,
                                                .mtime_nsec = entry.mtime_nsec,
                                                .is_dir = entry.type == File::FILETYPE::FOLDER};
            }

            return files;
        };

        Hash::stable_stringmap<DirectoryState> active_directories;
        // element pointers: emplace can rehash and invalidate iterators, but not pointers
        std::vector<Hash::stable_stringmap<DirectoryState>::value_type*> directories_to_init;
        u64 tick_count = 0;
        while(!stoken.stop_requested()) {
            // every 10th tick (1s) is a full sweep, catching changes that don't bump the dir mtime
            // (in-place rewrites, filesystems with coarse/unreliable dir mtimes)
            const bool sweep_tick = (tick_count++ % 10) == 0;
            this->sync_directories(active_directories, directories_to_init);
            {
                // Initialize state now (avoiding lock)
                for(const auto& it : directories_to_init) {
                    auto& path = it->first;
                    auto& state = it->second;
                    // read the dir mtime before enumerating, so a change racing the enumeration
                    // causes a redundant rescan next tick instead of a miss
                    std::error_code ec;
                    state.dir_mtime = fs::last_write_time(path, ec);
                    state.files = getFileTimes(path);
                }
                directories_to_init.clear();
            }

            // Check for changes
            for(auto& [path, state] : active_directories) {
                // gate the expensive scan behind a single stat of the watched dir itself:
                // entry creations/deletions/renames bump its mtime, in-place rewrites of
                // existing files don't (those are only caught by the periodic sweep)
                std::error_code ec;
                const auto current_dir_mtime = fs::last_write_time(path, ec);
                const bool scan_needed = ec  // dir vanished, rescan so files get reported as deleted
                                         || current_dir_mtime != state.dir_mtime  // entry added/removed/renamed
                                         || !state.unconfirmed_events.empty()     // debouncing needs consecutive checks
                                         || sweep_tick;
                if(!scan_needed) continue;

                auto latest_files = getFileTimes(path);

                // Deletions
                for(auto& [file, stamp] : state.files) {
                    if(!latest_files.contains(file)) {
                        // drop any pending unconfirmed event for it, like the windows path does
                        state.unconfirmed_events.erase(file);
                        this->queue_finished_event(
                            path,
                            FileChangeEvent{.path = file, .type = FileChangeType::DELETED, .is_dir = stamp.is_dir});
                        continue;
                    }
                }

                for(auto& [file, stamp] : latest_files) {
                    // Creations
                    if(!state.files.contains(file)) {
                        state.unconfirmed_events[file] =
                            UnconfirmedEvent({.path = file, .type = FileChangeType::CREATED, .is_dir = stamp.is_dir});

                        continue;
                    }

                    // Modifications
                    if(state.files[file] != stamp) {
                        auto it = state.unconfirmed_events.find(file);
                        if(it != state.unconfirmed_events.end()) {
                            auto& existing = it->second;
                            // Reset stability, but preserve CREATED type
                            if(existing.event.type != FileChangeType::CREATED) {
                                existing.event.type = FileChangeType::MODIFIED;
                            }
                            existing.stable_checks = 0;
                        } else {
                            state.unconfirmed_events[file] = UnconfirmedEvent(
                                {.path = file, .type = FileChangeType::MODIFIED, .is_dir = stamp.is_dir});
                        }
                        continue;
                    }

                    // Finalization check (timestamp stable)
                    if(state.files[file] == stamp) {
                        auto it = state.unconfirmed_events.find(file);
                        if(it != state.unconfirmed_events.end()) {
                            auto& existing = it->second;
                            existing.stable_checks++;

                            // Only confirm after 2+ consecutive stable checks
                            if(existing.stable_checks >= 2) {
                                this->queue_finished_event(path, existing.event);
                                state.unconfirmed_events.erase(file);
                            }
                        }
                        continue;
                    }
                }

                state.files = std::move(latest_files);
                state.dir_mtime = current_dir_mtime;
            }

            Sync::unique_lock<Sync::mutex> lock(this->directories_mtx);
            this->wakeup_cv.wait_for(lock, stoken, std::chrono::milliseconds(100),
                                     [this] { return this->directories_changed; });
        }
    }
#endif

    // (worker) brings the watched directories in line with `directories`, collecting the new ones in `added`
    void sync_directories(Hash::stable_stringmap<DirectoryState>& active,
                          std::vector<Hash::stable_stringmap<DirectoryState>::value_type*>& added) {
        Sync::scoped_lock lock(this->directories_mtx);
        if(!std::exchange(this->directories_changed, false)) return;
        std::erase_if(active,
                      [this](const auto& entry) { return !Mc::ranges::contains(this->directories, entry.first); });
        for(const auto& dir : this->directories) {
            if(auto [it, inserted] = active.try_emplace(dir); inserted) added.push_back(&*it);
        }
    }
};

DirectoryWatcher::DirectoryWatcher() : pImpl() {}

DirectoryWatcher::~DirectoryWatcher() = default;

Mc::Registration DirectoryWatcher::watch_directory(std::string path, FileChangeCallback cb) {
    return {[](void* self, u64 id, Mc::Registration::End how) {
                static_cast<DirectoryWatcher*>(self)->pImpl->end_watch(id, how);
            },
            this, pImpl->watch_directory(std::move(path), std::move(cb))};
}

void DirectoryWatcher::update() { return pImpl->update(); }

#endif  // MCENGINE_PLATFORM_WASM
