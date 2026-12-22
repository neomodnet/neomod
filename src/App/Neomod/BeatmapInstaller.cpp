// Copyright (c) 2026, WH, All rights reserved.

#include "BeatmapInstaller.h"

#include "Archival.h"
#include "AsyncPool.h"
#include "BackgroundImageHandler.h"
#include "BeatmapFile.h"
#include "BeatmapInterface.h"
#include "ContainerRanges.h"
#include "Database.h"
#include "DatabaseBeatmap.h"
#include "DiffCalc/BatchDiffCalc.h"
#include "DownloadHandle.h"
#include "Downloader.h"
#include "Engine.h"
#include "Environment.h"
#include "File.h"
#include "FsPath.h"
#include "i18n.h"
#include "Logging.h"
#include "MusicTrack.h"
#include "NotificationOverlay.h"
#include "Osu.h"
#include "OsuConVars.h"
#include "Paths.h"
#include "SongBrowser/SongBrowser.h"
#include "SString.h"
#include "UI.h"
#include "Algorithms.h"
#include "UniquePtr.h"

#include <filesystem>
#include <optional>
#include <utility>
#include <vector>

namespace {  // internal utils
using namespace std::string_view_literals;
namespace fs = std::filesystem;

// what an extraction worker hands back: the maps/ folder the archive went into (empty on failure), that folder's
// diffs, parsed right there, and their difficulty calculation, so the main-thread import only has to match them
// against the db
struct Extracted {
    std::string folder;
    Mc::unique_ptr<DiffContainer> diffs{};
    std::vector<BatchDiffCalc::MapResult> calculated{};
};

Extracted parse_extracted(std::string folder) {
    Extracted out{.folder = std::move(folder)};
    if(out.folder.empty()) return out;

    out.diffs = Database::parseFolderDiffs(Mc::Paths::maps() + "/" + out.folder + "/", false);
    out.calculated.reserve(out.diffs->size());
    for(const auto& diff : *out.diffs) out.calculated.push_back(BatchDiffCalc::calc_map(diff.get()));
    return out;
}

// one queued import. four kinds share the stage machine:
// - download: set_id known up front, dl_handle drives Queued/Downloading; the fetched bytes
//   then use the extract_handle through Extracting like a local import
// - local .osz: osz_path set; only the archive knows its set id (and it may not have one at all)
// - folder: a maps/ folder the directory watcher reported; Extracting only parses it
// - copy: a folder in the osu!stable songs folder (source) copied into the maps/ folder that stands for it; Extracting
//   copies and parses it
struct Entry {
    enum class Kind : u8 { Download, Osz, Folder, Copy };
    Kind kind{Kind::Download};
    u32 uid{0};
    i32 set_id{-1};
    std::string display_name;
    MD5Hash md5{};
    Downloader::DownloadHandle dl_handle;
    std::string osz_path;
    std::string source;                   // for a copy: the osu!stable folder it copies (absolute)
    std::string folder;                   // maps/ folder the archive was extracted into (relative)
    Mc::unique_ptr<DiffContainer> diffs;  // its .osu files, parsed by the extraction worker, consumed by the import
    std::vector<BatchDiffCalc::MapResult> calculated;  // the worker's difficulty calculation for diffs
    Async::Future<Extracted> extract_handle;           // dropping the entry drops a still-queued extraction with it
    MapInstallStage stage{MapInstallStage::Queued};
    f32 progress{0.f};
    bool auto_select{false};
    bool delete_after{false};
    bool changed{false};          // a folder whose content is known to have changed
    fs::file_time_type listed{};  // a folder pass's: the folder's state when its worker was about to list it
    f64 finished_time{0.0};

