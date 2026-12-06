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
#include "Hashing.h"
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

#ifndef _WIN32
#include <sys/stat.h>
#include <sys/types.h>
#endif

using enum UpdateHandler::STATUS;

void UpdateHandler::updateCallback() { this->checkForUpdates(true); }

UpdateHandler::UpdateHandler() {
    cv::cmd::update.setCallback(SA::MakeDelegate<&UpdateHandler::updateCallback>(this));
    this->removeFilesLeftBySkinUpdate();
}

// Workaround for the 45.03 default skin replacement.
// That update renamed and removed default skin files, but installUpdate() can only add and overwrite files.
// Some leftovers take priority over the new files (sliderb0.png over sliderb.png, metronomehigh.wav over
// metronomehigh.ogg), and spinner-top.png is drawn over the new spinner.
// This runs on the first launch after an update, before the skin is loaded.
// update.manifest is written by the update server, with one "<sha256>  <path>" line per file in the update.
void UpdateHandler::removeFilesLeftBySkinUpdate() {
    const std::string oldExe = Mc::Paths::exe() + ".old";
    if(!Environment::fileExists(oldExe)) return;

    File manifest("update.manifest");
    const std::string text = manifest.canRead() ? manifest.readToString() : std::string{};

    constexpr std::string_view skinDir = "materials/default/";
    Hash::flat::set<std::string, Hash::UnstableStringHash, std::equal_to<>> listed;
    for(const auto line : SString::split_newlines(text)) {
        if(line.size() <= 66) continue;
        const std::string path{line.substr(66)};
        Environment::deleteFile(path + ".old");
        listed.insert(path);
    }
    Environment::deleteFile("update.manifest.old");

    // default skin files that aren't in the update are stale (unless the manifest is broken and lists none)
    if(Mc::ranges::any_of(listed, [&](const std::string &path) { return path.starts_with(skinDir); })) {
        for(const auto &file : Environment::getFilesInFolder(skinDir)) {
            std::string path = fmt::format("{}{}", skinDir, file);
            if(listed.contains(path)) continue;
            debugLog("UpdateHandler: Removing {:s}", path);
            Environment::deleteFile(path);
        }
    }

    Environment::deleteFile(oldExe);
}

// cancel any in-flight version check/download so its callback can't fire against this destroyed handler
UpdateHandler::~UpdateHandler() {
    cv::cmd::update.removeCallback();
    this->cancel_src.request_stop();
}

void UpdateHandler::onBleedingEdgeChanged(float oldVal, float newVal) {
    const bool oldState = !!static_cast<int>(oldVal);
    const bool newState = !!static_cast<int>(newVal);
    if(oldState == newState) return;

    // cancel any in-flight check/download so we can re-check against the newly selected stream
    if(this->getStatus() != STATUS_IDLE && this->getStatus() != STATUS_ERROR) {
        this->cancel_src.request_stop();
        this->status = STATUS_IDLE;
    }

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

    std::string versionUrl = "https://" NEOMOD_DOMAIN;
    if(this->checking_bleedingedge) {
        versionUrl.append("/bleedingedge/" OS_NAME ".txt");
    } else {
        versionUrl.append("/update/" OS_NAME "/latest-version.txt");
    }

    debugLog("UpdateHandler: Checking for a newer version from {}", versionUrl);

    Mc::Net::RequestOptions options{
        .user_agent = BanchoState::user_agent,
        .timeout = 10,
        .connect_timeout = 5,
    };
    options.headers["X-Supporter-Token"] = supporter_token;

    // arm cancellation for this whole check -> download chain (see onBleedingEdgeChanged)
    this->cancel_src = {};
    options.cancel_token = this->cancel_src.get_token();

    this->status = STATUS_CHECKING_FOR_UPDATE;
    networkHandler->httpRequestAsync(
        versionUrl, std::move(options), [this, force_update](const Mc::Net::Response &response) {
            this->onVersionCheckComplete(response.text(), response.success, response.response_code, force_update);
        });
}

