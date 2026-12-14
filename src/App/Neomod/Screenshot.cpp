// Copyright (c) 2026, WH, All rights reserved.
#include "Osu.h"
#include "Screenshot.h"
#include "UI.h"
#include "Skin.h"
#include "NotificationOverlay.h"
#include "SoundEngine.h"
#include "Logging.h"
#include "Color.h"
#include "AsyncPool.h"
#include "Environment.h"
#include "Paths.h"
#include "Algorithms.h"
#include "Graphics.h"
#include "i18n.h"
#include "File.h"
#include "Image.h"
#include "Bancho.h"
#include "NetworkHandler.h"
#include "OsuConVars.h"
#include "SString.h"
#include "TransferOverlay.h"

#include <vector>
#include <atomic>
#include <string>
#include <cstdio>

namespace neomod {
static std::atomic<i32> screenshotNumber{0};

void save_screenshot(bool upload) {
    constexpr u8 screenshotChannels{3};

    auto saveFunc = [internalRes = osu->getVirtScreenSize(), upload](std::vector<u8> pixelData) -> void {
        if(!osu) return;  // paranoia
        if(pixelData.empty()) {
            static uint8_t once = 0;
            if(!once++)
                ui->getNotificationOverlay()->addNotification(_("Error: Couldn't grab a screenshot :("), Colors::RED,
                                                              false, 3.0f);
            debugLog("failed to get pixel data for screenshot");
            return;
        }

        if(osu->getSkin()) {
            soundEngine->play(osu->getSkin()->s_shutter);
        }

        struct SaveResult {
            std::string savePath;
            std::vector<u8> pngData;
            std::string error;
        };

        Async::submit(
            [graphicsRes = g->getResolution(), internalRes, pixels = std::move(pixelData)]() -> SaveResult {
                SaveResult ret;
                // the web version only keeps the encoded image, the player can't reach files in its filesystem
                if constexpr(!Env::cfg(OS::WASM)) {
                    if(!Environment::directoryExists(Mc::Paths::screenshots()) &&
                       !Environment::createDirectory(Mc::Paths::screenshots())) {
                        ret.error = "Error: Couldn't create screenshots folder.";
                        return ret;
                    }

                    do {
                        ret.savePath =
                            fmt::format("{}/screenshot{}.png", Mc::Paths::screenshots(), screenshotNumber.fetch_add(1));
                    } while(Environment::fileExists(ret.savePath));
                }

                ret.error = "Error: Couldn't grab a screenshot :(";  // default error

                const f32 outerWidth = graphicsRes.x;
                const f32 outerHeight = graphicsRes.y;
                const f32 innerWidth = internalRes.x;
                const f32 innerHeight = internalRes.y;

                const u8 *finalPixels = pixels.data();
                i32 finalWidth = static_cast<i32>(outerWidth);
                i32 finalHeight = static_cast<i32>(outerHeight);

                std::vector<u8> croppedPixels;

                // crop if needed
                if(cv::crop_screenshots.getBool() && (graphicsRes != internalRes)) {
                    f32 offsetXpct = 0, offsetYpct = 0;
                    if(cv::letterboxing.getBool()) {
                        offsetXpct = cv::letterboxing_offset_x.getFloat();
                        offsetYpct = cv::letterboxing_offset_y.getFloat();
                    }

                    const i32 startX =
                        Mc::clamp<i32>(static_cast<i32>((outerWidth - innerWidth) * (1 + offsetXpct) / 2), 0,
                                       static_cast<i32>(outerWidth - innerWidth));
                    const i32 startY =
                        Mc::clamp<i32>(static_cast<i32>((outerHeight - innerHeight) * (1 + offsetYpct) / 2), 0,
                                       static_cast<i32>(outerHeight - innerHeight));

                    finalWidth = static_cast<i32>(innerWidth);
                    finalHeight = static_cast<i32>(innerHeight);
                    croppedPixels.resize(static_cast<size_t>(finalWidth) * finalHeight * screenshotChannels);

                    for(sSz y = 0; y < finalHeight; ++y) {
                        auto srcRowStart = pixels.begin() +
                                           ((startY + y) * static_cast<sSz>(outerWidth) + startX) * screenshotChannels;
                        auto destRowStart =
                            croppedPixels.begin() + (y * static_cast<sSz>(finalWidth)) * screenshotChannels;
                        Mc::copy_n(srcRowStart, static_cast<sSz>(finalWidth) * screenshotChannels, destRowStart);
                    }

                    finalPixels = croppedPixels.data();
                }

                // encode to PNG
                auto pngData = Image::encodeToPNG(finalPixels, finalWidth, finalHeight, screenshotChannels);
                if(pngData.empty()) return ret;

                if constexpr(!Env::cfg(OS::WASM)) {
                    // write to file
                    debugLog("Saving image to {:s} ...", ret.savePath);
                    FILE *fp = File::fopen_c(ret.savePath, "wb");
                    if(!fp) {
                        ret.error = fmt::format("Screenshot error: Could not open file {:s} for writing", ret.savePath);
                        return ret;
                    }
                    const bool ok = fwrite(pngData.data(), 1, pngData.size(), fp) == pngData.size();
                    fclose(fp);
                    if(!ok) {
                        ret.error = fmt::format("Screenshot error: Failed to write to {:s}", ret.savePath);
                        return ret;
                    }
                }
                ret.pngData = std::move(pngData);
                return ret;
            },
            Lane::Background)
            .then_on_main([upload](SaveResult screenshotRes) {
                if(!osu || !osu->UIReady()) return;
                auto [screenshotFilename, pngData, error]{std::move(screenshotRes)};
                auto *notif = ui->getNotificationOverlay();
                if(upload && !pngData.empty()) {
                    if(!BanchoState::is_online()) {
                        notif->addNotification(_("Can't upload screenshot: not logged in."), Colors::RED, false, 3.0f);
                    } else {
                        const bool oauth = BanchoState::is_oauth;
                        const std::string user = oauth ? "$token" : BanchoState::get_username();
                        const std::string_view pw = oauth ? BanchoState::cho_token : BanchoState::pw_md5.string();
                        auto progress = std::make_shared<std::atomic<f32>>(0.f);
                        Sync::stop_source cancel;
                        const u32 transfer = ui->getTransferOverlay()->addTransfer(
                            _("Uploading screenshot"), progress, [cancel]() mutable { cancel.request_stop(); });
                        Mc::Net::RequestOptions options{
                            .user_agent = "osu!",
                            .mime_parts{
                                {.name = "u", .data = {user.begin(), user.end()}},
                                {.name = "p", .data = {pw.begin(), pw.end()}},
                                {.name = "v", .data = {'1'}},
                                {.filename = "screenshot.png", .name = "ss", .data = pngData},
                            },
                            .progress_callback = [progress](float p) { progress->store(p, std::memory_order_relaxed); },
                            .timeout = cv::net_transfer_timeout.getVal<long>(),
                            .connect_timeout = 5,
                            .cancel_token = cancel.get_token(),
                        };
                        networkHandler->httpRequestAsync(
                            fmt::format("osu.{}/web/osu-screenshot.php", BanchoState::endpoint), std::move(options),
                            [endpoint = BanchoState::endpoint, transfer](const Mc::Net::Response &response) {
                                if(!osu || !osu->UIReady()) return;
                                ui->getTransferOverlay()->removeTransfer(transfer);
                                auto *notif = ui->getNotificationOverlay();
                                const std::string_view body = SString::trimmed(response.text());
                                if(!response.success || response.response_code != 200 || body.empty()) {
                                    notif->addNotification(
                                        tformat("Screenshot upload failed: {}",
                                                body.empty() ? std::string_view{response.error_msg} : body),
                                        Colors::RED, false, 3.0f);
                                    return;
                                }
                                auto url = fmt::format(
                                    "{}osu.{}/ss/{}", cv::use_https.getBool() ? "https://" : "http://", endpoint, body);
                                env->setClipBoardText(url);
                                notif
                                    ->addToast(_("Screenshot uploaded, link copied to clipboard (click to open)"),
                                               ToastClr::CHAT,
                                               [url = std::move(url)] { osu->openURLWithNotification(url); })
                                    .detach();
                            });
                    }
                }
                if(pngData.empty()) {
                    notif->addNotification(std::move(error), Colors::RED, false, 3.0f);
                } else if constexpr(Env::cfg(OS::WASM)) {
                    const bool copied = cv::screenshot_clipboard.getBool() && env->setClipBoardImage(pngData);
                    notif
                        ->addToast(copied ? _("Screenshot copied to clipboard (click to open in a new tab)")
                                          : _("Screenshot taken (click to open in a new tab)"),
                                   ToastClr::CHAT,
                                   [png = std::move(pngData)] {
                                       if(!env->openDataInDefaultBrowser(png, "image/png")) {
                                           debugLog("couldn't open the screenshot in a new tab");
                                       }
                                   })
                        .detach();
                } else {
                    std::string toastString;
                    // put it in the clipboard as well
                    if(cv::screenshot_clipboard.getBool() && env->setClipBoardImage(std::move(pngData))) {
                        toastString = tformat("Screenshot copied to clipboard and saved to {:s}", screenshotFilename);
                    } else {
                        toastString = tformat("Screenshot saved to {:s}", screenshotFilename);
                    }

                    notif
                        ->addToast(std::move(toastString), ToastClr::CHAT,
                                   [file = std::move(screenshotFilename)] { env->revealFile(file); })
                        .detach();
                }
            });
    };

    g->takeScreenshot({.savePath = {}, .dataCB = std::move(saveFunc), .withAlpha = screenshotChannels > 3});
}
}  // namespace neomod
