// Copyright (c) 2016, PG, All rights reserved.
#include "UpdateHandler.h"

#include "Accounts.h"
#include "Archival.h"
#include "BanchoNetworking.h"
#include "Bancho.h"
#include "OsuConVars.h"
#include "Parsing.h"
#include "crypto.h"
#include "Engine.h"
#include "File.h"
#include "ContainerRanges.h"
#include "NetworkHandler.h"
#include "SString.h"
#include "UI.h"
#include "OptionsOverlay.h"
#include "NotificationOverlay.h"
#include "i18n.h"
#include "Logging.h"
#include "Environment.h"
#include "Paths.h"
#include "MakeDelegateWrapper.h"
#include "FsPath.h"

#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <sys/types.h>
#endif

using enum UpdateHandler::STATUS;

namespace {

struct ManifestEntry {
    enum class KIND : u8 { FILE, EXEC, LINK };
    KIND kind;
    std::string hash;  // sha256 in hex, or the link target
    std::string path;
};
using KIND = ManifestEntry::KIND;

// update.manifest contains one "<kind>\t<sha256 or link target>\t<path>" line per file.
// kind is file, exec or link, and paths are relative to the install directory.
std::vector<ManifestEntry> parseManifest(std::string_view text) {
    std::vector<ManifestEntry> entries;
    for(const auto line : SString::split_newlines(text)) {
        const auto fields = SString::split(line, '\t');
        if(fields.size() != 3) continue;

        // nothing outside the install directory
        const bool unsafe = Mc::ranges::any_of(std::array{fields[1], fields[2]}, [](std::string_view s) {
            return s.empty() || s.starts_with('/') || s.contains("..") || s.contains(':') || s.contains('\\');
        });
        if(unsafe) continue;

        KIND kind;
        if(fields[0] == "file"sv) {
            kind = KIND::FILE;
        } else if(fields[0] == "exec"sv) {
            kind = KIND::EXEC;
        } else if(fields[0] == "link"sv) {
            kind = KIND::LINK;
        } else {
            continue;
        }
        entries.push_back({.kind = kind, .hash = std::string{fields[1]}, .path = std::string{fields[2]}});
    }
    return entries;
}

std::string sha256FileHex(const std::string &path) {
    const auto hash = crypto::hash::sha256_file(path);
    return hash ? crypto::conv::encodehex(*hash) : std::string{};
}

bool writeFile(const std::string &path, std::span<const u8> data) {
    File file(path, File::MODE::WRITE);
    return file.canWrite() && file.write(data) && file.commit();
}

// Runs in the background, and returns the update manifest. It is empty when the zip was downloaded.
// With a manifest, only the files that differ from the installed ones are downloaded, as blobs named by their hash.
// Every update also has a zip with every file. It is downloaded when there is no manifest, or when anything goes wrong
// with the blobs.
std::optional<std::string> downloadUpdate(const std::string &baseUrl, const std::string &zipHash,
                                          const std::string &manifestHash, const Mc::Net::RequestOptions &options) {
    // the hash also differs when the file was replaced since the version check
    const auto fetch = [&](const std::string &url, std::string_view hash) -> std::optional<std::vector<u8>> {
        debugLog("UpdateHandler: Downloading {:s}", url);
        auto response = networkHandler->httpRequestSynchronous(url, options);
        if(!response.success ||
           (!hash.empty() && crypto::conv::encodehex(crypto::hash::sha256(response.body)) != hash)) {
            debugLog("UpdateHandler ERROR: Failed to download {:s}", url);
            return std::nullopt;
        }
        return std::move(response.body);
    };

    if(!manifestHash.empty()) {
        std::string manifest;
        if(const auto data = fetch(baseUrl + ".manifest", manifestHash)) manifest.assign(data->begin(), data->end());
        const auto entries = parseManifest(manifest);
        bool downloaded = !entries.empty();

        const std::string staging = Mc::Paths::cache() + "/update/";
        Environment::createDirectory(staging);
        for(const auto &entry : entries) {
            if(!downloaded) break;
            if(options.cancel_token.stop_requested()) return std::nullopt;

            if(entry.kind == KIND::LINK || sha256FileHex(entry.path) == entry.hash) continue;

            // already staged by an unfinished download, or for another file with the same content
            if(sha256FileHex(staging + entry.hash) == entry.hash) continue;
            const auto blob =
                fetch(fmt::format("https://" NEOMOD_DOMAIN "/update/blobs/{:s}.bin", entry.hash), entry.hash);
            downloaded = blob && writeFile(staging + entry.hash, *blob);
        }
        if(downloaded) {
            debugLog("UpdateHandler: Update finished successfully.");
            return manifest;
        }
    }

    const std::string zipPath = Mc::Paths::cache() + "/update.zip";
    if(!zipHash.empty() && sha256FileHex(zipPath) == zipHash) {
        debugLog("UpdateHandler: Update already downloaded (hash = {})", zipHash);
        return std::string{};
    }
    const auto zip = fetch(fmt::format("{:s}.zip?hash={:s}", baseUrl, zipHash), zipHash);
    if(!zip || !writeFile(zipPath, *zip)) return std::nullopt;

    debugLog("UpdateHandler: Update finished successfully.");
    return std::string{};
}

struct CheckResult {
    UpdateHandler::STATUS status;
    std::string manifest{};  // empty when the zip was downloaded
    bool supporterOnly{false};
};

// Runs in the background. It checks for a newer version, then downloads it.
CheckResult checkAndDownload(bool bleedingedge, bool force_update, const Mc::Net::RequestOptions &options,
                             std::atomic<UpdateHandler::STATUS> &status) {
    std::string versionUrl = "https://" NEOMOD_DOMAIN;
    if(bleedingedge) {
        versionUrl.append("/bleedingedge/" OS_NAME ".txt");
    } else {
        versionUrl.append("/update/" OS_NAME "/latest-version.txt");
    }

    debugLog("UpdateHandler: Checking for a newer version from {}", versionUrl);

    Mc::Net::RequestOptions versionOptions = options;
    versionOptions.timeout = 10;
    const auto response = networkHandler->httpRequestSynchronous(versionUrl, std::move(versionOptions));
    if(bleedingedge && response.response_code == 403) {
        debugLog("UpdateHandler: Bleeding edge updates are a supporter perk");
        return {STATUS_IDLE, {}, true};
    }

    // the version, build timestamp, zip hash and manifest hash.
    std::vector<std::string_view> lines = SString::split_newlines(response.text());
    lines.resize(4);
    const f32 latest_version = Parsing::strto<f32>(lines[0]);
    const u64 latest_build_tms = Parsing::strto<u64>(lines[1]);
    if(!response.success || (latest_version == 0.f && latest_build_tms == 0)) {
        // Avoid setting STATUS_ERROR, since we don't want a big red button to show up for offline players
        // We DO want it to show up if the update check was requested manually.
        debugLog("UpdateHandler ERROR: Failed to check for updates :/");
        return {force_update ? STATUS_ERROR : STATUS_IDLE};
    }

    u64 current_build_tms = cv::build_timestamp.getVal<u64>();
    bool should_update =
        force_update || (cv::version.getFloat() < latest_version) || (current_build_tms < latest_build_tms);
    if(!should_update) {
        // We're already up to date
        debugLog("UpdateHandler: We're already up to date (current v{:.2f} ({:d}), latest v{:.2f} ({:d}))",
                 cv::version.getFloat(), current_build_tms, latest_version, latest_build_tms);
        return {STATUS_IDLE};
    }

    if constexpr(Env::cfg(OS::MAC)) {
        // the app bundle is sealed by its code signature, so the in-place file replacement in installUpdate()
        // can't work there (replacing the whole bundle is TODO); the main menu button opens the download page instead
        debugLog("UpdateHandler: v{:.2f} ({:d}) is available, get it from https://" NEOMOD_DOMAIN, latest_version,
                 latest_build_tms);
        return {STATUS_MANUAL_UPDATE};
    }

    std::string url;
    if(bleedingedge) {
        url = "https://" NEOMOD_DOMAIN "/bleedingedge/" OS_NAME;
    } else {
        url = fmt::format("https://" NEOMOD_DOMAIN "/update/" OS_NAME "/v{:.2f}", latest_version);
    }

    debugLog("UpdateHandler: Downloading latest update... (current v{:.2f} ({:d}), latest v{:.2f} ({:d}))",
             cv::version.getFloat(), current_build_tms, latest_version, latest_build_tms);

    status = STATUS_DOWNLOADING_UPDATE;
    auto manifest = downloadUpdate(url, std::string{lines[2]}, std::string{lines[3]}, options);
    if(!manifest) return {STATUS_ERROR};
    return {STATUS_DOWNLOAD_COMPLETE, std::move(*manifest)};
}

bool isExecutableName(std::string_view path) {
    return path == PACKAGE_NAME ""sv || path == PACKAGE_NAME ".exe"sv || path == "neosu"sv || path == "neosu.exe"sv;
}

template <typename F>
bool replaceFile(const std::string &path, bool executable, F &&write) {
    // Bypass Windows write protection for .exe, .dll, .ttf and possibly others
    const std::string oldPath = path + ".old";
    Environment::deleteFile(oldPath);
    Environment::renameFile(path, oldPath);
    if(const auto slash = path.find_last_of('/'); slash != std::string::npos) {
        Environment::createDirectory(path.substr(0, slash));
    }

    debugLog("UpdateHandler: Writing {:s}", path);
    if(!write(path)) {
        debugLog("UpdateHandler: Failed to write {:s}", path);
        Environment::deleteFile(path);
        Environment::renameFile(oldPath, path);
        return false;
    }

#ifndef _WIN32
    // make sure the executable is actually executable (workaround server sending zips with non-executable exes...)
    if(executable) {
        struct stat64 oldStat{};
        chmod(path.c_str(), stat64(oldPath.c_str(), &oldStat) == 0 ? oldStat.st_mode : 0755);
    }
#else
    (void)executable;
#endif

    // if the user renamed the executable, rename the downloaded executable to the currently running one too
    if(isExecutableName(path)) {
        std::string currentExeName = Mc::Paths::exe();
        File::normalizeSlashes(currentExeName);
        if(const auto lastSlash = currentExeName.find_last_of('/'); lastSlash != std::string::npos)
            currentExeName = currentExeName.substr(lastSlash + 1);

        const bool renamed =
            Env::cfg(OS::WINDOWS) ? !SString::strcase_equal(currentExeName, path) : currentExeName != path;
        if(renamed) {
            const std::string oldExe = currentExeName + ".old";
            Environment::deleteFile(oldExe);
            Environment::renameFile(currentExeName, oldExe);
            Environment::renameFile(path, currentExeName);
        }
    }
    return true;
}

bool installDelta(const std::string &manifest) {
    const std::string staging = Mc::Paths::cache() + "/update/";
    for(const auto &entry : parseManifest(manifest)) {
        bool written = true;
        if(entry.kind == KIND::LINK) {
            written = replaceFile(entry.path, false, [&](const std::string &path) {
                std::error_code ec;
                std::filesystem::create_symlink(Mc::getFsPath(entry.hash), Mc::getFsPath(path), ec);
                return !ec;
            });
        } else if(Environment::fileExists(staging + entry.hash)) {
            // every file that differs from the installed one has a downloaded blob
            written = replaceFile(entry.path, entry.kind == KIND::EXEC,
                                  [&](const std::string &path) { return File::copy(staging + entry.hash, path); });
        }
        if(!written) return false;
    }

    // finishInstall() compares it with the replaced manifest
    return replaceFile("update.manifest", false, [&](const std::string &path) {
        return writeFile(path, {reinterpret_cast<const u8 *>(manifest.data()), manifest.size()});
    });
}

bool installZip() {
    Archive::Reader archive(Mc::Paths::cache() + "/update.zip");
    const auto entries = archive.isValid() ? archive.getAllEntries() : std::vector<Archive::Entry>{};
    if(entries.empty()) {
        debugLog("UpdateHandler ERROR: couldn't open archive!");
        return false;
    }

    constexpr std::string_view mainDirectory = PACKAGE_NAME "/";
    for(const auto &entry : entries) {
        const std::string fileName = entry.getFilename();
        if(entry.isDirectory() || !fileName.starts_with(mainDirectory) || fileName.size() == mainDirectory.size()) {
            continue;
        }
        const std::string outFilePath = fileName.substr(mainDirectory.size());
        if(!replaceFile(outFilePath, isExecutableName(outFilePath),
                        [&](const std::string &path) { return entry.extractToFile(path); })) {
            return false;
        }
    }
    return true;
}

// Workaround for the 45.03 default skin replacement.
// That update renamed and removed default skin files, but installUpdate() from before 45.03 can only add/replace files.
// Some leftovers take priority over the new files (sliderb0.png over sliderb.png, metronomehigh.wav over
// metronomehigh.ogg), and spinner-top.png is drawn over the new spinner.
// This runs on the first launch after an update, before the skin is loaded.
void removeFilesLeftBySkinUpdate(const std::vector<ManifestEntry> &installed) {
    constexpr std::string_view skinDir = "materials/default/";

    // default skin files that aren't in the update are stale (unless the manifest is broken and lists none)
    if(Mc::ranges::any_of(installed, [&](const ManifestEntry &entry) { return entry.path.starts_with(skinDir); })) {
        for(const auto &file : Environment::getFilesInFolder(skinDir)) {
            std::string path = fmt::format("{}{}", skinDir, file);
            if(Mc::ranges::contains(installed, path, &ManifestEntry::path)) continue;
            debugLog("UpdateHandler: Removing {:s}", path);
            Environment::deleteFile(path);
        }
    }
}

// Runs on the first launch after an update, before the skin is loaded.
// It deletes the .old files left by replaceFile(), and the files that the update dropped.
// Those are in the previous manifest (kept as update.manifest.old) but not in the new one.
void finishInstall() {
    const std::string oldExe = Mc::Paths::exe() + ".old";
    if(!Environment::fileExists(oldExe) && !Environment::fileExists("update.manifest.old")) return;

    const auto readManifest = [](const char *path) {
        File file(path);
        return parseManifest(file.canRead() ? file.readToString() : std::string{});
    };
    const auto installed = readManifest("update.manifest");
    for(const auto &entry : installed) Environment::deleteFile(entry.path + ".old");

    // with a broken manifest, every file would be dropped
    if(!installed.empty()) {
        for(const auto &entry : readManifest("update.manifest.old")) {
            if(Mc::ranges::contains(installed, entry.path, &ManifestEntry::path)) continue;
            debugLog("UpdateHandler: Removing {:s}", entry.path);
            Environment::deleteFile(entry.path);
            Environment::deleteFile(entry.path + ".old");
        }
    }

    removeFilesLeftBySkinUpdate(installed);

    const std::string staging = Mc::Paths::cache() + "/update/";
    for(const auto &file : Environment::getFilesInFolder(staging)) Environment::deleteFile(staging + file);

    // on Windows, the old executable may still be running for a moment. then this is retried on the next launch.
    if(Environment::fileExists(oldExe) && !Environment::deleteFile(oldExe)) return;
    Environment::deleteFile("update.manifest.old");
}

}  // namespace

