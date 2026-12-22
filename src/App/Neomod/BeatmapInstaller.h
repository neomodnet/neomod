// Copyright (c) 2026, WH, All rights reserved.
#pragma once

#include "noinclude.h"

#include "types.h"
#include "StaticPImpl.h"
#include "MD5Hash.h"
#include "Span.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

class DatabaseBeatmap;
using BeatmapSet = DatabaseBeatmap;
struct ReconcileResult;

enum class MapInstallStage : u8 {
    None = (1 << 0),
    Queued = (1 << 1),
    Downloading = (1 << 2),
    Installing = (1 << 3),
    Done = (1 << 4),
    Failed = (1 << 5),
    Extracting = (1 << 6),  // decompress the .osz on a worker before Installing
};
MAKE_FLAG_ENUM(MapInstallStage)

// drives beatmapset import (downloaded sets, local .osz files and the maps/ folders the directory watcher reports)
// as a single async unit, decoupled from any UI element: parsing and difficulty calculation happen on a worker, so a
// set is complete once it's in the db. ticked from Osu::update().
class BeatmapInstaller final {
    NOCOPY_NOMOVE(BeatmapInstaller)
   public:
    BeatmapInstaller();
    ~BeatmapInstaller();

    ////////////
    // Utils: //
    ////////////

    // extract a .osz already in memory into maps/<folder>/ and return that folder name (relative to maps/,
    // "" on failure). the folder is the one of the already-installed set with the same id (which is how new
    // or updated difficulties end up next to the existing ones), else a new osu!stable-style
    // "<setid> Artist - Title" (the .osz stem for local files). a set id isn't required: it comes from
    // set_id_override (downloads), else the archive's .osu files, else (when they don't say) the number osz_name
    // starts with (Database::setIdFromName).
    static std::string resolve_and_extract_osz(Mc::span<const u8> data, std::string_view osz_name,
                                               i32 set_id_override = -1);

    // same as resolve_and_extract_osz but reading from a path on disk instead of directly from memory
    static std::string read_and_extract_osz(std::string_view path);

    // a folder name for a new set under maps/ made from `name`: legal on any filesystem (as import folders are) and not
    // taken (" (2)", " (3)", ... appended). "" if nothing usable is left of it
    static std::string new_folder_name(std::string_view name);

    // the name osu! gives the set in a folder (absolute path), "<setid> Artist - Title", made like the folder name for
    // a new set on import: from the .osu files there, with the set id from the folder name when none of them says one.
    // "" if they don't say enough
    static std::string set_name(std::string_view folder_path);

    // how long to keep Failed entries around so listings can render the red state
    static constexpr f64 FAILED_ENTRY_TTL_S = 60.0;

    ////////////

    struct State {
        MapInstallStage stage{MapInstallStage::None};
        f32 progress{0.f};  // 0..1, only meaningful while Downloading
    };

    // snapshot row used by the global install overlay (and any future consumers).
    // Done entries are erased immediately, so they don't appear; Failed entries linger
    // for FAILED_ENTRY_TTL_S so listings can render the red state.
    struct EntryView {
        u32 uid{0};  // stable per-entry identity (set_id is -1 for unresolved local imports)
        i32 set_id{-1};
        MapInstallStage stage{MapInstallStage::None};
        f32 progress{0.f};
        std::string display_name;  // filename for local imports; empty if caller didn't supply one
    };

    // main thread; tick from Osu::update()
    void update();

    // idempotent. if the set is already tracked as a download, only the auto_select bit is OR'd in
    // and display_name and md5 are filled iff currently empty (so a later caller with a name
    // upgrades an entry queued earlier without one).
    void enqueue(i32 set_id, bool auto_select, std::string_view display_name = {}, const MD5Hash& md5 = {});

    // import a local .osz file (drag-drop, file association, maps/ watcher). the set id is unknown
    // until the archive is cracked open on a worker thread. delete_after removes the source file once
    // imported (used for the maps/ drop-zone, never for files the user passed in by path).
    // NOTE: auto_select has some quirks you might want to read about if you set it to false (see enqueue_local function body)
    void enqueue_local(std::string osz_path, bool auto_select, bool delete_after);

    // aborts the in-flight transfer (if any) and drops the entry. downloads only; screens
    // key their cancel requests by set id.
    void cancel(i32 set_id);

    // like cancel(), but by entry identity (install overlay X button), so it also reaches local
    // imports and not-yet-resolved entries.
    void cancel_entry(u32 uid);

    [[nodiscard]] State get_state(i32 set_id) const;

    // copy of all current downloads and .osz imports (typically <= 5), one row each.
    void snapshot(std::vector<EntryView>& out) const;  // "out" is immediately cleared
    [[nodiscard]] std::vector<EntryView> snapshot() const;

    // true while any entry is still working toward an import (not yet Done/Failed). callers poll this
    // to tell "still installing, keep waiting" apart from "nothing left that could land in the db".
    [[nodiscard]] bool has_pending() const;
    // deletes a maps/ set's folder from disk (or just one difficulty's .osu file; the folder anyway when that
    // was the set's last one) and syncs the db and the carousel with it right away, like a manual deletion
    // followed by an F5 of that folder. osu!stable sets are never touched. main thread, outside of gameplay
    void uninstall(const DatabaseBeatmap* map, bool whole_set);

    // a maps/ set folder the directory watcher saw change (added, edited or removed): synced with the db and the
    // carousel like an import, once no import is writing or registering it. a folder that's exactly as the last
    // import or uninstall left it (a deleted one included) was that write, which leaves nothing to do, unless the
    // caller knows that its content changed (a file rewritten in place doesn't move the folder's mtime)
    void enqueue_folder(std::string folder, bool changed = false);
    // the same right away, for files written into a maps/ set folder that have to be in the db before anything else
    // happens: synced on the main thread now (its new diffs get their stars from the batch afterwards), and the
    // directory watcher's event for the write ends there. nothing outside of the song browser's reach (the db loading,
    // gameplay). reread: every file is read again and matched by content, for a file the caller rewrote (a rewrite
    // within the second its record was read in keeps the mtime that tells the others apart)
    std::optional<ReconcileResult> register_folder(const std::string& folder, bool reread = false);
    // copies a folder in the osu!stable songs folder (relative to it) into the maps/ folder that stands for it there
    // (Database::standIn) on a worker, over what's there, then syncs that like an import, which lists it in place of
    // the osu!stable set; nothing when that one has a set already. returns that maps/ folder ("" if there's none)
    std::string enqueue_copy(std::string_view peppy_folder);
    // true while an entry is still writing into or registering this maps/ folder
    [[nodiscard]] bool is_writing(std::string_view folder) const;

   private:
    struct BMInstallerImpl;
    StaticPImpl<BMInstallerImpl, 104> m;
};
