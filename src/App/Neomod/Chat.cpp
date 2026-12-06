// Copyright (c) 2024, kiwec, All rights reserved.
#include "Chat.h"

#include "AnimationHandler.h"
#include "Bancho.h"
#include "BanchoApi.h"
#include "BanchoNetworking.h"
#include "BanchoUsers.h"
#include "BeatmapInterface.h"
#include "CBaseUIButton.h"
#include "CBaseUIContainer.h"
#include "CBaseUILabel.h"
#include "CBaseUISelectableTextView.h"
#include "CBaseUITextbox.h"
#include "ContainerRanges.h"
#include "Logging.h"
#include "NetworkHandler.h"
#include "OsuConVars.h"
#include "ChatLink.h"
#include "Engine.h"
#include "Font.h"
#include "i18n.h"
#include "KeyBindings.h"
#include "Keyboard.h"
#include "Lobby.h"
#include "ModSelector.h"
#include "Mouse.h"
#include "OptionsOverlay.h"
#include "Osu.h"
#include "PauseOverlay.h"
#include "PromptOverlay.h"
#include "RenderTarget.h"
#include "ResourceManager.h"
#include "RoomScreen.h"
#include "Skin.h"
#include "SongBrowser/ScoreButton.h"
#include "SongBrowser/SongBrowser.h"
#include "SoundEngine.h"
#include "SString.h"
#include "SpectatorScreen.h"
#include "UI.h"
#include "UIButton.h"
#include "UIUserContextMenu.h"
#include "UserCard2.h"
#include "Timing.h"
#include "Environment.h"
#include "MakeDelegateWrapper.h"
#include "crypto.h"
#include "Graphics.h"
#include "UniString.h"
#include "DatabaseBeatmap.h"
#include "Algorithms.h"

#include <cmath>
#include <cwctype>
#include "ctre.hpp"
#include <utility>

using namespace flags::operators;
static McFont *chat_font = nullptr;

// the message area of a channel: one label per fragment of a message (timestamp, name, text, link), laid out by
// ChatChannel::add_message; the labels are the text runs, a message's first label starts a new line of the copied text
class ChatLogView final : public CBaseUISelectableTextView {
    NOCOPY_NOMOVE(ChatLogView)
   public:
    ChatLogView() : CBaseUISelectableTextView(0, 0, 0, 0, "") {
        // the highlight goes between the background and the labels, so draw() fills the background itself
        this->setDrawBackground(false);
    }
    ~ChatLogView() override = default;

    void draw() override;
    void freeElements() override;

    // adds a label to the content as the next run; separator is what the copied text puts before its text
    void addRun(CBaseUILabel *label, std::string_view separator);

    // prevent scroll fallthrough (should this be the normal scrollview behavior?)
    // it seems surprising to change volume when the scroll surface isn't scrollable yet
    bool onWheel(WheelDelta vertical, WheelDelta horizontal) override;

   protected:
    [[nodiscard]] size_t getRunCount() const override { return this->runs.size(); }
    [[nodiscard]] TextRun getRun(size_t index) const override;

   private:
    struct Run {
        CBaseUILabel *label;  // owned by the container
        std::string_view separator;
    };
    std::vector<Run> runs;
};

void ChatLogView::draw() {
    if(!this->isVisible()) return;

    g->setColor(this->backgroundColor);
    g->fillRect(this->getPos(), this->getSize());
    this->drawSelection();

    CBaseUIScrollView::draw();
}

void ChatLogView::freeElements() {
    this->runs.clear();
    this->clearSelection();
    CBaseUIScrollView::freeElements();
}

bool ChatLogView::onWheel(WheelDelta vertical, WheelDelta horizontal) {
    // alt-wheel belongs to the app-level volume gesture
    // HACK: this doesn't belong here???
    if(this->bBlockScrolling || keyboard->isAltDown()) return false;
    CBaseUISelectableTextView::onWheel(vertical, horizontal);
    return true;
}

void ChatLogView::addRun(CBaseUILabel *label, std::string_view separator) {
    this->container.addBaseUIElement(label);
    this->runs.push_back({.label = label, .separator = separator});
}

ChatLogView::TextRun ChatLogView::getRun(size_t index) const {
    const auto &[label, separator] = this->runs[index];
    return {.text = label->getText(),
            .font = label->getFont(),
            .pos = label->getRelPos(),
            .height = label->getSize().y,
            .width = label->getStringWidth(),
            .scale = 1.f,
            .separator = separator};
}

namespace {
// a channel's tab: a middle press on it leaves the channel
class ChannelButton final : public UIButton {
   public:
    using UIButton::UIButton;

    void onMouseDownInside(MouseButtonFlags buttons) override {
        if(!flags::has<MouseButtonFlags::MF_MIDDLE>(buttons)) return UIButton::onMouseDownInside(buttons);
        // (leaving destroys the tab)
        ui->getChat()->leave(std::string{this->getText()});
    }
};
}  // namespace

ChatChannel::ChatChannel(Chat *chat, std::string name_arg) {
    this->chat = chat;
    this->name = std::move(name_arg);

    this->ui = new ChatLogView();
    this->ui->setDrawFrame(false);
    this->ui->setBackgroundColor(rgba(0x000000, 0xdd));
    this->ui->setHorizontalScrolling(false);
    this->ui->setDrawScrollbars(true);
    this->ui->setAutoscroll(true);

    if(chat != nullptr) {
        this->btn = new ChannelButton(0, 0, 0, 0, "button", this->name);
        this->btn->setHandleMiddleMouse(true);
        this->btn->setDrawsOnTop(true);
        this->btn->setUseDefaultSkin();
        this->btn->setClickCallback(SA::MakeDelegate<&ChatChannel::onChannelButtonClick>(this));
        this->chat->button_container->addBaseUIElement(this->btn);
    }
}

ChatChannel::~ChatChannel() {
    SAFE_DELETE(this->ui);
    if(this->chat != nullptr) {
        this->chat->button_container->deleteBaseUIElement(this->btn);
    }
}

void ChatChannel::onChannelButtonClick(CBaseUIButton * /*btn*/) {
    if(this->chat == nullptr) return;
    soundEngine->play(osu->getSkin()->s_click_button);
    this->chat->switchToChannel(this);
}