void UpdateHandler::updateCallback() { this->checkForUpdates(true); }

UpdateHandler::UpdateHandler() {
    cv::cmd::update.setCallback(SA::MakeDelegate<&UpdateHandler::updateCallback>(this));
    finishInstall();
}

// cancel any in-flight version check/download so its callback can't fire against this destroyed handler
UpdateHandler::~UpdateHandler() {
    cv::cmd::update.removeCallback();
    this->updating.cancel();
}

void UpdateHandler::onBleedingEdgeChanged(float oldVal, float newVal) {
    const bool oldState = !!static_cast<int>(oldVal);
    const bool newState = !!static_cast<int>(newVal);
    if(oldState == newState) return;

    // cancel any in-flight check/download so we can re-check against the newly selected stream
    this->updating.cancel();
    this->status = STATUS_IDLE;
    this->checkForUpdates(true);
}

void UpdateHandler::onSupporterToken() {
    if(!this->waiting_for_token) return;
    this->waiting_for_token = false;
    this->checkForUpdates(this->force_after_token);
}

void UpdateHandler::checkForUpdates(bool force_update) {
    if(this->getStatus() != STATUS_IDLE && this->getStatus() != STATUS_ERROR) {
        debugLog("We're already updating!");
        return;
    }

    // without a token, the server treats us like a client from before supporter tokens.
    // releases get checked until login brings one, then onSupporterToken() checks bleeding edge.
    const Account *account = Accounts::find(NEOMOD_DOMAIN);
    const std::string supporter_token = account ? account->supporter_token : "";
    this->checking_bleedingedge = cv::bleedingedge.getBool() && !supporter_token.empty();
    this->waiting_for_token = cv::bleedingedge.getBool() && !this->checking_bleedingedge;
    if(this->waiting_for_token) {
        debugLog("UpdateHandler: No supporter token yet, checking releases until login");
        this->force_after_token = force_update;
        force_update = false;
    }

    Mc::Net::RequestOptions options{
        .user_agent = BanchoState::user_agent,
        .timeout = cv::net_transfer_timeout.getVal<long>(),
        .connect_timeout = 10,
        .flags = Mc::Net::RequestOptions::FOLLOW_REDIRECTS,
    };
    options.headers["X-Supporter-Token"] = supporter_token;

    // arm cancellation for this whole check -> download chain (see onBleedingEdgeChanged)
    options.cancel_token = this->updating.token();

    this->status = STATUS_CHECKING_FOR_UPDATE;
    this->updating.then_on_main(
        this->updating.submit(
            [this, bleedingedge = this->checking_bleedingedge, force_update, options = std::move(options)] {
                return checkAndDownload(bleedingedge, force_update, options, this->status);
            },
            Lane::Background),
        [this](CheckResult result) {
            this->manifest = std::move(result.manifest);
            this->status = result.status;
            if(result.supporterOnly) {
                // not a supporter (anymore): go back to the release stream
                ui->getNotificationOverlay()->addToast(_("Bleeding edge updates are a supporter perk."), ToastClr::ERROR);
                cv::bleedingedge.setValue(false, false);
                this->checkForUpdates(true);
            }
        });
}

void UpdateHandler::installUpdate() {
    debugLog("UpdateHandler: installing");
    if(!(this->manifest.empty() ? installZip() : installDelta(this->manifest))) {
        this->status = STATUS_ERROR;
        return;
    }

    cv::is_bleedingedge.setValue(this->checking_bleedingedge);
    ui->getOptionsOverlay()->save();

    // we're done updating; restart the game, since the user already clicked to update
    engine->restart();
}
