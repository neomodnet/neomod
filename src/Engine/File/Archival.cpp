#include "Archival.h"

#include "BaseEnvironment.h"
#include "File.h"
#include "Logging.h"
#include "UniString.h"
#include "ConVar.h"
#include "Thread.h"
#include "ContainerRanges.h"
#include "Algorithms.h"

#include <archive.h>
#include <archive_entry.h>

#include <cstring>
#include <ctime>

#ifndef _WIN32
#include <sys/stat.h>
#include <utility>
#endif

//------------------------------------------------------------------------------
// Archive::Entry implementation
//------------------------------------------------------------------------------

Archive::Entry::Entry(struct archive* archive, struct archive_entry* entry) {
    if(!entry) {
        // create empty entry
        this->sFilename = "";
        this->iUncompressedSize = 0;
        this->iPermissions = 0;
        this->bIsDirectory = false;
        return;
    }

    // prefer the UTF-8 accessor: with hdrcharset set it decodes legacy names (e.g. Shift-JIS) to UTF-8
    // independent of the current locale; fall back to the locale-charset name if it has no UTF-8 form
    if(const char* utf8_name = archive_entry_pathname_utf8(entry)) {
        this->sFilename = utf8_name;
    } else {
        this->sFilename = archive_entry_pathname(entry);
    }

    this->iUncompressedSize = archive_entry_size(entry);
    this->iPermissions = archive_entry_perm(entry);
    this->bIsDirectory = archive_entry_filetype(entry) == AE_IFDIR;

    // extract data immediately while archive is positioned correctly
    if(!this->bIsDirectory && archive) {
        if(this->iUncompressedSize > 0) {
            this->data.reserve(this->iUncompressedSize);
        }

        const void* buff;
        size_t size;
        la_int64_t offset;

        int result;
        while((result = archive_read_data_block(archive, &buff, &size, &offset)) == ARCHIVE_OK) {
            const u8* bytes = static_cast<const u8*>(buff);
            this->data.insert(this->data.end(), bytes, bytes + size);
        }

        // check for errors during data extraction
        if(result != ARCHIVE_EOF) {
            logIfCV(debug_file, "failed to extract data for '{:s}': {:s}", this->sFilename.c_str(),
                    archive_error_string(archive));
            // clear any partial data on error
            this->data.clear();
        }
    }
}

const std::string& Archive::Entry::getFilename() const { return this->sFilename; }

bool Archive::Entry::isDirectory() const { return this->bIsDirectory; }

bool Archive::Entry::isFile() const { return !this->bIsDirectory; }

const std::vector<u8>& Archive::Entry::getUncompressedData() const { return this->data; }

bool Archive::Entry::extractToFile(std::string_view outputPath) const {
    if(this->bIsDirectory) return false;

    {
        File file(outputPath, File::MODE::WRITE);
        if(!file.canWrite()) {
            logIfCV(debug_file, "failed to create output file {:s}", outputPath);
            return false;
        }

        if(this->data.empty()) {
            logIfCV(debug_file, "Archive WARNING: extracted data for path {:s} is empty.", outputPath);
        }

        if(!file.write(this->data) || !file.commit()) {
            logIfCV(debug_file, "failed to write to file {:s}", outputPath);
            return false;
        }
    }

#ifndef _WIN32
    if(this->iPermissions != 0) {
        chmod(std::string{outputPath}.c_str(), this->iPermissions);
    }
#endif

    return true;
}

//------------------------------------------------------------------------------
// Archive::Reader implementation
//------------------------------------------------------------------------------

Archive::Reader::Reader(const std::string& filePath, std::string_view hdrCharset)
    : archive(nullptr), bValid(false), bIterationStarted(false), sHdrCharset(hdrCharset) {
    initFromFile(filePath);
}

Archive::Reader::Reader(std::span<const u8> data, std::string_view hdrCharset)
    : archive(nullptr), bValid(false), bIterationStarted(false), sHdrCharset(hdrCharset) {
    initFromMemory(data);
}

Archive::Reader::~Reader() { cleanup(); }

void Archive::Reader::initFromFile(const std::string& filePath) {
    this->archive = archive_read_new();
    if(!this->archive) {
        logIfCV(debug_file, "failed to create archive reader");
        return;
    }

    archive_read_support_format_zip(this->archive);

    if(!this->sHdrCharset.empty()) {
        const std::string opt = fmt::format("hdrcharset={:s}", this->sHdrCharset);
        if(archive_read_set_options(this->archive, opt.c_str()) != ARCHIVE_OK)
            logIfCV(debug_file, "hdrcharset={:s} not applied: {:s}", this->sHdrCharset,
                    archive_error_string(this->archive));
    }

    int r = archive_read_open_filename(this->archive, filePath.c_str(), 10240);
    if(r != ARCHIVE_OK) {
        logIfCV(debug_file, "failed to open file {:s}: {:s}", filePath.c_str(), archive_error_string(this->archive));
        cleanup();
        return;
    }

    this->bValid = true;
}