    [[nodiscard]] bool is_local() const { return this->kind == Kind::Osz; }
};

// whether the db can take a folder now: not while it's mid-(re)build (reconciling then would race the loader thread)
// or a map is being played (an updated/removed selection would unload it)
bool can_import() { return db->isFinished() && !db->isCancelled() && !osu->isInPlayMode(); }

// shared Installing-stage tail: imports the already-extracted (or watched) folder, once can_import()
ReconcileResult import_extracted(Entry& e) {
    // the diffs get what the worker calculated before they're registered: nothing ever sees them without it
    BatchDiffCalc::apply_results(e.calculated);
    e.calculated.clear();

    // the worker's parse stands in for the listing, so the files are matched by content (their mtimes could
    // share a stale record's second). a download stamps its id onto diffs that don't declare one
    return db->reconcileFolder(MapRoot::Neomod, e.folder, Database::ReconcileMode::PerFile,
                               e.is_local() ? -1 : e.set_id, std::move(e.diffs));
}

// toasts + auto-select for a finished import (the song browser has already been synced with r)
void on_done(const ReconcileResult& r, const Entry& e) {
    using enum ReconcileResult::Outcome;
    auto* sb = ui->getSongBrowser();
    auto* toasts = ui->getNotificationOverlay();

    // the set to navigate to: the folder's, or the one that already owns these diffs
    BeatmapSet* set = r.set ? r.set : r.dedup_owner;
    debugLog("Finished installing {} into maps/{}/: {} (+{:d} -{:d})",
             e.is_local() ? e.display_name : fmt::format("beatmapset #{:d}", e.set_id), e.folder, r.outcomeName(),
             r.added, r.removed);

    if(r.outcome != Created && r.outcome != Updated && !Osu::isKioskMode()) {  // nothing the db didn't already have
        toasts->addToast(e.is_local() ? tformat("{} is already installed", e.display_name)
                                      : tformat("Beatmapset #{:d} is already installed", e.set_id),
                         ToastClr::INFO);
    }
    if(!e.is_local() && r.outcome != Unchanged) {
        toasts->addToast(tformat("Downloaded beatmapset #{:d}", e.set_id), ToastClr::SUCCESS);
    }

    // a held selection stays (e.g. a multiplayer room's map, a spectated player's: their screens select those)
    if(e.auto_select && set && !osu->getMusicTrack()->isHeld()) {
        const auto& diffs = set->getDifficulties();
        assert(!diffs.empty());

        // TODO: spaghetti
        // (onDifficultySelected just plays music, i.e. we can call it when we are still in online beatmaps screen)
        // otherwise actually select it
        if(ui->getActiveScreen() == ui->getSongBrowserBase()) {
            sb->selectBeatmapset(set);
        } else {
            sb->onDifficultySelected(diffs[0].get(), false);
        }
    }
}

void fail_entry(Entry& e, f64 now) {
    e.stage = MapInstallStage::Failed;
    e.finished_time = now;
    if(e.kind == Entry::Kind::Copy) {
        ui->getNotificationOverlay()->addToast(tformat("{} couldn't be copied into the neomod library", e.display_name),
                                               ToastClr::ERROR);
    } else if(e.is_local()) {
        ui->getNotificationOverlay()->addToast(tformat("Failed to import {}", e.display_name), ToastClr::ERROR);
    } else {
        ui->getNotificationOverlay()->addToast(tformat("Failed to download beatmapset #{:d} :(", e.set_id),
                                               ToastClr::ERROR);
    }
}

// .osz extraction primitives (shared with Database::importLooseOsz via read_and_extract_osz)

struct OszMeta {
    i32 set_id{-1};
    bool says_set_id{false};  // a BeatmapSetID line (-1 for an unsubmitted map), unlike files older than the key
    std::string artist;
    std::string title;
};

// reads the [Metadata] in one .osu from a set into meta: the artist and title from the first one that has them, the set
// id from the first one that has one. true once there's nothing more to learn
bool read_osu_meta(OszMeta& meta, std::string_view file) {
    using neomod::BeatmapFile;
    using enum BeatmapFile::SectionKind;
    const BeatmapFile parsed{file};
    if(meta.artist.empty() && meta.title.empty()) {
        meta.artist = parsed.getValue(METADATA, "Artist").value_or("");
        meta.title = parsed.getValue(METADATA, "Title").value_or("");
    }
    if(const auto setId = parsed.getValue<i32>(METADATA, "BeatmapSetID")) {
        meta.says_set_id = true;
        if(*setId > 0) {
            meta.set_id = *setId;
            return true;
        }
    }
    return false;
}

// something every filesystem the maps/ folder could end up on accepts
std::string sanitize_folder_name(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for(const char c : name) {
        const bool bad = "\\/:*?\"<>|"sv.contains(c) || static_cast<unsigned char>(c) < 0x20 || c == 0x7f;
        out.push_back(bad ? '_' : c);
    }
    auto trim_ends = [&out] {
        while(!out.empty() && out.front() == ' ') out.erase(0, 1);
        while(!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();  // windows
    };
    trim_ends();
    if(out.size() > 200) {  // cap the length without splitting a utf-8 sequence
        uSz cut = 200;
        while(cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) cut--;
        out.resize(cut);
        trim_ends();
    }
    return out;
}

// the name osu! gives a set, "<setid> Artist - Title" (without the set id for an unsubmitted set, only the set id
// without metadata), legal on any filesystem. "" if nothing usable is known
std::string osu_set_name(i32 set_id, const OszMeta& meta) {
    std::string name;
    if(!meta.artist.empty() || !meta.title.empty()) {
        name = sanitize_folder_name(set_id > 0 ? fmt::format("{} {} - {}", set_id, meta.artist, meta.title)
                                               : fmt::format("{} - {}", meta.artist, meta.title));
    }
    if(name.empty() && set_id > 0) name = fmt::to_string(set_id);
    return name;
}

// where a set lives under maps/: the only place that decides folder names. an installed set (by id) keeps
// its folder, which is how new or updated difficulties end up next to the existing ones; everything else
// gets osu!stable's "<setid> Artist - Title" (a local file's own stem already has that shape if it came
// from the website, and is whatever the user named it otherwise). a stem whose folder already exists but has
// none of the archive's .osu files belongs to another set (e.g. every "download.osz" or "replay.osz"), so the
// set falls back to the osu!stable name instead of merging into it. "" if nothing usable is known
std::string target_folder_name(i32 set_id, std::string_view osz_stem, const OszMeta& meta,
                               const std::vector<Archive::Entry>& entries) {
    if(set_id > 0) {
        if(std::string existing = db->getBeatmapSetFolder(set_id); !existing.empty()) return existing;
    }

    std::string name = sanitize_folder_name(osz_stem);
    if(const std::string dir = fmt::format("{}/{}/", Mc::Paths::maps(), name);
       !name.empty() && env->directoryExists(dir) && Mc::ranges::none_of(entries, [&dir](const Archive::Entry& e) {
           const std::string_view file = e.getFilename();
           return file.size() > 4 && SString::strcase_equal(file.substr(file.size() - 4), ".osu") &&
                  env->fileExists(dir + e.getFilename());
       })) {
        name.clear();
    }
    if(name.empty()) name = osu_set_name(set_id, meta);
    return name;
}

// write already-decompressed archive entries into map_dir, creating parent directories as needed.
// files that can't be written are skipped (validated later when the beatmap is loaded); returns
// false if nothing at all could be written.
bool write_entries_to_dir(const std::vector<Archive::Entry>& entries, std::string_view map_dir) {
    std::string base{map_dir};
    while(base.size() > 1 && (base.back() == '/' || base.back() == '\\')) base.pop_back();

    const bool existed = env->directoryExists(base);
    if(!existed) env->createDirectory(base);

    bool wrote_any = false;
    for(const auto& entry : entries) {
        if(entry.isDirectory()) continue;

        std::string filename = entry.getFilename();
        File::normalizeSlashes(filename, '\\', '/');

        if(filename.find("../") != std::string::npos) continue;  // path traversal guard

        std::string dir_path{base};
        const auto folders = SString::split(filename, '/');
        for(size_t i = 0; i + 1 < folders.size(); i++) {
            dir_path.append("/").append(folders[i]);
            env->createDirectory(dir_path);
        }

        const std::string extract_to = fmt::format("{}/{}", base, filename);
        if(entry.extractToFile(extract_to)) {
            wrote_any = true;
        } else {
            debugLog("Failed to extract file {:s}", filename);
        }
    }

    // if we created the destination just now but then wrote nothing into it, don't leave an empty
    // folder behind
    if(!wrote_any && !existed) {
        // no-op if it doesnt exist
        env->deletePathsRecursive(base);
    }

    return wrote_any;
}

// osu! always stores .osz entry names as Shift-JIS (CP932)
constexpr std::string_view ARCHIVE_CHARSET{"CP932"};

// copies a folder tree (with a trailing separator) into maps/<folder>/, over what's there and the top level .osu files
// last, so that a copy cut short has none or all of them; then parsed like an extraction (no folder on failure). a file
// that can't be copied is left out, as an archive entry that can't be written is
Extracted copy_extracted(const std::string& from, std::string folder) {
    // storyboards nest their assets a few folders deep
    constexpr int MAX_DEPTH{8};
    const std::string to = fmt::format("{}/{}/", Mc::Paths::maps(), folder);
    const bool existed = env->directoryExists(to);
    std::vector<std::pair<std::string, int>> folders{{"", 0}};  // relative ones with a trailing separator, their depth
    std::vector<std::string> maps;
    bool copied = env->directoryExists(from) && env->createDirectory(to);
    for(uSz i = 0; copied && i < folders.size(); i++) {
        const auto [rel_folder, depth] = folders[i];
        std::vector<File::DirEntry> entries;
        File::getDirectoryEntries(from + rel_folder, File::DirContents::ALL, entries, false);
        for(const auto& entry : entries) {
            const std::string rel = rel_folder + entry.name;
            if(entry.type == File::FILETYPE::FOLDER) {
                if(depth < MAX_DEPTH && env->createDirectory(to + rel)) folders.emplace_back(rel + "/", depth + 1);
            } else if(depth == 0 && rel.size() > 4 && SString::strcase_equal(rel.substr(rel.size() - 4), ".osu")) {
                maps.push_back(rel);
            } else {
                (void)File::copy(from + rel, to + rel);
            }
        }
    }
    for(const std::string& rel : maps) copied = copied && File::copy(from + rel, to + rel);
    if(!copied) {
        debugLog("Couldn't copy {} into maps/{}/", from, folder);
        if(!existed) env->deletePathsRecursive(to, MAX_DEPTH + 1);
        return {};
    }
    return parse_extracted(std::move(folder));
}

// maps/<folder> as the directory watcher would see it right now, for telling its events apart from the
// installer's own writes (see enqueue_folder()): the mtime, or a sentinel for a folder that isn't there (an uninstall)
fs::file_time_type folder_state(std::string_view folder) {
    std::error_code ec;
    const auto mtime = fs::last_write_time(Mc::getFsPath(Mc::Paths::maps() + "/" + std::string{folder}), ec);
    return ec ? fs::file_time_type::min() : mtime;
}

}  // namespace

// static helpers

std::string BeatmapInstaller::resolve_and_extract_osz(std::span<const u8> data, std::string_view osz_name,
                                                      i32 set_id_override) {
    debugLog("Reading beatmapset {:s} ({:d} bytes)", osz_name, data.size());

    auto entriesOpt = Archive::readEntries(data, ARCHIVE_CHARSET);
    if(!entriesOpt) {
        debugLog("Failed to open .osz file");
        return {};
    }

    const auto& entries = *entriesOpt;
    if(entries.empty()) {
        debugLog(".osz file is empty!");
        return {};
    }

    // single decompression pass: the entries are already in memory, so read the metadata off the first .osu
    // (and the set id off the first one that declares it) and then write those same buffers to disk
    OszMeta meta;
    for(const auto& entry : entries) {
        if(entry.isDirectory()) continue;
        const std::string_view name = entry.getFilename();
        if(name.size() <= 4 || !SString::strcase_equal(name.substr(name.size() - 4), ".osu")) continue;

        const auto& osu_data = entry.getUncompressedData();
        if(osu_data.empty()) continue;
        if(read_osu_meta(meta, {reinterpret_cast<const char*>(osu_data.data()), osu_data.size()})) break;
    }

    std::string_view stem = osz_name;
    if(stem.size() > 4 && SString::strcase_equal(stem.substr(stem.size() - 4), ".osz")) stem.remove_suffix(4);

    // fallback for files that don't say: the number in the file's name, e.g. "12345 Artist - Title.osz"
    i32 set_id = set_id_override > 0 ? set_id_override : meta.set_id;
    if(set_id <= 0 && !meta.says_set_id) set_id = Database::setIdFromName(stem);

    std::string folder = target_folder_name(set_id, stem, meta, entries);
    if(folder.empty()) {
        debugLog("No usable name for the beatmapset folder of {:s}", osz_name);
        return {};
    }
    if(!write_entries_to_dir(entries, fmt::format("{}/{}/", Mc::Paths::maps(), folder))) return {};
    return folder;
}

std::string BeatmapInstaller::new_folder_name(std::string_view name) {
    const std::string base = sanitize_folder_name(name);
    if(base.empty()) return {};
    std::string folder = base;
    for(u32 n = 2;; n++) {
        if(const std::string path = fmt::format("{}/{}", Mc::Paths::maps(), folder);
           !env->directoryExists(path) && !env->fileExists(path)) {
            return folder;
        }
        folder = fmt::format("{} ({})", base, n);
    }
}

std::string BeatmapInstaller::set_name(std::string_view folder_path) {
    while(folder_path.ends_with('/') || folder_path.ends_with('\\')) folder_path.remove_suffix(1);
    const std::string dir = fmt::format("{}/", folder_path);
    OszMeta meta;
    for(const auto& file : Environment::getFilesInFolder(dir)) {
        if(file.size() <= 4 || !SString::strcase_equal(file.substr(file.size() - 4), ".osu")) continue;
        File osu(dir + file);
        if(osu.canRead() && read_osu_meta(meta, osu.readToString())) break;
    }
    i32 set_id = meta.set_id;
    if(set_id <= 0 && !meta.says_set_id) {
        set_id = Database::setIdFromName(Environment::getFileNameFromFilePath(folder_path));
    }
    return osu_set_name(set_id, meta);
}

std::string BeatmapInstaller::read_and_extract_osz(std::string_view path) {
    Mc::unique_ptr<u8[]> osz_data;
    uSz filesize = 0;
    {
        File osz(path);
        filesize = osz.getFileSize();
        if(!osz.canRead() || !filesize) return {};
        osz_data = osz.takeFileBuffer();
        if(!osz_data.get()) return {};
    }
    return resolve_and_extract_osz({osz_data.get(), filesize}, Environment::getFileNameFromFilePath(path));
}

// public methods implementation below

struct BeatmapInstaller::BMInstallerImpl final {
    std::vector<Entry> entries;  // typically <= 5 entries, so linear scans throughout
    // maps/ folders as the last import or uninstall left them, so the directory watcher's event for that write
    // can be told from a later change (see enqueue_folder())
    Hash::unstable_stringmap<fs::file_time_type> settled;
    u32 next_uid{1};
};

BeatmapInstaller::BeatmapInstaller() : m() {}
BeatmapInstaller::~BeatmapInstaller() = default;

void BeatmapInstaller::enqueue(i32 set_id, bool auto_select, std::string_view display_name, const MD5Hash& md5) {
    if(set_id <= 0) return;

    // de-dupe against other downloads only: a local import that resolved to the same set coexists
    // harmlessly (import_extracted/addBeatmapSet are idempotent, the second one just finds a duplicate).
    for(Entry& e : m->entries) {
        if(e.is_local() || e.set_id != set_id) continue;

        // already tracked: OR in the auto_select intent so re-clicking before completion still navigates on Done
        if(auto_select) e.auto_select = true;

        // upgrade an empty name with whatever the new caller has (don't clobber an existing name)
        if(e.display_name.empty() && !display_name.empty()) e.display_name.assign(display_name);
        if(e.md5.empty()) e.md5 = md5;

        // if a previous attempt failed, allow retry
        if(e.stage == MapInstallStage::Failed) {
            e.dl_handle.reset();
            e.progress = 0.f;
            e.finished_time = 0.0;
            e.stage = MapInstallStage::Queued;
        }
        return;
    }

    Entry e;
    e.uid = m->next_uid++;
    e.set_id = set_id;
    e.auto_select = auto_select;
    if(!display_name.empty()) e.display_name.assign(display_name);
    e.md5 = md5;
    m->entries.push_back(std::move(e));
}

void BeatmapInstaller::enqueue_local(std::string osz_path, bool auto_select, bool delete_after) {
    if(osz_path.empty()) return;

    // de-dupe by path so the same file scanned/dropped twice doesn't import twice; a later request
    // to navigate to it still takes effect once it lands.
    bool any_local = false;
    for(Entry& existing : m->entries) {
        if(!existing.is_local()) continue;
        any_local = true;
        if(existing.osz_path == osz_path) {
            if(auto_select) existing.auto_select = true;
            return;
        }
    }

    Entry e;
    e.kind = Entry::Kind::Osz;
    e.uid = m->next_uid++;
    e.osz_path = std::move(osz_path);
    e.display_name = Environment::getFileNameFromFilePath(e.osz_path);
    e.delete_after = delete_after;

    // auto-select first enqueued map if we get > 1 at a time
    // NOTE: this logic will work "incorrectly" if we ever try to enqueue a local beatmap to import with auto_select is false
    // and the queue already has non-auto_select local entries in it,
    // but that currently never happens, and this is simpler than re-scanning it or adding more bookkeeping
    e.auto_select = auto_select && !any_local;

    m->entries.push_back(std::move(e));
}

void BeatmapInstaller::enqueue_folder(std::string folder, bool changed) {
    // a queued pass lists the folder only once it runs, so one is enough; a change after a pass has started gets
    // another one after it
    if(auto it = Mc::ranges::find_if(m->entries,
                                     [&folder](const Entry& e) {
                                         return e.kind == Entry::Kind::Folder && e.stage == MapInstallStage::Queued &&
                                                e.folder == folder;
                                     });
       it != m->entries.end()) {
        it->changed |= changed;
        return;
    }

    Entry e;
    e.kind = Entry::Kind::Folder;
    e.uid = m->next_uid++;
    e.folder = std::move(folder);
    e.changed = changed;
    m->entries.push_back(std::move(e));
}

std::string BeatmapInstaller::enqueue_copy(std::string_view peppy_folder) {
    using enum MapRoot;
    std::string folder = Database::standIn({.root = Peppy, .folder = std::string{peppy_folder}}).folder;
    if(folder.empty()) return {};
    // a stand-in with a set is already the folder for it: copying it again would undo what was changed in it
    if(db->isStoodIn(peppy_folder)) return folder;
    // one folder copy at a time
    if(Mc::ranges::none_of(m->entries, [&folder](const Entry& e) {
           return e.kind == Entry::Kind::Copy && e.folder == folder && e.stage != MapInstallStage::Failed;
       })) {
        Entry e;
        e.kind = Entry::Kind::Copy;
        e.uid = m->next_uid++;
        e.source = db->pathOf({.root = Peppy, .folder = std::string{peppy_folder}});
        e.display_name = peppy_folder;
        e.folder = folder;
        m->entries.push_back(std::move(e));
    }
    return folder;
}

bool BeatmapInstaller::is_writing(std::string_view folder) const {
    using enum MapInstallStage;
    return Mc::ranges::any_of(m->entries, [folder](const Entry& e) {
        return e.folder == folder && (e.stage == Queued || e.stage == Extracting || e.stage == Installing);
    });
}

void BeatmapInstaller::cancel(i32 set_id) {
    for(auto it = m->entries.begin(); it != m->entries.end(); ++it) {
        if(it->is_local() || it->set_id != set_id) continue;
        // abort the in-flight transfer (if any), then drop the entry
        Downloader::abort_download(it->dl_handle);
        m->entries.erase(it);
        return;
    }
}

void BeatmapInstaller::cancel_entry(u32 uid) {
    for(auto it = m->entries.begin(); it != m->entries.end(); ++it) {
        if(it->uid != uid) continue;
        // aborts the transfer (if still downloading); a still-queued extraction is dropped with the entry, a
        // running one finishes and leaves its folder for the next db rescan to pick up (same as quitting
        // mid-extract), and a local source .osz stays put for a later import pass
        Downloader::abort_download(it->dl_handle);
        m->entries.erase(it);
        return;
    }
}

BeatmapInstaller::State BeatmapInstaller::get_state(i32 set_id) const {
    if(set_id <= 0) return {};
    for(const Entry& e : m->entries) {
        if(e.set_id == set_id) return {e.stage, e.progress};
    }
    return {};
}

void BeatmapInstaller::snapshot(std::vector<BeatmapInstaller::EntryView>& out) const {
    out.clear();
    out.reserve(m->entries.size());
    for(const Entry& e : m->entries) {
        if(e.kind == Entry::Kind::Folder || e.kind == Entry::Kind::Copy) continue;
        out.push_back({.uid = e.uid,
                       .set_id = e.set_id,
                       .stage = e.stage,
                       .progress = e.progress,
                       .display_name = e.display_name});
    }
}

std::vector<BeatmapInstaller::EntryView> BeatmapInstaller::snapshot() const {
    std::vector<EntryView> out;
    snapshot(out);
    return out;
}

void BeatmapInstaller::uninstall(const DatabaseBeatmap* map, bool whole_set) {
    const BeatmapSet* set = map->getParentSet() ? map->getParentSet() : map;
    // the song browser greys the menu items out for osu!stable sets, and nothing here touches that folder either
    if(set->type != DatabaseBeatmap::BeatmapType::NEOMOD_BEATMAPSET) return;
    if(!can_import()) return;

    // maps/ sets live directly under the maps dir, the only place this ever deletes from
    const std::string maps_prefix = Mc::Paths::maps() + "/";
    std::string_view rel_view = set->getFolder();
    if(!rel_view.starts_with(maps_prefix)) return;
    rel_view.remove_prefix(maps_prefix.size());
    while(rel_view.ends_with('/')) rel_view.remove_suffix(1);
    if(rel_view.empty() || rel_view.contains('/')) return;
    const std::string rel{rel_view};

    // the last difficulty takes the folder with it (as in osu!stable; a folder of nothing but audio and
    // backgrounds would only be litter)
    whole_set = whole_set || map == set || set->getDifficulties().size() <= 1;
    const std::string name =
        whole_set ? fmt::format("{} - {}", set->getArtist(), set->getTitle())
                  : fmt::format("{} - {} [{}]", map->getArtist(), map->getTitle(), map->getDifficultyName());
    const std::string path = whole_set ? Mc::Paths::maps() + "/" + rel : std::string{map->getFilePath()};

    // the preview music streams from the folder, and an open file can't be deleted on windows
    auto* iface = osu->getMapInterface();
    if(whole_set && iface->getBeatmap() && (iface->getBeatmap() == set || iface->getBeatmap()->getParentSet() == set)) {
        osu->getMusicTrack()->unload();
    }

    if(whole_set) {
        env->deletePathsRecursive(path, 8);  // storyboards nest their assets a few folders deep
    } else {
        env->deleteFile(path);
    }
    const bool gone = whole_set ? !env->directoryExists(path) : !env->fileExists(path);

    // the db and the carousel follow whatever is left on disk
    if(const auto r = this->register_folder(rel)) {
        debugLog("Uninstalled {} from maps/{}/: {} (-{:d})", name, rel, r->outcomeName(), r->removed);
    }
    ui->getNotificationOverlay()->addToast(gone ? tformat("Deleted {}", name) : tformat("Couldn't delete {}", name),
                                           gone ? ToastClr::SUCCESS : ToastClr::ERROR);
}

std::optional<ReconcileResult> BeatmapInstaller::register_folder(const std::string& folder, bool reread) {
    if(!can_import()) return std::nullopt;
    auto r = db->reconcileFolder(
        MapRoot::Neomod, folder, Database::ReconcileMode::PerFile, -1,
        reread ? Database::parseFolderDiffs(Mc::Paths::maps() + "/" + folder + "/", false) : nullptr);
    ui->getSongBrowser()->applyReconcile(r);
    osu->getBackgroundImageHandler()->forgetFolder(Mc::Paths::maps() + "/" + folder + "/");
    m->settled[folder] = folder_state(folder);
    return r;
}

bool BeatmapInstaller::has_pending() const {
    using enum MapInstallStage;
    for(const Entry& e : m->entries) {
        if(e.stage != Done && e.stage != Failed && e.stage != None) return true;
    }
    return false;
}

void BeatmapInstaller::update() {
    if(m->entries.empty()) return;

    const f64 now = engine->getTime();

    // extraction is bounded: a bulk drop (or a burst of downloads) would otherwise fill the pool's bg queue
    // ahead of everything else submitted to it
    const size_t max_extracting = Mc::clamp<size_t>(Async::get_thread_count(), 2, 16);
    size_t extracting = 0;
    for(const Entry& e : m->entries) extracting += e.stage == MapInstallStage::Extracting;

    for(auto it = m->entries.begin(); it != m->entries.end();) {
        Entry& e = *it;
        bool severed = false;

        switch(e.stage) {
            using enum MapInstallStage;
            case Queued:
                if(e.kind == Entry::Kind::Folder) {
                    // the folder may be one an import is writing (an extraction's folder isn't known until it's done)
                    // or registering, or one an earlier pass is still on, so it waits for those. one that's exactly
                    // as the last import, uninstall or pass left it was that write, or a change that pass saw: the
                    // watcher reported what the installer did already
                    if(!db->isFinished() || db->isCancelled() || extracting >= max_extracting ||
                       Mc::ranges::any_of(m->entries, [&e](const Entry& o) {
                           return (o.stage == Extracting && o.folder.empty()) ||
                                  ((o.stage == Extracting || o.stage == Installing) && o.folder == e.folder);
                       })) {
                        break;
                    }
                    if(auto settled = m->settled.find(e.folder); settled != m->settled.end()) {
                        const bool untouched = !e.changed && folder_state(e.folder) == settled->second;
                        m->settled.erase(settled);  // whatever happens to the folder next is a change to what it left
                        if(untouched) {
                            logIfCV(debug_db, "[DirectoryWatcher] maps/{}: the installer's own write", e.folder);
                            e.stage = Done;
                            break;
                        }
                    }
                    // (read before the worker lists it, so a change racing the listing is a change to what it left)
                    e.listed = folder_state(e.folder);
                    e.extract_handle =
                        Async::submit([folder = e.folder]() { return parse_extracted(folder); }, Lane::Background);
                    e.stage = Extracting;
                    extracting++;
                    break;
                }
                if(e.kind == Entry::Kind::Copy) {
                    // into a folder that nothing else is writing or registering
                    if(!db->isFinished() || db->isCancelled() || extracting >= max_extracting ||
                       Mc::ranges::any_of(m->entries, [&e](const Entry& o) {
                           return (o.stage == Extracting || o.stage == Installing) && o.folder == e.folder;
                       })) {
                        break;
                    }
                    e.extract_handle =
                        Async::submit([from = e.source, folder = e.folder]() { return copy_extracted(from, folder); },
                                      Lane::Background);
                    e.stage = Extracting;
                    extracting++;
                    break;
                }
                if(e.is_local()) {
                    // read + decompress + extract on a worker so the main thread never blocks on it.
                    // the target folder depends on what the db knows, so wait until it's loaded
                    if(!db->isFinished() || db->isCancelled() || extracting >= max_extracting) break;
                    e.extract_handle =
                        Async::submit([path = e.osz_path]() { return parse_extracted(read_and_extract_osz(path)); },
                                      Lane::Background);
                    e.stage = Extracting;
                    extracting++;
                    break;
                }
                // a download always transfers: if the db has the set, the enqueuer wants bytes it doesn't have
                // (an updated version), which then land in the set's existing folder
                [[fallthrough]];
            case Downloading: {
                // download_beatmapset lazily creates the handle on first call (when e.dl_handle is null),
                // then on each subsequent call polls completion.
                const bool ready = Downloader::download_beatmapset(static_cast<u32>(e.set_id), e.dl_handle, e.md5);
                if(ready) {
                    // the target folder depends on what the db knows, so hold the bytes until it's loaded
                    // (and until an extraction slot is free)
                    if(!db->isFinished() || db->isCancelled() || extracting >= max_extracting) {
                        e.progress = 1.f;
                        e.stage = Downloading;
                        break;
                    }
                    // bytes arrived: from here on a download is just a local import whose .osz is
                    // already in memory. decompress on a worker, into the folder of the id we know.
                    e.extract_handle = Async::submit(
                        [data = e.dl_handle.take_data(), set_id = e.set_id]() {
                            return parse_extracted(resolve_and_extract_osz(data, "", set_id));
                        },
                        Lane::Background);
                    e.dl_handle.reset();
                    e.progress = 1.f;
                    e.stage = Extracting;
                    extracting++;
                } else if(e.dl_handle.failed()) {
                    fail_entry(e, now);
                } else if(e.dl_handle.cancelled()) {
                    // transfer aborted externally (Downloader::abort_downloads() on bancho disconnect):
                    // it will never complete or fail, so drop the entry silently.
                    severed = true;
                } else {
                    e.progress = e.dl_handle.progress();
                    e.stage = Downloading;
                }
                break;
            }

            case Extracting: {
                if(!e.extract_handle.is_ready()) break;
                extracting--;
                if(Extracted x = e.extract_handle.get(); x.folder.empty()) {
                    fail_entry(e, now);
                } else {
                    e.folder = std::move(x.folder);
                    e.diffs = std::move(x.diffs);
                    e.calculated = std::move(x.calculated);
                    e.stage = Installing;
                }
                break;
            }

            case Installing: {
                if(!can_import()) break;  // retry next tick
                // a folder that changed since the worker listed it (register_folder() wrote into it, say) is listed
                // again: its parse would undo what changed
                if(e.kind == Entry::Kind::Folder && folder_state(e.folder) != e.listed) {
                    e.diffs.reset();
                    e.calculated.clear();
                    e.stage = Queued;
                    break;
                }
                const ReconcileResult r = import_extracted(e);

                // the carousel follows the db whatever the outcome (an archive can overwrite an installed set's
                // files with nothing loadable, which removes the set), and backgrounds are read again (an image
                // replaced under its name changes nothing the db sees)
                ui->getSongBrowser()->applyReconcile(r);
                osu->getBackgroundImageHandler()->forgetFolder(Mc::Paths::maps() + "/" + e.folder + "/");
                if(e.kind == Entry::Kind::Folder) {
                    // (whatever was done to the folder outside of the game: no toasts for that)
                    if(r.outcome != ReconcileResult::Outcome::Unchanged &&
                       r.outcome != ReconcileResult::Outcome::Failed) {
                        logRaw("[{}] maps/{}: {} (+{} -{})", e.changed ? "BeatmapInstaller" : "DirectoryWatcher",
                               e.folder, r.outcomeName(), r.added, r.removed);
                    }
                    m->settled[e.folder] = e.listed;
                    e.stage = Done;
                    e.finished_time = now;
                } else if(!r.set && (!r.dedup_owner || e.kind == Entry::Kind::Copy)) {
                    fail_entry(e, now);
                } else {
                    e.stage = Done;
                    e.finished_time = now;
                    if(e.is_local() && e.delete_after) env->deleteFile(e.osz_path);
                    m->settled[e.folder] = folder_state(e.folder);
                    // a copy is for whoever asked for it to follow: no toasts, nothing selected
                    if(e.kind == Entry::Kind::Copy) {
                        debugLog("Copied {} into maps/{}/: {} (+{:d} -{:d})", e.display_name, e.folder, r.outcomeName(),
                                 r.added, r.removed);
                    } else {
                        on_done(r, e);
                    }
                }
                break;
            }

            case Done:
            case Failed:
            case None:
                break;
        }

        // housekeeping: drop Done entries (db is now authoritative; listings query db->getBeatmapSet directly)
        // and severed downloads, and expire Failed entries after a TTL so retries are possible without manual reset.
        if(severed || (e.stage == MapInstallStage::Done) ||
           (e.stage == MapInstallStage::Failed && (now - e.finished_time) > FAILED_ENTRY_TTL_S)) {
            it = m->entries.erase(it);
        } else {
            ++it;
        }
    }
}