void ChatChannel::add_message(ChatMessage msg) {
    const float line_height = 20.f * ((f32)chat_font->getDPI() / 96.f);
    const Color system_color = rgb(0xffff00);

    float x = 10;

    const bool is_action = msg.text.starts_with("\001ACTION");
    if(is_action) {
        msg.text.erase(0, 7);
        if(msg.text.ends_with('\001')) {
            msg.text.erase(msg.text.length() - 1, 1);
        }
    }

    struct tm tm;
    localtime_x(&msg.tms, &tm);
    std::string timestamp_str = fmt::format("{:02d}:{:02d} ", tm.tm_hour, tm.tm_min);
    if(is_action) timestamp_str.push_back('*');
    float time_width = chat_font->getStringWidth(timestamp_str);
    auto *timestamp = new CBaseUILabel(x, this->y_total, time_width, line_height, "", timestamp_str);
    timestamp->setDrawFrame(false);
    timestamp->setDrawBackground(false);
    timestamp->setHandleLeftMouse(false);  // a press on plain text selects (the view's), only names and links click
    this->ui->addRun(timestamp, "\n");
    x += time_width;

    bool is_system_message = msg.author_name.length() == 0;
    if(!is_system_message) {
        float name_width = chat_font->getStringWidth(msg.author_name);
        auto user_box = new UIUserLabel(msg.author_id, msg.author_name);
        user_box->setTextColor(rgb(0x2596be));
        user_box->setPos(x, this->y_total);
        user_box->setSize(name_width, line_height);
        this->ui->addRun(user_box, "");
        x += name_width;

        if(!is_action) {
            msg.text.insert(0, ": ");
        }
    }

    // regex101 format: (\[\[(.+?)\]\])|(\[((\S+):\/\/\S+) (.+?)\])|((?:https?|neomod):\/\/\S+)|(\d{2,}:[0-5]\d[:.]\d{3}(?: \([^)]+\))?)
    // This matches:
    // - Raw URLs      https://example.com
    // - Timestamps    00:12:345 (1,2)
    // - Labeled URLs  [https://regex101.com useful website]
    // - Lobby invites [osump://0/ join my lobby plz]
    // - Wiki links    [[Chat Console]]
    //
    // Group 1) [[FAQ]]
    // Group 2) FAQ
    // Group 3) [https://regex101.com label]
    // Group 4) https://regex101.com
    // Group 5) https
    // Group 6) label
    // Group 7) https://example.com
    // Group 8) 00:12:345 (1,2)
    //
    // Groups 1, 2 only exist for wiki links
    // Groups 3, 4, 5, 6 only exist for labeled links
    // Group 7 only exists for raw links
    // Group 8 only exists for timestamps
    static constexpr ctll::fixed_string url_pattern{
        LR"((\[\[(.+?)\]\])|(\[((\S+)://\S+) (.+?)\])|((?:https?|neomod)://\S+)|(\d{2,}:[0-5]\d[:.]\d{3}(?: \([^)]+\))?))"};

    // convert to wstring for regex matching and correct codepoint-level indexing
    // (also implicitly sanitizes malformed utf-8 from the network)
    std::wstring msg_text = UniString::to_wide(msg.text);
    std::vector<CBaseUILabel *> temp_text_fragments;
    sSz text_idx = 0;

    for(auto match : ctre::search_all<url_pattern>(msg_text)) {
        sSz match_start = match.begin() - msg_text.cbegin();
        sSz match_len = match.end() - match.begin();

        std::wstring link_url;
        std::wstring link_label;

        if(auto raw_link = match.get<7>(); raw_link) {
            // Raw link
            link_url = raw_link.to_view();
            link_label = raw_link.to_view();
        } else if(auto timestamp = match.get<8>(); timestamp) {
            // Timestamp: a place in a map, for the editor (not the end of a word)
            if(const wchar_t before = match_start > 0 ? msg_text[match_start - 1] : L' ';
               std::iswalnum(before) || before == L'_') {
                continue;
            }
            link_url = L"osu://edit/";
            link_url.append(timestamp.to_view());
            link_label = timestamp.to_view();
        } else if(auto labeled_link = match.get<3>(); labeled_link) {
            // Labeled link
            link_url = match.get<4>().to_view();
            link_label = match.get<6>().to_view();

            // Normalize invite links to osump://
            std::wstring_view link_protocol = match.get<5>().to_view();
            if(link_protocol == L"osu" && !link_url.starts_with(L"osu://edit/")) {
                // osu:// -> osump://
                link_url.insert(3, L"mp");
            } else if(link_protocol == L"http://osump") {
                // http://osump:// -> osump://
                link_url.erase(0, 7);
            }
        } else {
            // Wiki link
            auto wiki_name = match.get<2>().to_view();
            link_url = L"https://osu.ppy.sh/wiki/";
            link_url.append(wiki_name);
            link_label = L"wiki:";
            link_label.append(wiki_name);
        }

        // Add preceding text
        if(match_start > text_idx) {
            auto preceding_text = UniString::to_utf8(msg_text.substr(text_idx, match_start - text_idx));
            temp_text_fragments.push_back(new CBaseUILabel(0, 0, 0, 0, "", preceding_text));
        }

        auto link = new ChatLink(0, 0, 0, 0, UniString::to_utf8(link_url), UniString::to_utf8(link_label));
        temp_text_fragments.push_back(link);

        text_idx = match_start + match_len;
    }

    // append trailing * for action messages after URL matching so it doesn't get included in a link
    if(is_action) {
        msg_text.push_back('*');
    }

    // Add remaining text after last match
    if(text_idx < (sSz)msg_text.size()) {
        auto text = UniString::to_utf8(msg_text.substr(text_idx));
        temp_text_fragments.push_back(new CBaseUILabel(0, 0, 0, 0, "", text));
    }

    // We're offsetting the first fragment to account for the username + timestamp
    // Since first fragment will always be text, we don't care about the size being wrong
    float line_width = x;

    // We got a bunch of text fragments, now position them, and if we start a new line,
    // possibly divide them into more text fragments.
    for(CBaseUILabel *fragment : temp_text_fragments) {
        std::string text_str("");
        auto fragment_text = fragment->getText();

        const auto codepoints = UniString::codepoints(fragment_text);
        for(auto it = codepoints.begin(); it != codepoints.end(); ++it) {
            float char_width = chat_font->getGlyphWidth(*it);
            if(line_width + char_width + 20 >= this->ui->getSize().x) {
                auto *link_fragment = dynamic_cast<ChatLink *>(fragment);
                if(link_fragment == nullptr) {
                    auto *text = new CBaseUILabel(x, this->y_total, line_width - x, line_height, "", text_str);
                    text->setDrawFrame(false);
                    text->setDrawBackground(false);
                    if(is_system_message) {
                        text->setTextColor(system_color);
                    }
                    text->setHandleLeftMouse(false);
                    this->ui->addRun(text, "");
                } else {
                    auto *link = new ChatLink(x, this->y_total, line_width - x, line_height,
                                              std::string{fragment->getName()}, text_str);
                    this->ui->addRun(link, "");
                }

                x = 10;
                this->y_total += line_height;
                line_width = x;
                text_str.clear();
            }

            text_str.append(it.pos, it.length);
            line_width += char_width;
        }

        auto *link_fragment = dynamic_cast<ChatLink *>(fragment);
        if(link_fragment == nullptr) {
            auto *text = new CBaseUILabel(x, this->y_total, line_width - x, line_height, "", text_str);
            text->setDrawFrame(false);
            text->setDrawBackground(false);
            if(is_system_message) {
                text->setTextColor(system_color);
            }
            text->setHandleLeftMouse(false);
            this->ui->addRun(text, "");
        } else {
            auto *link =
                new ChatLink(x, this->y_total, line_width - x, line_height, std::string{fragment->getName()}, text_str);
            this->ui->addRun(link, "");
        }

        x = line_width;
    }

    for(auto &fragment : temp_text_fragments) {
        SAFE_DELETE(fragment);
    }

    this->y_total += line_height;
    this->ui->setScrollSizeToContent();
}