void Archive::Reader::initFromMemory(std::span<const u8> data) {
    if(data.empty()) {
        logIfCV(debug_file, "invalid memory buffer");
        return;
    }

    // copy data to our own buffer to ensure it stays alive
    Mc::ranges::assign(this->vMemoryBuffer, data);

    this->archive = archive_read_new();
    if(!this->archive) {
        logIfCV(debug_file, "failed to create archive reader");
        return;
    }

    archive_read_support_format_zip(this->archive);

    if(!this->sHdrCharset.empty()) {
        const std::string opt = fmt::format("hdrcharset={:s}", this->sHdrCharset);
        if(archive_read_set_options(this->archive, opt.c_str()) != ARCHIVE_OK)
            logIfCV(debug_file, "hdrcharset={:s} not applied: {:s}", this->sHdrCharset,
                    archive_error_string(this->archive));
    }

    int r = archive_read_open_memory(this->archive, this->vMemoryBuffer.data(), this->vMemoryBuffer.size());
    if(r != ARCHIVE_OK) {
        logIfCV(debug_file, "failed to open memory buffer: {:s}", archive_error_string(this->archive));
        cleanup();
        return;
    }

    this->bValid = true;
}

void Archive::Reader::cleanup() {
    if(this->archive) {
        archive_read_free(this->archive);
        this->archive = nullptr;
    }
    this->bValid = false;
    this->bIterationStarted = false;
}

std::vector<Archive::Entry> Archive::Reader::getAllEntries() {
    std::vector<Entry> entries;
    if(!this->bValid) return entries;

    // restart iteration if needed
    if(this->bIterationStarted) {
        cleanup();
        if(!this->vMemoryBuffer.empty()) {
            initFromMemory(this->vMemoryBuffer);
        } else {
            logIfCV(debug_file, "cannot restart iteration on file-based archive");
            return entries;
        }
    }

    struct archive_entry* entry{};
    while(archive_read_next_header(this->archive, &entry) == ARCHIVE_OK) {
        entries.emplace_back(this->archive, entry);
        // skip file data to move to next entry
        archive_read_data_skip(this->archive);
    }

    this->bIterationStarted = true;
    return entries;
}

//------------------------------------------------------------------------------
// Archive::Writer implementation
//------------------------------------------------------------------------------

Archive::Writer::Writer(std::string_view hdrCharset, int compressionLevel)
    : compressionLevel(compressionLevel),
      threads(Mc::clamp<int>(cv::archive_threads.getInt(), 0, McThread::get_logical_cpu_count())),
      sHdrCharset(hdrCharset) {}

std::string Archive::Writer::normalizePath(std::string_view path) {
    std::string ret{path};
    File::normalizeSlashes(ret, '\\', '/');

    // strip leading slash
    if(!ret.empty() && ret.front() == '/') {
        ret.erase(ret.begin());
    }

    // strip trailing slash for files (directories handled separately)
    while(ret.size() > 1 && ret.back() == '/') {
        ret.pop_back();
    }

    return ret;
}

std::string Archive::Writer::extractFilename(std::string_view path) {
    std::string normalized{path};
    File::normalizeSlashes(normalized, '\\', '/');

    // strip trailing slashes
    while(!normalized.empty() && normalized.back() == '/') {
        normalized.pop_back();
    }

    auto pos = normalized.rfind('/');
    if(pos != std::string::npos) {
        return normalized.substr(pos + 1);
    }
    return normalized;
}

bool Archive::Writer::addFile(std::string_view diskPath, std::string_view archivePath) {
    auto type = File::exists(diskPath);
    if(type == File::FILETYPE::FOLDER) {
        logIfCV(debug_file, "addFile called on directory, use addPath for directories: {:s}", diskPath);
        return false;
    }

    File file(diskPath, File::MODE::READ);
    // (an empty file opens with nothing to read, and gets added all the same)
    if(!file.canRead() && (type != File::FILETYPE::FILE || file.getFileSize() != 0)) {
        logIfCV(debug_file, "failed to open file for reading: {:s}", diskPath);
        return false;
    }

    std::vector<u8> data;
    file.readToVector(data);

    std::string finalArchivePath{archivePath};
    if(finalArchivePath.empty()) {
        finalArchivePath = extractFilename(diskPath);
    }

    return addData(finalArchivePath, std::move(data));
}

