#pragma once
// Copyright (c) 2024, kiwec, All rights reserved.

#include "CBaseUIScrollView.h"
#include "CBaseUITextbox.h"
#include "Registration.h"
#include "RingBuffer.h"
#include "UIScreen.h"

class CBaseUIButton;
class McFont;
class Chat;
class ChatLogView;
class UIButton;
class UserCard2;

struct ChatMessage final {
    i64 tms;  // unix timestamp in seconds
    i32 author_id;
    std::string author_name;
    std::string text;
};

struct ChatChannel final {
    NOCOPY_NOMOVE(ChatChannel)
   public:
    ChatChannel(Chat *chat, std::string name_arg);
    ~ChatChannel();

    Chat *chat;
    ChatLogView *ui;
    UIButton *btn;
    std::string name;
    Mc::RingBuffer<ChatMessage> messages;
    float y_total{.0f};
    bool read = true;

    void add_message(ChatMessage msg);
    void updateLayout(vec2 pos, vec2 size);
    void onChannelButtonClick(CBaseUIButton *btn);
};

class Chat final : public UIScreen {
    NOCOPY_NOMOVE(Chat)
   public:
    Chat();
    ~Chat() override;

    void draw() override;
    void drawTicker();
    void tick() override;
    void updateInput(CBaseUIEventCtx &c) override;
    void onKeyDown(KeyboardEvent &e) override;
    void onKeyUp(KeyboardEvent &e) override;
    [[nodiscard]] CBaseUIElement *getTextTarget(CBaseUIElement *focus) override;
    void onResolutionChange(vec2 newResolution) override;

    bool isMouseInside() override;
    bool isMouseInChat();
    bool isMouseInUserList();

    void mark_as_read(ChatChannel *chan);
    void switchToChannel(ChatChannel *chan);
    void addChannel(std::string_view channel_name, bool switch_to = false);
    void openChannel(std::string_view channel_name);
    void addMessage(std::string channel_name, const ChatMessage &msg, bool mark_unread = true);
    void addSystemMessage(std::string msg);
    void removeChannel(std::string_view channel_name);
    void updateLayout(vec2 newResolution);
    void updateButtonLayout(vec2 screen);
    void updateTickerLayout(vec2 screen);
    void updateUserList();

    void join(std::string_view channel_name);
    void leave(std::string_view channel_name);
    void handle_command(std::string_view msg);
    void send_message(std::string_view msg);
    void onDisconnect();

    CBaseUIContainer *setVisible(bool visible) override;
    bool isSmallChat();
    // The chat width when the lobby or a multi room panel takes the right side of the screen
    static f32 getSmallChatWidth(vec2 resolution);
    bool isVisibilityForced();
    void updateVisibility();

    void askWhatChannelToJoin(CBaseUIButton *btn);
    UIButton *join_channel_btn;
    UIButton *user_sort_btn;

    ChatChannel *selected_channel = nullptr;
    std::vector<ChatChannel *> channels;
    CBaseUIContainer *button_container;
    CBaseUITextbox *input_box;

    CBaseUIScrollView *user_list;

    AnimFloat fAnimation;
    bool user_wants_chat = false;
    bool visibility_was_forced = false;
    bool layout_update_scheduled = false;
    bool userlist_update_scheduled = false;
    bool in_userlist_update = false;

    f32 input_box_height = 30.f;
    f32 button_height = 26.f;

    std::string away_msg;
    Mc::Registration joinPrompt;
    std::string tab_completion_prefix;
    std::string tab_completion_match;

    ChatChannel *ticker = nullptr;
    f64 ticker_tms = 0.0;
};