void ChatChannel::updateLayout(vec2 pos, vec2 size) {
    this->ui->freeElements();
    this->ui->setPos(pos);
    this->ui->setSize(size);
    this->y_total = 7;

    for(const auto &msg : this->messages) {
        this->add_message(msg);
    }
}

Chat::Chat() : UIScreen() {
    chat_font = engine->getDefaultFont();

    this->ticker = new ChatChannel(nullptr, "");
    this->ticker->ui->setVerticalScrolling(false);
    this->ticker->ui->setDrawScrollbars(false);

    this->button_container = new CBaseUIContainer(0, 0, 0, 0, "");

    this->join_channel_btn = new UIButton(0, 0, 0, 0, "chat_join_channel", "+");
    this->join_channel_btn->setUseDefaultSkin();
    this->join_channel_btn->setColor(rgb(0xd9d948));
    this->join_channel_btn->setSize(this->button_height + 2, this->button_height + 2);
    this->join_channel_btn->setClickCallback(SA::MakeDelegate<&Chat::askWhatChannelToJoin>(this));
    this->button_container->addBaseUIElement(this->join_channel_btn);

    this->user_sort_btn = new UIButton(0, 0, 0, 0, "chat_user_sort", "");
    this->user_sort_btn->setUseDefaultSkin();
    this->user_sort_btn->setColor(rgb(0x2a8a8a));
    this->user_sort_btn->setVisible(false);
    this->user_sort_btn->setClickCallback(
        [] { cv::chat_userlist_sort.setValue((cv::chat_userlist_sort.getInt() + 1) % 2); });
    this->button_container->addBaseUIElement(this->user_sort_btn);
    cv::chat_userlist_sort.setCallback([] { ui->getChat()->updateLayout(osu->getVirtScreenSize()); });

    this->input_box = new CBaseUITextbox(0, 0, 0, 0, "chat_input");
    this->input_box->setDrawFrame(false);
    this->input_box->setDrawBackground(true);
    this->input_box->setBackgroundColor(rgba(0x000000, 0xdd));
    this->addBaseUIElement(this->input_box);

    this->user_list = new CBaseUIScrollView(0, 0, 0, 0, "chat_user_list");
    this->user_list->setDrawFrame(false);
    this->user_list->setDrawBackground(true);
    this->user_list->setBackgroundColor(rgba(0x000000, 0xcc));
    this->user_list->setHorizontalScrolling(false);
    this->user_list->setDrawScrollbars(true);
    this->user_list->setVisible(false);
    this->addBaseUIElement(this->user_list);

    this->updateLayout(osu->getVirtScreenSize());
}

Chat::~Chat() {
    cv::chat_userlist_sort.removeCallback();
    for(auto &chan : this->channels) {
        SAFE_DELETE(chan);
    }
    SAFE_DELETE(this->button_container);
    SAFE_DELETE(this->ticker);
}

void Chat::draw() {
    this->drawTicker();

    const bool isAnimating = this->fAnimation.animating();
    if(!this->bVisible && !isAnimating) return;

    if(isAnimating) {
        // XXX: Setting PREMUL_ALPHA is not enough, transparency is still incorrect
        osu->getSliderFrameBuffer()->enable();
        g->setBlendMode(DrawBlendMode::PREMUL_ALPHA);
    }

    g->setColor(argb(100, 0, 10, 50));
    g->fillRect(this->button_container->getPos().x, this->button_container->getPos().y,
                this->button_container->getSize().x, this->button_container->getSize().y);
    this->button_container->draw();

    if(this->selected_channel == nullptr) {
        const f32 chat_h = std::round(this->getSize().y * 0.3f);
        const f32 chat_y = this->getSize().y - chat_h;
        g->setColor(argb(150, 0, 0, 0));
        g->fillRect(0, chat_y, this->getSize().x, chat_h);
    } else {
        UIScreen::draw();
        this->selected_channel->ui->draw();

        if(const i64 left = BanchoState::get_silence_seconds_left(); left > 0) {
            const auto msg = tformat("You are silenced for another {:d}h {:02d}m {:02d}s.", left / 3600,
                                     (left / 60) % 60, left % 60);
            McFont *font = this->input_box->getFont();
            const vec2 pos = this->input_box->getPos();
            const vec2 size = this->input_box->getSize();
            g->setColor(argb(255, 150, 150, 150));
            g->pushTransform();
            {
                g->translate(std::round(pos.x + 3.f * Osu::getUIScale()),
                             std::round(pos.y + (size.y + font->getHeight()) / 2.f));
                g->drawString(font, msg);
            }
            g->popTransform();
        }
    }

    if(isAnimating) {
        osu->getSliderFrameBuffer()->disable();

        g->setBlendMode(DrawBlendMode::ALPHA);
        g->push3DScene(McRect(0, 0, this->getSize().x, this->getSize().y));
        {
            g->rotate3DScene(-(1.0f - this->fAnimation) * 90, 0, 0);
            g->translate3DScene(0, -(1.0f - this->fAnimation) * this->getSize().y * 1.25f,
                                -(1.0f - this->fAnimation) * 700);

            osu->getSliderFrameBuffer()->setColor(argb(f32(this->fAnimation), 1.0f, 1.0f, 1.0f));
            osu->getSliderFrameBuffer()->draw(0, 0);
        }
        g->pop3DScene();
    }
}

void Chat::drawTicker() {
    if(!cv::chat_ticker.getBool()) return;

    const f64 time_elapsed = engine->getTime() - this->ticker_tms;
    if(this->ticker_tms == 0.0 || time_elapsed > 6.0) return;

    if(!this->fAnimation.animating()) {
        this->fAnimation = 0.f;
        if(this->isVisible()) return;  // don't draw ticker while chat is visible
    }

    // XXX: Setting PREMUL_ALPHA is not enough, transparency is still incorrect
    osu->getSliderFrameBuffer()->enable();

    g->setBlendMode(DrawBlendMode::PREMUL_ALPHA);
    this->ticker->ui->draw();

    osu->getSliderFrameBuffer()->disable();

    g->setBlendMode(DrawBlendMode::ALPHA);

    const auto ticker_size = this->ticker->ui->getSize();
    g->push3DScene(McRect(0, 0, ticker_size.x, ticker_size.y));
    {
        g->rotate3DScene(this->fAnimation * 90, 0, 0);

        const f32 a = (f32)Mc::clamp(6.0 - time_elapsed, 0.0, 1.0);
        osu->getSliderFrameBuffer()->setColor(argb(a * (1.f - this->fAnimation), 1.f, 1.f, 1.f));
        osu->getSliderFrameBuffer()->draw(0, 0);
    }
    g->pop3DScene();
}