bool Archive::Writer::addPath(std::string_view diskPath, std::string_view archiveRoot,
                              const Sync::stop_token& stopToken) {
    auto type = File::exists(diskPath);

    if(type == File::FILETYPE::FILE) {
        std::string filename = extractFilename(diskPath);
        std::string archivePath = archiveRoot.empty() ? filename : fmt::format("{}/{}", archiveRoot, filename);
        return addFile(diskPath, archivePath);
    } else if(type == File::FILETYPE::FOLDER) {
        return addDirectoryRecursive(diskPath, archiveRoot, stopToken);
    }

    logIfCV(debug_file, "path does not exist or is not accessible: {:s}", diskPath);
    return false;
}

bool Archive::Writer::addDirectoryRecursive(std::string_view diskDir, std::string_view archiveDir,
                                            const Sync::stop_token& stopToken) {
    if(stopToken.stop_requested()) {
        logIfCV(debug_file, "addDirectoryRecursive interrupted");
        return false;
    }

    // add files in this directory
    std::vector<std::string> files;
    if(!File::getDirectoryEntries(diskDir, File::DirContents::FILES, files)) {
        logIfCV(debug_file, "failed to enumerate files in {:s}", diskDir);
        return false;
    }

    for(const auto& filename : files) {
        if(stopToken.stop_requested()) {
            logIfCV(debug_file, "addDirectoryRecursive interrupted during file enumeration");
            return false;
        }

        std::string diskPath = fmt::format("{}/{}", diskDir, filename);
        std::string archivePath = archiveDir.empty() ? filename : fmt::format("{}/{}", archiveDir, filename);

        if(!addFile(diskPath, archivePath)) {
            logIfCV(debug_file, "failed to add file: {:s}", diskPath);
            return false;
        }
    }

    // recurse into subdirectories
    std::vector<std::string> dirs;
    if(!File::getDirectoryEntries(diskDir, File::DirContents::DIRECTORIES, dirs)) {
        logIfCV(debug_file, "failed to enumerate directories in {:s}", diskDir);
        return false;
    }

    for(const auto& dirname : dirs) {
        std::string subDiskDir = fmt::format("{}/{}", diskDir, dirname);
        std::string subArchiveDir = archiveDir.empty() ? dirname : fmt::format("{}/{}", archiveDir, dirname);

        if(!addDirectoryRecursive(subDiskDir, subArchiveDir, stopToken)) {
            return false;
        }
    }

    return true;
}

bool Archive::Writer::addData(std::string_view archivePath, std::span<const u8> data) {
    if(archivePath.empty()) {
        logIfCV(debug_file, "empty archive path");
        return false;
    }

    std::string normalizedPath = normalizePath(archivePath);
    if(normalizedPath.empty()) {
        logIfCV(debug_file, "path normalized to empty string");
        return false;
    }

    PendingEntry entry;
    entry.archivePath = std::move(normalizedPath);
    Mc::ranges::assign(entry.data, data);
    entry.isDirectory = false;

    this->pendingEntries.push_back(std::move(entry));
    return true;
}

bool Archive::Writer::addData(std::string_view archivePath, std::vector<u8>&& data) {
    if(archivePath.empty()) {
        logIfCV(debug_file, "empty archive path");
        return false;
    }

    std::string normalizedPath = normalizePath(archivePath);
    if(normalizedPath.empty()) {
        logIfCV(debug_file, "path normalized to empty string");
        return false;
    }

    PendingEntry entry;
    entry.archivePath = std::move(normalizedPath);
    entry.data = std::move(data);
    entry.isDirectory = false;

    this->pendingEntries.push_back(std::move(entry));
    return true;
}

bool Archive::Writer::configureArchive(struct archive* a) {
    if(archive_write_set_format_zip(a) != ARCHIVE_OK) {
        logIfCV(debug_file, "failed to set ZIP format: {:s}", archive_error_string(a));
        return false;
    }

    std::string options;

    // apply charset if requested
    if(!this->sHdrCharset.empty()) {
        options += fmt::format("hdrcharset={:s},", this->sHdrCharset);
    }

    if(this->compressionLevel == COMPRESSION_STORE) {
        options += "zip:compression=store,";
    } else if(this->compressionLevel != COMPRESSION_DEFAULT) {
        options +=
            fmt::format("zip:compression=deflate,zip:compression-level={:d},", Mc::clamp(this->compressionLevel, 1, 9));
    }
    if(this->threads != 1) {
        options += fmt::format("zip:threads={:d},", this->threads);
    }

    if(!options.empty()) {
        if(options.ends_with(',')) {
            options.pop_back();
        }
        archive_write_set_options(a, options.c_str());
    }

    return true;
}

