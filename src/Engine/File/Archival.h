#pragma once

#include "noinclude.h"
#include "types.h"
#include "SyncStoptoken.h"
#include "Span.h"

#include <optional>
#include <string>
#include <vector>

struct archive;
struct archive_entry;

class Archive {
   public:
    // archives are always zip
    static constexpr std::string_view EXT_SUFFIX{".zip"};

    static constexpr int COMPRESSION_STORE = 0;
    static constexpr int COMPRESSION_DEFAULT = -1;
    static constexpr int COMPRESSION_MAX = 9;

    class Entry {
       public:
        Entry(struct archive* archive, struct archive_entry* entry);

        [[nodiscard]] const std::string& getFilename() const { return this->sFilename; }
        [[nodiscard]] size_t getUncompressedSize() const { return this->iUncompressedSize; }
        [[nodiscard]] bool isDirectory() const { return this->bIsDirectory; }
        [[nodiscard]] bool isFile() const { return !this->bIsDirectory; }

        [[nodiscard]] const std::vector<u8>& getUncompressedData() const { return this->data; }
        [[nodiscard]] bool extractToFile(std::string_view outputPath) const;

       private:
        std::string sFilename;
        size_t iUncompressedSize;
        unsigned iPermissions;
        bool bIsDirectory;
        std::vector<u8> data;  // store extracted data
    };

    // read all entries from a zip archive on disk or in memory; returns nullopt if the archive couldn't be opened.
    // hdrCharset sets libarchive's assumed charset for non-UTF8-flagged entry names (e.g. "CP932" for Shift-JIS).
    [[nodiscard]] static std::optional<std::vector<Entry>> readEntries(const std::string& filePath,
                                                                       std::string_view hdrCharset = {});
    [[nodiscard]] static std::optional<std::vector<Entry>> readEntries(Mc::span<const u8> data,
                                                                       std::string_view hdrCharset = {});

    class Writer {
        NOCOPY_NOMOVE(Writer)
       public:
        // hdrCharset: the charset entry names are stored in; if one of them can't be represented in it, the whole
        // archive gets written with (flagged) UTF-8 names instead
        explicit Writer(std::string_view hdrCharset = {}, int compressionLevel = COMPRESSION_DEFAULT);
        ~Writer() = default;

        // add a single file from disk; fails if diskPath is a directory
        // if archivePath is empty, uses filename from diskPath
        bool addFile(std::string_view diskPath, std::string_view archivePath = "");

        // add file or directory recursively from disk
        // if diskPath is a file, adds it at archiveRoot/filename
        // if diskPath is a directory, adds all contents recursively under archiveRoot
        bool addPath(std::string_view diskPath, std::string_view archiveRoot = "",
                     const Sync::stop_token& stopToken = {});

        // add file from memory
        bool addData(std::string_view archivePath, Mc::span<const u8> data);
        bool addData(std::string_view archivePath, std::vector<u8>&& data);

        bool writeToFile(std::string outputPath, bool appendExtension = true, const Sync::stop_token& stopToken = {});
        [[nodiscard]] std::vector<u8> writeToMemory(const Sync::stop_token& stopToken = {});

        [[nodiscard]] bool isEmpty() const { return this->pendingEntries.empty(); }
        [[nodiscard]] size_t getEntryCount() const { return this->pendingEntries.size(); }

       private:
        struct PendingEntry {
            std::string archivePath;
            std::vector<u8> data;
        };

        bool configureArchive(struct archive* a);
        // ARCHIVE_OK, or what failed: a header that warns or fails usually has a name the requested charset can't hold
        int writeEntries(struct archive* a, const Sync::stop_token& stopToken);
        bool addDirectoryRecursive(std::string_view diskDir, std::string_view archiveDir,
                                   const Sync::stop_token& stopToken);

        [[nodiscard]] static std::string normalizePath(std::string_view path);
        [[nodiscard]] static std::string extractFilename(std::string_view path);

        std::vector<PendingEntry> pendingEntries;
        int compressionLevel;
        int threads;
        std::string sHdrCharset;  // empty = libarchive default
    };
};