void Chat::tick() {
    UIScreen::tick();
    this->button_container->tick();
    if(this->selected_channel) {
        this->selected_channel->ui->tick();
    }

    if(!this->bVisible) return;

    if(this->user_list->isVisible()) {
        // Request presence & stats for on-screen user cards
        const McRect userlist_rect = this->user_list->getRect();
        for(auto *card : this->user_list->container.getElementsAs<UserCard2>()) {
            if(userlist_rect.intersects(card->getRect())) {
                BANCHO::User::enqueue_presence_request(card->info);
                BANCHO::User::enqueue_stats_request(card->info);
            }
        }
        // update userlist immediately
        // TODO: lag/redundant update prevention
        if(!this->in_userlist_update) {
            // if we had a full layout update scheduled, do that, which includes a userlist update
            if(this->layout_update_scheduled) {
                this->updateLayout(osu->getVirtScreenSize());
            }
            // otherwise only update the userlist
            if(this->userlist_update_scheduled) {
                this->updateUserList();
            }
        }
    }
}

void Chat::updateInput(CBaseUIEventCtx &c) {
    if(!this->bVisible) return;

    UIScreen::updateInput(c);

    // XXX: don't let mouse click through the buttons area
    this->button_container->updateInput(c);
    if(this->selected_channel) {
        this->selected_channel->ui->updateInput(c);
    }

    // keep the input focused while the user presses anywhere WITHIN the chat panel (messages,
    // user list, tabs); only a press truly outside chat releases focus, via the input box's
    // own onMouseDownOutside. scoped to the panel so it does not re-introduce the global grab
    // (chat_focus_steal): without it, clicking off the input dropped focus and the next
    // keystroke leaked into the song browser's type-to-search behind the still-open chat.
    if((mouse->isLeftPressed() || mouse->isMiddlePressed()) && this->isMouseInside()) {
        this->input_box->focus(false);
    }
}

void Chat::handle_command(std::string_view msg) {
    if(msg == "/clear") {
        this->selected_channel->messages.clear();
        this->updateLayout(osu->getVirtScreenSize());
        return;
    }

    if(msg == "/close" || msg == "/p" || msg == "/part") {
        this->leave(this->selected_channel->name);
        return;
    }

    if(msg == "/help" || msg == "/keys") {
        env->openURLInDefaultBrowser("https://osu.ppy.sh/wiki/en/Client/Interface/Chat_console");
        return;
    }

    if(msg == "/np") {
        auto map = osu->getMapInterface()->getBeatmap();
        if(map == nullptr) {
            this->addSystemMessage(_("You are not listening to anything."));
            return;
        }

        std::string song_name =
            fmt::format("{:s} - {:s} [{:s}]", map->getArtist(), map->getTitle(), map->getDifficultyName());
        std::string song_link =
            fmt::format("[https://osu.{:s}/beatmaps/{:d} {:s}]", BanchoState::endpoint, map->getID(), song_name);

        std::string np_msg;
        if(osu->isInPlayMode()) {
            np_msg = fmt::format("\001ACTION is playing {:s}", song_link);

            Replay::Mods mods = osu->getScore()->mods;
            if(mods.speed != 1.f) {
                std::string speed_modifier = fmt::format(" x{:.1f}", mods.speed);
                np_msg.append(speed_modifier);
            }
            std::string mod_string = ScoreButton::getModsStringForDisplay(mods);
            if(mod_string.length() > 0) {
                np_msg.append(" (+");
                np_msg.append(mod_string);
                np_msg.append(")");
            }

            np_msg.append("\001");
        } else {
            np_msg = fmt::format("\001ACTION is listening to {:s}\001", song_link);
        }

        this->send_message(np_msg);
        return;
    }

    if(msg.starts_with("/addfriend ")) {
        auto friend_name = msg.substr(11);
        UserInfo *user = BANCHO::User::find_user(friend_name);
        if(!user) {
            this->addSystemMessage(tformat("User '{:s}' not found. Are they online?", friend_name));
            return;
        }

        if(user->is_friend()) {
            this->addSystemMessage(tformat("You are already friends with {:s}!", friend_name));
        } else {
            Packet packet;
            packet.id = OUTP_FRIEND_ADD;
            packet.write<i32>(user->user_id);
            BANCHO::Net::send_packet(packet);

            BANCHO::User::friends.insert(user->user_id);

            this->addSystemMessage(tformat("You are now friends with {:s}.", friend_name));
        }

        return;
    }

    if(msg.starts_with("/bb ")) {
        this->addChannel("BanchoBot", true);
        this->send_message(msg.substr(4));
        return;
    }

    if(msg == "/away") {
        this->away_msg.clear();
        this->addSystemMessage(_("Away message removed."));
        return;
    }
    if(msg.starts_with("/away ")) {
        this->away_msg = msg.substr(6);
        this->addSystemMessage(tformat("Away message set to '{:s}'.", this->away_msg));
        return;
    }

    if(msg.starts_with("/delfriend ")) {
        auto friend_name = msg.substr(11);
        auto *user = BANCHO::User::find_user(friend_name);
        if(!user) {
            this->addSystemMessage(tformat("User '{:s}' not found. Are they online?", friend_name));
            return;
        }

        if(user->is_friend()) {
            Packet packet;
            packet.id = OUTP_FRIEND_REMOVE;
            packet.write<i32>(user->user_id);
            BANCHO::Net::send_packet(packet);

            auto it = Mc::ranges::find(BANCHO::User::friends, user->user_id);
            if(it != BANCHO::User::friends.end()) {
                BANCHO::User::friends.erase(it);
            }

            this->addSystemMessage(tformat("You are no longer friends with {:s}.", friend_name));
        } else {
            this->addSystemMessage(tformat("You aren't friends with {:s}!", friend_name));
        }

        return;
    }

    if(msg.starts_with("/me ")) {
        std::string new_text{msg.substr(3)};
        new_text.insert(0, "\001ACTION");
        new_text.append("\001");
        this->send_message(new_text);
        return;
    }

    if(msg.starts_with("/chat ") || msg.starts_with("/msg ") || msg.starts_with("/query ")) {
        auto username = msg.substr(msg.find(' '));
        this->addChannel(username, true);
        return;
    }

    if(msg.starts_with("/invite ")) {
        if(!BanchoState::is_in_a_multi_room()) {
            this->addSystemMessage(_("You are not in a multiplayer room!"));
            return;
        }

        auto username = msg.substr(8);
        auto invite_msg = fmt::format("\001ACTION has invited you to join [osump://{:d}/{:s} {:s}]\001",
                                      BanchoState::room.id, BanchoState::room.password, BanchoState::room.name);

        Packet packet;
        packet.id = OUTP_SEND_PRIVATE_MESSAGE;
        packet.write_string(BanchoState::get_username());
        packet.write_string(invite_msg);
        packet.write_string(username);
        packet.write<i32>(BanchoState::get_uid());
        BANCHO::Net::send_packet(packet);

        this->addSystemMessage(tformat("{:s} has been invited to the game.", username));
        return;
    }

    if(msg.starts_with("/j ") || msg.starts_with("/join ")) {
        auto channel = msg.substr(msg.find(' '));
        this->join(channel);
        return;
    }

    if(msg.starts_with("/p ") || msg.starts_with("/part ")) {
        auto channel = msg.substr(msg.find(' '));
        this->leave(channel);
        return;
    }

    this->addSystemMessage(_("This command is not supported."));
}