void UpdateHandler::onVersionCheckComplete(std::string_view response, bool success, long response_code,
                                           bool force_update) {
    if(this->checking_bleedingedge && response_code == 403) {
        // not a supporter (anymore): go back to the release stream, which re-checks for updates
        debugLog("UpdateHandler: Bleeding edge updates are a supporter perk");
        ui->getNotificationOverlay()->addToast(_("Bleeding edge updates are a supporter perk."), ERROR_TOAST);
        this->status = STATUS_IDLE;
        cv::bleedingedge.setValue(false);
        return;
    }

    if(!success || response.empty()) {
        // Avoid setting STATUS_ERROR, since we don't want a big red button to show up for offline players
        // We DO want it to show up if the update check was requested manually.
        this->status = force_update ? STATUS_ERROR : STATUS_IDLE;
        debugLog("UpdateHandler ERROR: Failed to check for updates :/");
        return;
    }

    const std::vector<std::string_view> lines = SString::split_newlines(response);
    f32 latest_version = Parsing::strto<f32>(lines[0]);
    u64 latest_build_tms = 0;
    std::string online_update_hash;
    if(lines.size() > 1) latest_build_tms = Parsing::strto<u64>(lines[1]);
    if(lines.size() > 2) online_update_hash = lines[2];
    if(latest_version == 0.f && latest_build_tms == 0) {
        this->status = force_update ? STATUS_ERROR : STATUS_IDLE;
        debugLog("UpdateHandler ERROR: Failed to parse version number");
        return;
    }

    u64 current_build_tms = cv::build_timestamp.getVal<u64>();
    bool should_update =
        force_update || (cv::version.getFloat() < latest_version) || (current_build_tms < latest_build_tms);
    if(!should_update) {
        // We're already up to date
        this->status = STATUS_IDLE;
        debugLog("UpdateHandler: We're already up to date (current v{:.2f} ({:d}), latest v{:.2f} ({:d}))",
                 cv::version.getFloat(), current_build_tms, latest_version, latest_build_tms);
        return;
    }

    if constexpr(Env::cfg(OS::MAC)) {
        // the app bundle is sealed by its code signature, so the in-place file replacement in installUpdate()
        // can't work there (replacing the whole bundle is TODO); the main menu button opens the download page instead
        debugLog("UpdateHandler: v{:.2f} ({:d}) is available, get it from https://" NEOMOD_DOMAIN, latest_version,
                 latest_build_tms);
        this->status = STATUS_MANUAL_UPDATE;
        return;
    }

    // XXX: Blocking file read
    if(!online_update_hash.empty() && Environment::fileExists(Mc::Paths::cache() + "/update.zip")) {
        const auto file_hash = crypto::hash::sha256_file(Mc::Paths::cache() + "/update.zip");
        if(file_hash && crypto::conv::encodehex(*file_hash) == online_update_hash) {
            debugLog("UpdateHandler: Update already downloaded (hash = {})", online_update_hash);
            this->status = STATUS_DOWNLOAD_COMPLETE;
            return;
        }
    }

    std::string update_url;
    if(this->checking_bleedingedge) {
        update_url = "https://" NEOMOD_DOMAIN "/bleedingedge/" OS_NAME ".zip";
    } else {
        update_url = fmt::format("https://" NEOMOD_DOMAIN "/update/" OS_NAME "/v{:.2f}.zip", latest_version);
    }
    update_url.append(fmt::format("?hash={:s}", online_update_hash));

    debugLog("UpdateHandler: Downloading latest update... (current v{:.2f} ({:d}), latest v{:.2f} ({:d}))",
             cv::version.getFloat(), current_build_tms, latest_version, latest_build_tms);
    debugLog("UpdateHandler: Downloading {:s}", update_url);

    Mc::Net::RequestOptions options{
        .user_agent = BanchoState::user_agent,
        .timeout = cv::net_transfer_timeout.getVal<long>(),
        .connect_timeout = 10,
        .flags = Mc::Net::RequestOptions::FOLLOW_REDIRECTS,
    };
    const Account *account = Accounts::find(NEOMOD_DOMAIN);
    options.headers["X-Supporter-Token"] = account ? account->supporter_token : "";
    // same source as the version check, so cancelling aborts the download too
    options.cancel_token = this->cancel_src.get_token();

    this->status = STATUS_DOWNLOADING_UPDATE;
    networkHandler->httpRequestAsync(update_url, std::move(options),
                                     [this, online_update_hash](const Mc::Net::Response &response) {
                                         this->onDownloadComplete(response.body, response.success, online_update_hash);
                                     });
}