int Archive::Writer::writeEntries(struct archive* a, const Sync::stop_token& stopToken) {
    time_t now = std::time(nullptr);
    // libarchive has no native way to asynchronously cancel an operation, so write in chunks
    // so that we have a chance to do so
    constexpr size_t CHUNK_SIZE = 64ULL * 1024;

    for(const auto& pending : this->pendingEntries) {
        if(stopToken.stop_requested()) {
            logIfCV(debug_file, "write interrupted before entry '{:s}'", pending.archivePath.c_str());
            archive_write_fail(a);
            return ARCHIVE_FATAL;
        }

        struct archive_entry* entry = archive_entry_new();
        if(!entry) {
            logIfCV(debug_file, "failed to create archive entry");
            return ARCHIVE_FATAL;
        }

        // (on windows, only a wide name gets converted to the header charset directly, not through the ansi code page)
        if constexpr(Env::cfg(OS::WINDOWS)) {
            archive_entry_copy_pathname_w(entry, UniString::to_wide(pending.archivePath).c_str());
        } else {
            archive_entry_set_pathname_utf8(entry, pending.archivePath.c_str());
        }
        archive_entry_set_mtime(entry, now, 0);

        if(pending.isDirectory) {
            archive_entry_set_filetype(entry, AE_IFDIR);
            archive_entry_set_perm(entry, 0755);
            archive_entry_set_size(entry, 0);
        } else {
            archive_entry_set_filetype(entry, AE_IFREG);
            archive_entry_set_perm(entry, 0644);
            archive_entry_set_size(entry, static_cast<la_int64_t>(pending.data.size()));
        }

        int r = archive_write_header(a, entry);
        if(r != ARCHIVE_OK) {
            logIfCV(debug_file, "failed to write header for '{:s}': {:s}", pending.archivePath.c_str(),
                    archive_error_string(a));
            archive_entry_free(entry);
            return r;
        }

        if(!pending.isDirectory && !pending.data.empty()) {
            const u8* ptr = pending.data.data();
            size_t remaining = pending.data.size();

            while(remaining > 0) {
                if(stopToken.stop_requested()) {
                    logIfCV(debug_file, "write interrupted during '{:s}'", pending.archivePath.c_str());
                    archive_entry_free(entry);
                    archive_write_fail(a);
                    return ARCHIVE_FATAL;
                }

                size_t toWrite = Mc::min(remaining, CHUNK_SIZE);
                la_ssize_t written = archive_write_data(a, ptr, toWrite);
                if(written < 0) {
                    logIfCV(debug_file, "failed to write data for '{:s}': {:s}", pending.archivePath.c_str(),
                            archive_error_string(a));
                    archive_entry_free(entry);
                    return ARCHIVE_FATAL;
                }
                ptr += written;
                remaining -= static_cast<size_t>(written);
            }
        }

        archive_entry_free(entry);
    }

    return ARCHIVE_OK;
}

bool Archive::Writer::writeToFile(std::string outputPath, bool appendExtension, const Sync::stop_token& stopToken) {
    if(this->pendingEntries.empty()) {
        logIfCV(debug_file, "no entries to write");
        return false;
    }

    struct archive* a = archive_write_new();
    if(!a) {
        logIfCV(debug_file, "failed to create archive writer");
        return false;
    }

    if(!configureArchive(a)) {
        archive_write_free(a);
        return false;
    }

    if(appendExtension) {
        outputPath += EXT_SUFFIX;
    }

    int r = archive_write_open_filename(a, outputPath.c_str());
    if(r != ARCHIVE_OK) {
        logIfCV(debug_file, "error opening: {:s}", archive_error_string(a));
        archive_write_free(a);
        return false;
    }

    const int written = writeEntries(a, stopToken);
    bool success = written == ARCHIVE_OK;

    r = archive_write_close(a);
    if(r != ARCHIVE_OK) {
        logIfCV(debug_file, "error closing: {:s}", archive_error_string(a));
        success = false;
    }

    archive_write_free(a);

    // a name the requested charset can't represent: write everything again with UTF-8 names
    if((written == ARCHIVE_WARN || written == ARCHIVE_FAILED) && this->sHdrCharset != "UTF-8") {
        this->sHdrCharset = "UTF-8";
        return writeToFile(std::move(outputPath), false, stopToken);
    }
    return success;
}