void Chat::onKeyDown(KeyboardEvent &key) {
    if(!this->bVisible) return;
    SCANCODE sc = key.getScanCode();

    if(keyboard->isAltDown() && sc >= KEY_1 && sc <= KEY_0) {
        static_assert((int)KEY_1 + 9 == (int)KEY_0);

        // KEY_1 => tab_select := 0
        const i32 tab_select = (i32)sc - (i32)KEY_1;

        key.consume();
        if(tab_select >= 0 && tab_select < this->channels.size()) {
            this->switchToChannel(this->channels[tab_select]);
        }
        return;
    }

    if(sc == KEY_PAGEUP) {
        if(this->selected_channel != nullptr) {
            key.consume();
            this->selected_channel->ui->scrollY(this->getSize().y - this->input_box_height);
            return;
        }
    }

    if(sc == KEY_PAGEDOWN) {
        if(this->selected_channel != nullptr) {
            key.consume();
            this->selected_channel->ui->scrollY(-(this->getSize().y - this->input_box_height));
            return;
        }
    }

    // Escape: close chat
    if(sc == KEY_ESCAPE) {
        if(this->isVisibilityForced()) return;

        key.consume();
        this->user_wants_chat = false;
        this->updateVisibility();
        return;
    }

    // Return: send message
    if(sc == KEY_ENTER || sc == KEY_NUMPAD_ENTER) {
        key.consume();
        if(this->selected_channel != nullptr && this->input_box->getText().length() > 0) {
            if(this->input_box->getText()[0] == L'/') {
                this->handle_command(this->input_box->getText());
            } else {
                this->send_message(this->input_box->getText());
            }

            soundEngine->play(osu->getSkin()->s_message_sent);
            this->input_box->clear();
        }
        this->tab_completion_prefix.clear();
        this->tab_completion_match.clear();
        return;
    }

    // Ctrl+W: Close current channel
    if(keyboard->isControlDown() && sc == KEY_W) {
        key.consume();
        if(this->selected_channel != nullptr) {
            this->leave(this->selected_channel->name);
        }
        return;
    }

    // Ctrl+Tab: Switch channels
    if(keyboard->isControlDown() && (sc == KEY_TAB)) {
        key.consume();
        if(this->selected_channel == nullptr) return;
        int chan_index = this->channels.size();
        for(auto chan : this->channels) {
            if(chan == this->selected_channel) {
                break;
            }
            chan_index++;
        }

        if(keyboard->isShiftDown()) {
            // Ctrl+Shift+Tab: Go to previous channel
            auto new_chan = this->channels[(chan_index - 1) % this->channels.size()];
            this->switchToChannel(new_chan);
        } else {
            // Ctrl+Tab: Go to next channel
            auto new_chan = this->channels[(chan_index + 1) % this->channels.size()];
            this->switchToChannel(new_chan);
        }

        soundEngine->play(osu->getSkin()->s_click_button);

        return;
    }

    // Ctrl+C: Copy a selection in the message area (unless the input box has its own selection to copy)
    if((key.getModifiers() & KEYMOD_CLIPBOARD) && sc == KEY_C && this->selected_channel != nullptr &&
       this->selected_channel->ui->hasSelection() && !this->input_box->hasSelectedText()) {
        key.consume();
        env->setClipBoardText(this->selected_channel->ui->getSelectedText());
        return;
    }

    // silenced: the input box takes no text
    if(this->input_box->isFocused() && BanchoState::get_silence_seconds_left() > 0) {
        key.consume();
        return;
    }

    // TAB: Complete nickname
    if(sc == KEY_TAB) {
        key.consume();

        auto text = this->input_box->getText();
        i32 username_start_idx = text.find_last_of(' ', this->input_box->caretPosition) + 1;
        i32 username_end_idx = this->input_box->caretPosition;
        i32 username_len = username_end_idx - username_start_idx;

        if(this->tab_completion_prefix.length() == 0) {
            this->tab_completion_prefix = text.substr(username_start_idx, username_len);
        } else {
            username_start_idx = this->input_box->caretPosition - this->tab_completion_match.length();
            username_len = username_end_idx - username_start_idx;
        }

        const auto *user =
            BANCHO::User::find_user_starting_with(this->tab_completion_prefix, this->tab_completion_match);
        if(user) {
            this->tab_completion_match = user->name;

            // Remove current username, add new username
            // TODO(spec): these should be internal fields, why are we manipulating them directly like this?
            //             makes it so much more difficult to refactor things uniformly...
            this->input_box->text.erase(this->input_box->caretPosition - username_len, username_len);
            this->input_box->caretPosition -= username_len;
            this->input_box->text.insert(this->input_box->caretPosition, this->tab_completion_match);
            this->input_box->caretPosition += this->tab_completion_match.length();
            this->input_box->setText(this->input_box->text);
            this->input_box->tickCaret();

            soundEngine->play(osu->getSound((ActionSound)((prand() % 4) + (size_t)ActionSound::TYPING1)));
        }

        return;
    }

    // Typing in chat: capture keypresses ONLY while the input box holds keyboard focus.
    if(!keyboard->isAltDown() && this->input_box->isFocused()) {
        this->tab_completion_prefix.clear();
        this->tab_completion_match.clear();
        this->input_box->onKeyDown(key);
        key.consume();
        return;
    }
}

void Chat::onKeyUp(KeyboardEvent &key) {
    if(!this->bVisible || key.isConsumed() || !this->input_box->isFocused()) return;

    this->input_box->onKeyUp(key);
    key.consume();
}

CBaseUIElement *Chat::getTextTarget(CBaseUIElement *focus) {
    CBaseUIElement *target = UIScreen::getTextTarget(focus);
    // silenced: the input box takes no text
    if(target == this->input_box && BanchoState::get_silence_seconds_left() > 0) return this;
    return target;
}

void Chat::mark_as_read(ChatChannel *chan) {
    if(!this->bVisible) return;

    // XXX: Only mark as read after 500ms
    chan->read = true;

    std::string url = "osu." + BanchoState::endpoint;
    url.append(fmt::format("/web/osu-markasread.php?channel={}", Mc::Net::urlEncode(chan->name)));
    BANCHO::Api::append_auth_params(url);

    Mc::Net::RequestOptions options{
        .user_agent = "osu!",
        .timeout = 5,
        .connect_timeout = 5,
    };
    networkHandler->httpRequestAsync(url, std::move(options));
}

void Chat::switchToChannel(ChatChannel *chan) {
    this->selected_channel = chan;
    if(!chan->read) {
        this->mark_as_read(this->selected_channel);
    }

    // Update button colors
    this->updateButtonLayout(this->getSize());
}

void Chat::openChannel(std::string_view channel_name) {
    this->addChannel(channel_name, true);
    this->user_wants_chat = true;
    this->updateVisibility();
}

void Chat::addChannel(std::string_view channel_name, bool switch_to) {
    for(auto chan : this->channels) {
        if(chan->name == channel_name) {
            if(switch_to) {
                this->switchToChannel(chan);
            }
            return;
        }
    }

    auto *chan = new ChatChannel(this, std::string{channel_name});
    this->channels.push_back(chan);

    if((switch_to) ||                                                        //
       (this->selected_channel == nullptr && this->channels.size() == 1) ||  //
       (channel_name == "#multiplayer" || channel_name == "#lobby"))         //
    {
        this->switchToChannel(chan);
    }

    this->updateLayout(osu->getVirtScreenSize());

    if(this->isVisible()) {
        soundEngine->play(osu->getSkin()->s_expand);
    }
}

