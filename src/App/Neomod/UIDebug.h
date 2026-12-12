#pragma once
// Copyright (c)  2026, WH, All rights reserved.
#include "noinclude.h"
#include "Registration.h"

#include <string>
#include <string_view>

class UIScreen;
struct UI;

// for debugging
class UIDebug final {
    NOCOPY_NOMOVE(UIDebug);

   public:
    UIDebug() = delete;
    UIDebug(UI* ui_parent);
    ~UIDebug();

    void setScreenByName(std::string_view screenGetterNameWithoutGet);
    [[nodiscard]] UIScreen* findScreenByName(std::string_view lowerName) const;
    void debugDumpScreens();
    void debugDumpElements(std::string_view screenName);
    void debugAssert(std::string_view args);
    void debugWait(std::string_view args);
    void debugPrompt(std::string_view msg);
    void debugFakeOnline(std::string_view arg);
    void debugFakeRoom(std::string_view arg);
    void debugChatMessage(std::string_view args);
    void debugFocus(std::string_view arg);
    void debugDrop(std::string_view path);
    void debugTestPlay(std::string_view startMS);

   private:
    // a ui_assert check: whether it holds, and what it compared
    struct Check {
        bool ok;
        std::string what;
    };
    [[nodiscard]] Check check(std::string_view args) const;

    UI* m_ui;
    Mc::Registration m_prompt;
    Mc::Registration m_wait;
};