void UpdateHandler::onDownloadComplete(std::span<const u8> data, bool success, std::string_view hash) {
    if(!success || data.size() < 2) {
        debugLog("UpdateHandler ERROR: downloaded file is too small or failed ({:d} bytes)!", data.size());
        this->status = STATUS_ERROR;
        return;
    }

    auto downloaded_update_hash = crypto::conv::encodehex(crypto::hash::sha256(data));
    if(!hash.empty() && downloaded_update_hash != hash) {
        debugLog("UpdateHandler ERROR: downloaded file hash does not match! {} != {}", downloaded_update_hash, hash);
        this->status = STATUS_ERROR;
        return;
    }

    // write to disk
    debugLog("UpdateHandler: Downloaded file has {:d} bytes, writing ...", data.size());
    File file(Mc::Paths::cache() + "/update.zip", File::MODE::WRITE);
    if(!file.canWrite() || !file.write(data) || !file.commit()) {
        debugLog("UpdateHandler ERROR: Can't write file!");
        this->status = STATUS_ERROR;
        return;
    }

    debugLog("UpdateHandler: Update finished successfully.");
    this->status = STATUS_DOWNLOAD_COMPLETE;
}

void UpdateHandler::installUpdate() {
    debugLog("UpdateHandler: installing");
    Archive::Reader archive(Mc::Paths::cache() + "/update.zip");
    if(!archive.isValid()) {
        debugLog("UpdateHandler ERROR: couldn't open archive!");
        this->status = STATUS_ERROR;
        return;
    }

    auto entries = archive.getAllEntries();
    if(entries.empty()) {
        debugLog("UpdateHandler ERROR: archive is empty!");
        this->status = STATUS_ERROR;
        return;
    }

    // separate raw dirs and files
    std::string mainDirectory = PACKAGE_NAME "/";
    std::vector<Archive::Entry> files, dirs;
    for(const auto &entry : entries) {
        auto fileName = entry.getFilename();
        if(!fileName.starts_with(mainDirectory)) {
            debugLog("UpdateHandler WARNING: Ignoring \"{:s}\" because it's not in the main dir!", fileName.c_str());
            continue;
        }

        if(entry.isDirectory()) {
            dirs.push_back(entry);
        } else {
            files.push_back(entry);
        }

        debugLog("UpdateHandler: Filename: \"{:s}\", isDir: {}, uncompressed size: {}", entry.getFilename().c_str(),
                 entry.isDirectory(), entry.getUncompressedSize());
    }

    // repair/create missing/new dirs
    for(const auto &dir : dirs) {
        std::string newDir = dir.getFilename().substr(mainDirectory.length());
        if(newDir.length() == 0) continue;
        if(Environment::directoryExists(newDir)) continue;

        debugLog("UpdateHandler: Creating directory {:s}", newDir.c_str());
        Environment::createDirectory(newDir);
    }

    // extract and overwrite almost everything
    for(const auto &file : files) {
        std::string outFilePath = file.getFilename().substr(mainDirectory.length());
        if(outFilePath.length() == 0) continue;

        // Bypass Windows write protection for .exe, .dll, .ttf and possibly others
        std::string oldPath{outFilePath};
        oldPath.append(".old");
        Environment::deleteFile(oldPath);
        Environment::renameFile(outFilePath, oldPath);

        debugLog("UpdateHandler: Writing {:s}", outFilePath.c_str());
        if(!file.extractToFile(outFilePath)) {
            debugLog("UpdateHandler: Failed to extract file {:s}", outFilePath.c_str());
            Environment::deleteFile(outFilePath);
            Environment::renameFile(oldPath, outFilePath);
            this->status = STATUS_ERROR;
            return;
        }
        const bool isExe = outFilePath == PACKAGE_NAME ""sv || outFilePath == "neosu"sv || outFilePath == "neosu.exe"sv;
#ifndef _WIN32
        // make sure the executable is actually executable (workaround server sending zips with non-executable exes...)
        if(isExe) {
            struct stat64 oldStat{};
            const int res = stat64(oldPath.c_str(), &oldStat);
            if(res == 0) {
                chmod(outFilePath.c_str(), oldStat.st_mode);
            } else {
                debugLog("WARNING: could not stat {} ({})", oldPath, res);
            }
        }
#endif
        if(isExe) {
            // if the user renamed the executable, rename the downloaded executable to the currently running one too
            std::string currentExeName = Mc::Paths::exe();
            if(!currentExeName.ends_with(outFilePath)) {
                File::normalizeSlashes(currentExeName);
                if(const auto lastSlash = currentExeName.find_last_of('/'); lastSlash != std::string::npos)
                    currentExeName = currentExeName.substr(lastSlash);

                const std::string renamed = currentExeName + ".old";
                Environment::deleteFile(renamed);
                Environment::renameFile(currentExeName, renamed);
                Environment::renameFile(outFilePath, currentExeName);
            }
        }
    }

    cv::is_bleedingedge.setValue(this->checking_bleedingedge);
    ui->getOptionsOverlay()->save();

    // we're done updating; restart the game, since the user already clicked to update
    engine->restart();
}