void Chat::addMessage(std::string channel_name, const ChatMessage &msg, bool mark_unread) {
    const auto *user = BANCHO::User::get_user_info(msg.author_id);
    const bool chatter_is_moderator = (msg.author_id == 0) ||  // system message
                                      (user->privileges & Privileges::MODERATOR);

    auto ignore_list = SString::split(cv::chat_ignore_list.getString(), ' ');
    auto msg_words = SString::split(msg.text, ' ');
    if(!chatter_is_moderator) {
        for(auto &word : msg_words) {
            for(const auto ignored : ignore_list) {
                if(ignored.empty()) continue;

                if(SString::to_lower(word) == SString::to_lower(ignored)) {
                    // Found a word we don't want - don't print the message
                    return;
                }
            }
        }
    }

    bool should_highlight = false;
    auto highlight_list = SString::split(cv::chat_highlight_words.getString(), ' ');
    for(auto &word : msg_words) {
        if(chatter_is_moderator && word == "@everyone") {
            should_highlight = true;
            break;
        }

        for(const auto highlight : highlight_list) {
            if(highlight.empty()) continue;
            if(SString::to_lower(word) == SString::to_lower(highlight)) {
                should_highlight = true;
                break;
            }
        }
    }
    if(should_highlight) {
        // TODO: highlight message
        auto notif = tformat("{} mentioned you in {}", msg.author_name, channel_name);
        ui->getNotificationOverlay()
            ->addToast(
                std::move(notif), CHAT_TOAST, [channel_name] { ui->getChat()->openChannel(channel_name); },
                ToastElement::TYPE::CHAT)
            .detach();
    }

    bool is_pm = msg.author_id != 0 && channel_name[0] != '#' && msg.author_name != BanchoState::get_username();
    if(is_pm) {
        // If it's a PM, the channel title should be the one who sent the message
        channel_name = msg.author_name;

        if(cv::chat_notify_on_dm.getBool()) {
            auto notif = tformat("{} sent you a message", msg.author_name);
            ui->getNotificationOverlay()
                ->addToast(
                    std::move(notif), CHAT_TOAST, [channel_name] { ui->getChat()->openChannel(channel_name); },
                    ToastElement::TYPE::CHAT)
                .detach();
        }
        if(cv::chat_ping_on_mention.getBool()) {
            // Yes, osu! really does use "match-start.wav" for when you get pinged
            // XXX: Use it as fallback, allow neomod-targeting skins to have custom ping sound
            soundEngine->play(osu->getSkin()->s_match_start);
        }
    }

    const bool mentioned =
        (msg.author_id != BanchoState::get_uid()) && SString::contains_ncase(msg.text, BanchoState::get_username());
    if(mentioned && cv::chat_notify_on_mention.getBool()) {
        auto notif = tformat("You were mentioned in {:s}", channel_name);
        ui->getNotificationOverlay()
            ->addToast(
                std::move(notif), CHAT_TOAST, [channel_name] { ui->getChat()->openChannel(channel_name); },
                ToastElement::TYPE::CHAT)
            .detach();
    }
    if(mentioned && cv::chat_ping_on_mention.getBool()) {
        // Yes, osu! really does use "match-start.wav" for when you get pinged
        // XXX: Use it as fallback, allow neomod-targeting skins to have custom ping sound
        soundEngine->play(osu->getSkin()->s_match_start);
    }

    const bool pinged = cv::chat_ping_on_mention.getBool() && (is_pm || mentioned);
    if(!pinged && this->isVisible() && cv::chat_sound_on_message.getBool() && msg.author_id != 0 &&
       msg.author_id != BanchoState::get_uid()) {
        soundEngine->play(osu->getSkin()->s_message_received);
    }

    this->addChannel(channel_name);
    for(auto chan : this->channels) {
        if(chan->name != channel_name) continue;
        chan->messages.push_back(msg);
        chan->add_message(msg);

        if(mark_unread) {
            chan->read = false;
            if(chan == this->selected_channel) {
                this->mark_as_read(chan);

                // Update ticker
                if(msg.author_name != BanchoState::get_username()) {
                    auto screen = osu->getVirtScreenSize();
                    this->ticker_tms = engine->getTime();
                    this->ticker->messages.clear();
                    this->ticker->messages.push_back(msg);
                    this->ticker->add_message(msg);
                    this->updateTickerLayout(screen);
                }
            } else {
                this->updateButtonLayout(this->getSize());
            }
        }

        if(chan->messages.size() > 100) {
            chan->messages.erase(chan->messages.begin());
        }

        break;
    }

    if(is_pm && this->away_msg.length() > 0) {
        Packet packet;
        packet.id = OUTP_SEND_PRIVATE_MESSAGE;

        packet.write_string(BanchoState::get_username());
        packet.write_string(this->away_msg);
        packet.write_string(msg.author_name);
        packet.write<i32>(BanchoState::get_uid());
        BANCHO::Net::send_packet(packet);

        // Server doesn't echo the message back
        this->addMessage(channel_name,
                         ChatMessage{
                             .tms = time(nullptr),
                             .author_id = BanchoState::get_uid(),
                             .author_name = BanchoState::get_username(),
                             .text = this->away_msg,
                         },
                         false);
    }
}

void Chat::addSystemMessage(std::string msg) {
    this->addMessage(this->selected_channel->name, ChatMessage{
                                                       .tms = time(nullptr),
                                                       .author_id = 0,
                                                       .author_name = {},
                                                       .text = std::move(msg),
                                                   });
}

void Chat::removeChannel(std::string_view channel_name) {
    auto it = Mc::ranges::find(this->channels, channel_name, &ChatChannel::name);
    if(it == this->channels.end()) return;

    ChatChannel *chan = *it;
    this->channels.erase(it);
    if(this->selected_channel == chan) {
        this->selected_channel = nullptr;
        if(!this->channels.empty()) {
            this->switchToChannel(this->channels[0]);
        }
    }

    delete chan;
    this->updateButtonLayout(this->getSize());
}

void Chat::updateLayout(vec2 newResolution) {
    this->input_box_height = 30.f * Osu::getUIScale();
    this->button_height = 26.f * Osu::getUIScale();

    this->updateTickerLayout(newResolution);

    // We don't want to update while the chat is hidden, to avoid lagspikes during gameplay
    if(!this->bVisible) {
        this->layout_update_scheduled = true;
        return;
    }

    // In the lobby and in multi rooms don't take the full horizontal width to allow for cleaner UI designs.
    if(this->isSmallChat()) {
        newResolution.x = Chat::getSmallChatWidth(newResolution);
    }

    this->setSize(newResolution);

    const float chat_w = newResolution.x;
    const float chat_h = std::round(newResolution.y * 0.3f) - this->input_box_height;
    const float chat_y = newResolution.y - (chat_h + this->input_box_height);
    for(auto chan : this->channels) {
        chan->updateLayout(vec2{0.f, chat_y}, vec2{chat_w, chat_h});
    }

    this->input_box->setPos(vec2{0.f, chat_y + chat_h});
    this->input_box->setSize(vec2{chat_w, this->input_box_height});

    if(this->selected_channel == nullptr && !this->channels.empty()) {
        this->selected_channel = this->channels[0];
        this->selected_channel->read = true;
    }

    this->updateButtonLayout(newResolution);
    this->updateButtonLayout(newResolution);  // idk
    this->layout_update_scheduled = false;
}

void Chat::updateButtonLayout(vec2 screen) {
    const f32 dpiScale = Osu::getUIScale();
    const f32 space = 20.f * dpiScale;
    const f32 border = 2.f * dpiScale;
    const f32 initial_x = border;
    f32 total_x = initial_x;

    Mc::ranges::sort(this->channels, [](ChatChannel *a, ChatChannel *b) { return a->name < b->name; });

    // the sort button keeps the right end of the first row: the channels (and the join button) wrap before it
    this->user_sort_btn->setText(cv::chat_userlist_sort.getInt() == 1 ? _("Users by rank") : _("Users by name"));
    const f32 sort_width = chat_font->getStringWidth(this->user_sort_btn->getText()) + space + border;
    const f32 wrap_x =
        screen.x - space - (this->user_sort_btn->isVisible() ? sort_width + this->button_height + border : 0.f);

    // Look, I really tried. But for some reason setPos() doesn't work until we change
    // the screen resolution once. So I'll just compute absolute position manually.
    f32 button_container_height = this->button_height + border;
    for(auto chan : this->channels) {
        UIButton *btn = chan->btn;
        const f32 button_width = chat_font->getStringWidth(btn->getText()) + space;

        // Wrap channel buttons
        if(total_x + button_width > wrap_x) {
            total_x = initial_x;
            button_container_height += this->button_height;
        }

        total_x += button_width;
    }

    const float chat_y = std::round(screen.y * 0.7f);
    float total_y = 0.f;
    total_x = initial_x;
    for(auto chan : this->channels) {
        UIButton *btn = chan->btn;
        float button_width = chat_font->getStringWidth(btn->getText()) + space;

        // Wrap channel buttons
        if(total_x + button_width > wrap_x) {
            total_x = initial_x;
            total_y += this->button_height;
        }

        btn->setPos(total_x, chat_y - button_container_height + total_y);
        btn->onResized();
        // Buttons are drawn a bit smaller than they should, so we up the size here
        btn->setSize(button_width + border, this->button_height + border);

        if(this->selected_channel->name == btn->getText()) {
            btn->setColor(rgb(0xc9c9c9));
        } else {
            if(chan->read) {
                btn->setColor(rgb(0x20265e));
            } else {
                btn->setColor(rgb(0x677abc));
            }
        }

        total_x += button_width;
    }

    this->join_channel_btn->setPos(total_x, chat_y - button_container_height + total_y);
    this->join_channel_btn->onResized();
    this->join_channel_btn->setSize(button_container_height, button_container_height);

    this->user_sort_btn->setPos(screen.x - sort_width - border, chat_y - button_container_height);
    this->user_sort_btn->onResized();
    this->user_sort_btn->setSize(sort_width, this->button_height + border);

    this->button_container->setPos(0, chat_y - button_container_height);
    this->button_container->setSize(screen.x, button_container_height);

    // Update user list here, since we'll size it based on chat console height (including buttons)
    this->updateUserList();
}

void Chat::updateTickerLayout(vec2 screen) {
    this->ticker->updateLayout(vec2{0.f, 0.f}, screen);

    f32 h = this->ticker->ui->getScrollSize().y + 5.f * Osu::getUIScale();
    this->ticker->ui->setPos(vec2{0.f, screen.y - h});
    this->ticker->ui->setSize(vec2{screen.x, h});
}

void Chat::updateUserList() {
    // We don't want to update while the chat is hidden, to avoid lagspikes during gameplay
    if(!this->bVisible ||
       this->in_userlist_update /* FIXME: recursively calling updateUserList when creating UserCard2s */) {
        this->userlist_update_scheduled = true;
        return;
    }

    this->in_userlist_update = true;
    this->userlist_update_scheduled = false;

    // XXX: don't use SongBrowser::getUIScale
    auto card_size = vec2{SongBrowser::getUIScale(320), SongBrowser::getUIScale(75)};

    auto size = this->getSize();
    size.y = this->button_container->getPos().y;
    this->user_list->setSize(size);

    const f32 MARGIN = 10.f;
    const f32 INITIAL_MARGIN = MARGIN * 1.5;
    f32 total_x = INITIAL_MARGIN;
    f32 total_y = INITIAL_MARGIN;

    // XXX: Optimize so fps doesn't halve when F9 is open
    //      (still not optimal, but not as bad anymore)

    std::vector<const UserInfo *> sorted_users;
    for(const auto &pair : BANCHO::User::online_users) {
        if(pair.second->user_id != 0) {
            sorted_users.push_back(pair.second);
        }
    }

    // Intentionally not calling this->user_list->invalidate(), because that would affect scroll position/animation
    auto old_card_elems_copy = this->user_list->container.getElements();
    this->user_list->container.invalidate();  // clear scrollview container elements and rebuild

    // FIXME: dumb to sort this every time, can cause pop-in and jarring reshuffling in f9 menu buttons
    Mc::ranges::sort(sorted_users, SString::alnum_comp, [](const UserInfo *ui) { return ui->name; });
    if(cv::chat_userlist_sort.getInt() == 1) {
        // unranked users (rank 0) go last
        Mc::ranges::stable_sort(sorted_users, {}, [](const UserInfo *ui) { return (u32)(ui->global_rank - 1); });
    }

    for(const auto *user : sorted_users) {
        if(total_x + card_size.x + MARGIN > size.x) {
            total_x = INITIAL_MARGIN;
            total_y += card_size.y + MARGIN;
        }

        UserCard2 *card = nullptr;
        // super overkill lazy hack
        if(auto old_card_it = Mc::ranges::find_if(
               old_card_elems_copy,
               [user](const CBaseUIElement *card) { return static_cast<const UserCard2 *>(card)->info == user; });
           old_card_it != old_card_elems_copy.end()) {
            card = static_cast<UserCard2 *>(*old_card_it);

            card->update_userid(user->user_id);

            // remove it so we don't delete it later (moved into container)
            old_card_elems_copy.erase(old_card_it);
        } else {
            card = new UserCard2(user->user_id);
        }

        card->setSize(card_size);
        card->setPos(total_x, total_y);
        card->setVisible(false);

        this->user_list->container.addBaseUIElement(card);

        // Only display the card if we have presence data
        // (presence data is only fetched *after* UserCard2 is initialized)
        if(user->has_presence) {
            card->setVisible(true);
            total_x += card_size.x + MARGIN * 1.5;  // idk why margin is bogged
        }
    }

    this->user_list->setScrollSizeToContent();

    // delete any excess items in the container
    for(auto *card : old_card_elems_copy) {
        SAFE_DELETE(card);
    }

    // recursion prevention
    this->in_userlist_update = false;
}

void Chat::join(std::string_view channel_name) {
    // XXX: Open the channel immediately, without letting the user send messages in it.
    //      Would require a way to signal if a channel is joined or not.
    //      Would allow to keep open the tabs of the channels we got kicked out of.
    Packet packet;
    packet.id = OUTP_CHANNEL_JOIN;
    packet.write_string(channel_name);
    BANCHO::Net::send_packet(packet);
}

void Chat::leave(std::string_view channel_name) {
    const bool send_leave_packet =
        (channel_name[0] == '#') && !(channel_name == "#lobby" || channel_name == "#multiplayer");

    if(send_leave_packet) {
        Packet packet;
        packet.id = OUTP_CHANNEL_PART;
        packet.write_string(channel_name);
        BANCHO::Net::send_packet(packet);
    }

    this->removeChannel(channel_name);

    soundEngine->play(osu->getSkin()->s_close_chat_tab);
}

void Chat::send_message(std::string_view msg) {
    Packet packet;
    packet.id = this->selected_channel->name[0] == '#' ? OUTP_SEND_PUBLIC_MESSAGE : OUTP_SEND_PRIVATE_MESSAGE;

    packet.write_string(BanchoState::get_username());
    packet.write_string(msg);
    packet.write_string(this->selected_channel->name);
    packet.write<i32>(BanchoState::get_uid());
    BANCHO::Net::send_packet(packet);

    // Server doesn't echo the message back
    this->addMessage(this->selected_channel->name,
                     ChatMessage{
                         .tms = time(nullptr),
                         .author_id = BanchoState::get_uid(),
                         .author_name = BanchoState::get_username(),
                         .text{msg},
                     },
                     false);
}

void Chat::onDisconnect() {
    for(auto chan : this->channels) {
        delete chan;
    }
    this->channels.clear();

    for(const auto &[_, chan] : BanchoState::chat_channels) {
        delete chan;
    }
    BanchoState::chat_channels.clear();

    this->selected_channel = nullptr;
    this->updateLayout(osu->getVirtScreenSize());

    this->updateVisibility();
}

void Chat::onResolutionChange(vec2 newResolution) { this->updateLayout(newResolution); }

bool Chat::isSmallChat() {
    if(ui->getRoomScreen() == nullptr || ui->getLobby() == nullptr || ui->getSongBrowser() == nullptr) return false;
    bool sitting_in_room = ui->getRoomScreen()->isVisible() && !ui->getSongBrowser()->isVisible() &&
                           !BanchoState::is_playing_a_multi_map();
    bool sitting_in_lobby = ui->getLobby()->isVisible();
    return sitting_in_room || sitting_in_lobby;
}

f32 Chat::getSmallChatWidth(vec2 resolution) {
    // the panel gets 40% of the screen and grows up to 55% to fit its buttons
    const f32 panel_width = Mc::min(Mc::max(resolution.x * 0.4f, 360.f * Osu::getUIScale()), resolution.x * 0.55f);
    return std::round(resolution.x - panel_width);
}

bool Chat::isVisibilityForced() {
    bool is_forced = this->isSmallChat();
    if(is_forced != this->visibility_was_forced) {
        // Chat width changed: update the layout now
        this->visibility_was_forced = is_forced;
        this->updateLayout(osu->getVirtScreenSize());
    }
    return is_forced;
}

void Chat::updateVisibility() {
    // the user list closes with the user's chat, so the lobby/room's forced-open chat doesn't bring it back
    if(!this->user_wants_chat) this->user_list->setVisible(false);
    if(this->user_sort_btn->isVisible() != this->user_list->isVisible()) {
        // (the channel buttons make room for it)
        this->user_sort_btn->setVisible(this->user_list->isVisible());
        this->updateLayout(osu->getVirtScreenSize());
    }

    // the gameplay modselector doesn't dim the screen, and Osu's in-play F1 toggle is off while chat is visible
    auto *modselector = ui->getModSelector();
    const bool force_hide = Osu::isDiscordActivity() || !BanchoState::is_online() ||
                            ui->getOptionsOverlay()->isVisible() ||
                            (modselector->isVisible() && modselector->isInCompactMode());
    if(force_hide) {
        if(this->isVisible()) this->setVisible(false);
        return;
    }

    const auto *map_iface = osu->getMapInterface();
    const bool hide_while_clicking_circles =                                           //
        cv::chat_auto_hide.getBool() &&                                                // if auto-hide is enabled
        !(BanchoState::is_playing_a_multi_map() && !map_iface->all_players_loaded) &&  // not while waiting for players
        !(cv::mod_autoplay.getBool() || (cv::mod_autopilot.getBool() && cv::mod_relax.getBool()) ||
          map_iface->isWatching()) &&  // not "spectating" (or equivalent)
        (osu->isInPlayMode() && !map_iface->isInSkippableSection() &&
         !ui->getPauseOverlay()->isVisible());  // is playing and not in a skippable section

    if(hide_while_clicking_circles) {
        this->setVisible(false);
    } else if(this->isVisibilityForced()) {
        this->setVisible(true);
    } else {
        this->setVisible(this->user_wants_chat);
    }
}

CBaseUIContainer *Chat::setVisible(bool visible) {
    if(visible == this->bVisible) return this;

    soundEngine->play(osu->getSkin()->s_click_button);

    if(visible && !BanchoState::is_online()) {
        ui->getNotificationOverlay()->addNotification(_("You must log in to chat!"));
        ui->getOptionsOverlay()->askForLoginDetails();
        return this;
    }

    this->bVisible = visible;
    if(visible) {
        ui->getOptionsOverlay()->setVisible(false);
        this->fAnimation.set(1.0f, 0.25f * (1.0f - this->fAnimation), anim::QuartOut);

        if(this->selected_channel != nullptr && !this->selected_channel->read) {
            this->mark_as_read(this->selected_channel);
        }

        // flush updates that were deferred while hidden, so stale user cards don't show up for a frame
        if(this->layout_update_scheduled) {
            this->updateLayout(osu->getVirtScreenSize());
        }
        if(this->userlist_update_scheduled) {
            this->updateUserList();
        }
    } else {
        this->fAnimation.set(0.0f, 0.25f * this->fAnimation, anim::QuadOut);
    }

    return this;
}

bool Chat::isMouseInUserList() { return this->user_list->isVisible() && this->user_list->isMouseInside(); }

bool Chat::isMouseInChat() {
    return this->selected_channel &&  //
           (this->input_box->isMouseInside() || this->selected_channel->ui->isMouseInside());
}

bool Chat::isMouseInside() {
    // the child/region checks are all within the chat panel, so they already imply the screen rect;
    // don't also require the screen's own bMouseInside, which the dispatcher does not set for a
    // clickthrough container that loses the top-most hover resolution to its own children
    return this->isVisible() &&
           (this->button_container->isMouseInside() || this->isMouseInChat() || this->isMouseInUserList());
}

void Chat::askWhatChannelToJoin(CBaseUIButton * /*btn*/) {
    // XXX: Could display nicer UI with full channel list (chat_channels in Bancho.cpp)
    this->joinPrompt = ui->getPromptOverlay()->prompt(_("Type in the channel you want to join (e.g. '#osu'):"),
                                                      SA::MakeDelegate<&Chat::join>(this));
}
