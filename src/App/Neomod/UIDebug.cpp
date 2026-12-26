// Copyright (c)  2026, WH, All rights reserved.
#include "UIDebug.h"
#include "ContainerRanges.h"
#include "UI.h"
#include "UIScreen.h"

#include "ConVar.h"
#include "ConVarHandler.h"
#include "MakeDelegateWrapper.h"

#include "CBaseUILabel.h"
#include "CBaseUIList.h"
#include "CBaseUIScrollView.h"
#include "CBaseUIStyledButton.h"
#include "CBaseUIStyledLabel.h"
#include "CBaseUITextbox.h"
#include "PromptOverlay.h"
#include "UISearchOverlay.h"
#include "Parsing.h"
#include "SString.h"
#include "Bancho.h"
#include "BanchoUsers.h"
#include "Chat.h"
#include "Logging.h"
#include "Mouse.h"
#include "Engine.h"
#include "Environment.h"
#include "Osu.h"
#include "Skin.h"
#include "SongBrowser.h"
#include "CarouselData.h"
#include "BeatmapInterface.h"
#include "GameplayJudge.h"
#include "HitObjects.h"
#include "Database.h"
#include "BeatmapInstaller.h"
#include "MapExporter.h"
#include "AsyncIOHandler.h"
#include "BatchDiffCalc.h"
#include "DatabaseBeatmap.h"
#include "Graphics.h"
#include "Keyboard.h"
#include "TextInput.h"
#include "NeomodEnvInterop.h"
#include "ConsoleReader.h"
#include "Span.h"

#include <array>
#include <cmath>
#include <ctime>
#include <string>

namespace cv {
// callbacks only set after initialized
// for debugging/testing
static ConVar set_active_ui_screen("set_active_ui_screen", CLIENT | NOLOAD | NOSAVE);
static ConVar ui_screens_cmd("ui_screens", CLIENT | NOLOAD | NOSAVE);
static ConVar ui_dump_cmd("ui_dump", CLIENT | NOLOAD | NOSAVE);
static ConVar ui_assert_cmd("ui_assert", CLIENT | NOLOAD | NOSAVE);
static ConVar ui_wait_cmd("ui_wait", CLIENT | NOLOAD | NOSAVE);
static ConVar ui_mouse_to_cmd("ui_mouse_to", CLIENT | NOLOAD | NOSAVE);
static ConVar ui_prompt_cmd("ui_prompt", CLIENT | NOLOAD | NOSAVE);
static ConVar debug_fake_online_cmd("debug_fake_online", CLIENT | NOLOAD | NOSAVE);
static ConVar debug_fake_room_cmd("debug_fake_room", CLIENT | NOLOAD | NOSAVE);
static ConVar debug_chat_message_cmd("debug_chat_message", CLIENT | NOLOAD | NOSAVE);
static ConVar debug_focus_cmd("debug_focus", CLIENT | NOLOAD | NOSAVE);
static ConVar debug_drop_cmd("debug_drop", CLIENT | NOLOAD | NOSAVE);
static ConVar debug_test_play_cmd("debug_test_play", CLIENT | NOLOAD | NOSAVE);
}  // namespace cv

UIScreen *UIDebug::findScreenByName(std::string_view lowerName) const {
    if(lowerName == "changelog"sv) lowerName = "aboutscreen";  // alias (old name)
    for(size_t i = 0; i < UI::SCREEN_NAMES.size(); ++i) {
        if(UI::SCREEN_NAMES[i] == lowerName) return m_ui->screens[i];
    }
    return nullptr;
}

void UIDebug::setScreenByName(std::string_view screenGetterNameWithoutGet) {
    const std::string lowerName = SString::to_lower(screenGetterNameWithoutGet);
    UIScreen *toSet = (lowerName == "dummy"sv) ? nullptr : this->findScreenByName(lowerName);

    if(toSet) {
        m_ui->setScreen(toSet);
    } else {
        debugLog("Invalid screen {}", screenGetterNameWithoutGet);
    }
}

namespace {
void dumpElementTree(CBaseUIElement *e, int depth) {
    const McRect &r = e->getRect();
    logRaw("{:{}}{} rect=({},{},{},{}) vis={:d} act={:d} busy={:d} en={:d} hover={:d}", "", depth * 2,
           CBaseUIDebug::elemName(e), (int)r.getX(), (int)r.getY(), (int)r.getWidth(), (int)r.getHeight(),
           e->isVisible(), e->isActive(), e->isBusy(), e->isEnabled(), e->isMouseInside());
    for(auto *c : e->getAllChildren()) dumpElementTree(c, depth + 1);
}

CBaseUIElement *findElementByName(CBaseUIElement *e, std::string_view name) {
    if(CBaseUIDebug::elemName(e) == name) return e;
    for(auto *c : e->getAllChildren()) {
        if(auto *found = findElementByName(c, name)) return found;
    }
    return nullptr;
}
}  // namespace

CBaseUIElement *UIDebug::findElement(std::string_view name) const {
    if(CBaseUIElement *screen = this->findScreenByName(SString::to_lower(name))) return screen;
    for(auto *screen : m_ui->screens) {
        if(auto *found = findElementByName(screen, name)) return found;
    }
    for(auto *overlay : m_ui->extra_overlays) {
        if(auto *found = findElementByName(overlay, name)) return found;
    }
    return findElementByName(engine->getGUI(), name);
}

void UIDebug::debugDumpScreens() {
    logRaw("==== UI SCREENS frame={} ====", engine->getFrameCount());
    logRaw("engineScreen={} gResolution={} virtScreen={} mousePos={} mouseViewport={}", engine->getScreenSize(),
           g->getResolution(), osu->getVirtScreenSize(), mouse->getPos(), mouse->getAppViewport());
    // flags: M = modal, C = closeOnScreenSwitch
    for(size_t i = 0; i < m_ui->screens.size(); ++i) {
        auto *s = m_ui->screens[i];
        logRaw("[{:2}] {:<22} visible={:d} active_screen={:d} flags={}{}", i, UI::SCREEN_NAMES[i],
               s ? s->isVisible() : false, s == m_ui->active_screen, (s && s->isModal()) ? 'M' : '-',
               (s && s->closesOnScreenSwitch()) ? 'C' : '-');
    }
    for(size_t i = 0; i < m_ui->extra_overlays.size(); ++i) {
        auto *o = m_ui->extra_overlays[i];
        logRaw("[ov{}] {} visible={:d} flags={}{}", i, CBaseUIDebug::elemName(o), o->isVisible(),
               o->isModal() ? 'M' : '-', o->closesOnScreenSwitch() ? 'C' : '-');
    }
    std::string order;
    for(size_t li = 0; li < UI::NUM_SCREENS; ++li) {
        if(li == UI::EXTRAS_SPLICE) order += "[extra_overlays] < ";
        order += UI::SCREEN_NAMES[UI::LAYER_ORDER[li]];
        if(li + 1 < UI::NUM_SCREENS) order += " < ";
    }
    logRaw("layer order (bottom->top): {}", order);
    logRaw("==== END UI SCREENS ====");
}

void UIDebug::debugDumpElements(std::string_view screenName) {
    std::string lowerName = SString::to_lower(screenName);
    SString::trim_inplace(lowerName);
    if(lowerName == "engine"sv) {
        // the engine gui root (console, profiler) lives outside the screen table
        logRaw("==== UI DUMP engine frame={} ====", engine->getFrameCount());
        dumpElementTree(engine->getGUI(), 0);
        logRaw("==== END UI DUMP ====");
        return;
    }
    UIScreen *screen = lowerName.empty() ? m_ui->active_screen : this->findScreenByName(lowerName);
    if(!screen) {
        logRaw("ui_dump: unknown screen '{}'", screenName);
        return;
    }
    logRaw("==== UI DUMP {} frame={} ====", lowerName.empty() ? "<active>"sv : std::string_view{lowerName},
           engine->getFrameCount());
    dumpElementTree(screen, 0);
    logRaw("==== END UI DUMP ====");
}

UIDebug::Check UIDebug::check(std::string_view args) const {
    // ui_assert <exists|visible|hovered|active|screen_active> <name> <0|1>
    // ui_assert text <name> <expected>
    // ui_assert convar <name> <expected>
    // ui_assert mouse_at <x> <y> <tolerance>
    // ui_assert os_cursor <visible|clipped> <0|1>
    // ui_assert clipboard <expected>
    // ui_assert map <file|root|md5|offset|background> <expected>
    // ui_assert sets <count>
    // ui_assert carousel <rows>
    // ui_assert play finished <count>
    // ui_assert play state <none|waiting|paused|playing>
    // ui_assert skin samples <count>
    // ui_assert text_target <name|none>
    // ui_assert <io busy|skin loading|stars calculating|installs pending|exports pending> <0|1>
    auto parts = SString::split(args, ' ');
    std::erase_if(parts, [](std::string_view p) { return p.empty(); });

    if(!parts.empty() && SString::to_lower(parts[0]) == "clipboard"sv) {
        // the rest of the line, with \n standing for a newline and \s for a space (one at the line end is cut off)
        const auto textStart = args.find(' ');
        std::string expected{textStart == std::string_view::npos ? std::string_view{} : args.substr(textStart + 1)};
        for(size_t pos = 0; (pos = expected.find("\\n", pos)) != std::string::npos; pos++)
            expected.replace(pos, 2, "\n");
        for(size_t pos = 0; (pos = expected.find("\\s", pos)) != std::string::npos; pos++)
            expected.replace(pos, 2, " ");
        const std::string_view actual = env->getClipBoardText();
        return {actual == expected, fmt::format("clipboard expected='{}' actual='{}'", expected, actual)};
    }

    // background work, under way or not: ui_assert <what> <0|1>, mostly for ui_wait
    static constexpr std::array<std::pair<std::string_view, bool (*)()>, 5> BUSY{{
        // a file read or write (e.g. a config save)
        {"io busy", [] { return io->isBusy(); }},
        // a skin change (a change during the load of another one waits for it)
        {"skin loading", [] { return osu->isSkinLoading(); }},
        // star ratings, for the database or what imports left to do
        {"stars calculating", [] { return BatchDiffCalc::active() || db->batch_diffcalc_pending; }},
        // an import, a copy or a maps/ folder sync (e.g. after an editor save)
        {"installs pending", [] { return osu->getBeatmapInstaller()->has_pending(); }},
        {"exports pending", [] { return osu->getMapExports()->busy(); }},
    }};
    if(parts.size() >= 3) {
        const std::string what = fmt::format("{} {}", SString::to_lower(parts[0]), parts[1]);
        if(const auto it = Mc::ranges::find(BUSY, std::string_view{what}, &decltype(BUSY)::value_type::first);
           it != BUSY.end()) {
            const bool expected = Parsing::strto<int>(parts[2]) != 0;
            const bool actual = it->second();
            return {actual == expected, fmt::format("{} expected={:d} actual={:d}", what, expected, actual)};
        }
    }

    if(parts.size() >= 3 && SString::to_lower(parts[0]) == "map"sv) {
        // the selected difficulty's .osu file name (the rest of the line), root (maps, or songs for osu!stable's), md5,
        // local offset, whether its background is drawn or its set's online id, "none" without a selection
        const std::string_view expected = args.substr(parts[2].data() - args.data());
        const DatabaseBeatmap *map = osu->getMapInterface()->getBeatmap();
        std::string actual{"none"};
        if(map && parts[1] == "file"sv) {
            actual = Environment::getFileNameFromFilePath(map->getFilePath());
        } else if(map && parts[1] == "root"sv) {
            actual = map->type == DatabaseBeatmap::BeatmapType::PEPPY_DIFFICULTY ? "songs" : "maps";
        } else if(map && parts[1] == "md5"sv) {
            actual = fmt::format("{}", map->getMD5());
        } else if(map && parts[1] == "offset"sv) {
            actual = fmt::to_string(map->getLocalOffset());
        } else if(map && parts[1] == "background"sv) {
            actual = fmt::to_string(int{map->getSettings().draw_background});
        } else if(map && parts[1] == "setid"sv) {
            actual = fmt::to_string(map->getSetID());
        } else if(map) {
            return {false,
                    fmt::format("map {} (unknown field, expected file|root|md5|offset|background|setid)", parts[1])};
        }
        return {actual == expected, fmt::format("map {} expected='{}' actual='{}'", parts[1], expected, actual)};
    }

    if(parts.size() >= 2 && SString::to_lower(parts[0]) == "text_target"sv) {
        // what typed text goes to (the element the os text input is on for), none without one
        const auto *target = dynamic_cast<const CBaseUIElement *>(keyboard->getTextTarget());
        const std::string_view actual = target ? target->getName() : "none"sv;
        return {actual == parts[1], fmt::format("text_target expected={} actual={}", parts[1], actual)};
    }

    if(parts.size() >= 2 && SString::to_lower(parts[0]) == "sets"sv) {
        // how many beatmapsets the database lists
        const auto expected = Parsing::strto<i32>(parts[1]);
        const auto actual = db->isFinished() ? (i32)db->getBeatmapSets().size() : -1;
        return {actual == expected, fmt::format("sets expected={} actual={}", expected, actual)};
    }

    if(!parts.empty() && SString::to_lower(parts[0]) == "carousel"sv) {
        std::string expected{parts.size() > 1 ? args.substr(parts[1].data() - args.data()) : ""sv};
        SString::trim_inplace(expected);
        std::string actual;
        if(const SongBrowser *browser = neomod::sbr::g_songbrowser) {
            for(const CarouselNode row : browser->getRows()) {
                if(!actual.empty()) actual += " | ";
                const DatabaseBeatmap *map = browser->getBeatmap(row);
                if(row.isGroup()) {
                    actual += fmt::format("<{}{}>", browser->isSelected(row) ? "*" : "",
                                          browser->getCarouselData().groups[row.idx].name);
                } else if(row.isMissingMaps()) {
                    actual += fmt::format("[{}{} missing]", browser->isSelected(row) ? "*" : "",
                                          browser->getCarouselData().groups[row.idx].downloadableMaps.size());
                } else if(row.isSet()) {
                    actual += fmt::format("{}[{}]", map->getTitle(), browser->getNeighbours(row.idx).size());
                } else {
                    actual += fmt::format("{}{}:{}",
                                          browser->isSelected(row)          ? "*"
                                          : browser->isIndependentDiff(row) ? ""
                                                                            : "+",
                                          map->getTitle(), map->getDifficultyName());
                }
            }
        }
        return {actual == expected, fmt::format("carousel expected='{}' actual='{}'", expected, actual)};
    }

    if(parts.size() >= 3 && SString::to_lower(parts[0]) == "play"sv && parts[1] == "finished"sv) {
        // how many of the played map's hitobjects are done (hit, missed or past)
        const GameplayJudge *judge = osu->getMapInterface()->getJudge();
        const auto expected = Parsing::strto<i32>(parts[2]);
        const auto actual = judge ? (i32)Mc::ranges::count(judge->getHitObjects().finished, u8{1}) : -1;
        return {actual == expected, fmt::format("play finished expected={} actual={}", expected, actual)};
    }

    if(parts.size() >= 4 && SString::to_lower(parts[0]) == "play"sv && parts[1] == "test_end"sv) {
        // where the last test play ended (its start, or the play's time F2 ended it at), within a range: the music
        // runs on the wall clock
        const auto min = Parsing::strto<i32>(parts[2]);
        const auto max = Parsing::strto<i32>(parts[3]);
        const i32 actual = osu->getMapInterface()->getTestEnd();
        return {actual >= min && actual <= max,
                fmt::format("play test_end expected={}..{} actual={}", min, max, actual)};
    }

    if(parts.size() >= 3 && SString::to_lower(parts[0]) == "play"sv && parts[1] == "state"sv) {
        // waiting: for the load or the lead-in (Escape quits instead of pausing then)
        const BeatmapInterface *map = osu->getMapInterface();
        const std::string_view actual = !osu->isInPlayMode() ? "none"sv
                                        : map->isPaused()    ? "paused"sv
                                        : map->isWaiting()   ? "waiting"sv
                                                             : "playing"sv;
        return {actual == parts[2], fmt::format("play state expected={} actual={}", parts[2], actual)};
    }

    if(parts.size() >= 3 && SString::to_lower(parts[0]) == "skin"sv && parts[1] == "samples"sv) {
        // how many sounds the skin has from a map's folder (see Skin::loadBeatmapOverride())
        const Skin *skin = osu->getSkin();
        const auto expected = Parsing::strto<i32>(parts[2]);
        const auto actual = skin ? (i32)skin->getBeatmapSamples().size() : -1;
        return {actual == expected, fmt::format("skin samples expected={} actual={}", expected, actual)};
    }

    if(parts.size() < 3) {
        return {false,
                fmt::format("ui_assert '{}' (usage: ui_assert <pred> <name> <0|1> | ui_assert mouse_at <x> <y> <tol>)",
                            args)};
    }

    const std::string pred = SString::to_lower(parts[0]);

    if(pred == "mouse_at"sv) {
        if(parts.size() < 4) {
            return {false, fmt::format("mouse_at '{}' (usage: ui_assert mouse_at <x> <y> <tol>)", args)};
        }
        const auto x = Parsing::strto<float>(parts[1]);
        const auto y = Parsing::strto<float>(parts[2]);
        const auto tol = Parsing::strto<float>(parts[3]);
        const vec2 mp = mouse->getPos();
        if(std::abs(mp.x - x) <= tol && std::abs(mp.y - y) <= tol) {
            return {true, fmt::format("mouse_at ({}, {}) actual={}", x, y, mp)};
        }
        return {false, fmt::format("mouse_at expected=({}, {}) tol={} actual={}", x, y, tol, mp)};
    }

    if(pred == "os_cursor"sv && parts[1] == "shape"sv) {
        // (in the order of CURSORTYPE)
        static constexpr std::array<std::string_view, (uSz)CURSORTYPE::CURSORTYPE_MAX> SHAPES{
            "normal", "wait", "size_h", "size_v", "size_hv", "size_vh", "text"};
        const std::string_view actual = SHAPES[(uSz)env->getCursor()];
        return {actual == parts[2], fmt::format("os_cursor shape expected={} actual={}", parts[2], actual)};
    }

    if(pred == "os_cursor"sv) {
        // the os cursor state the engine settled on (headless keeps the state without an actual cursor)
        const bool expected = Parsing::strto<int>(parts[2]) != 0;
        bool actual{};
        if(parts[1] == "visible"sv)
            actual = env->isCursorVisible();
        else if(parts[1] == "clipped"sv)
            actual = env->isCursorClipped();
        else {
            return {false, fmt::format("os_cursor {} (unknown state, expected visible|clipped|shape)", parts[1])};
        }
        return {actual == expected, fmt::format("os_cursor {} expected={:d} actual={:d}", parts[1], expected, actual)};
    }

    if(pred == "convar"sv) {
        ConVar *var = cvars().getConVarByName(parts[1]);
        if(!var) {
            return {false, fmt::format("convar {} (not found)", parts[1])};
        }
        const auto &actualVal = var->getString();
        return {actualVal == parts[2],
                fmt::format("convar {} expected='{}' actual='{}'", parts[1], parts[2], actualVal)};
    }

    const bool expected = Parsing::strto<int>(parts[2]) != 0;

    if(pred == "screen_active"sv) {
        UIScreen *screen = this->findScreenByName(SString::to_lower(parts[1]));
        if(!screen) {
            return {false, fmt::format("screen_active {} (unknown screen)", parts[1])};
        }
        const bool actual = (screen == m_ui->active_screen);
        return {actual == expected,
                fmt::format("screen_active {} expected={:d} actual={:d}", parts[1], expected, actual)};
    }

    CBaseUIElement *elem = this->findElement(parts[1]);

    if(pred == "exists"sv) {
        const bool actual = (elem != nullptr);
        return {actual == expected, fmt::format("exists {} expected={:d} actual={:d}", parts[1], expected, actual)};
    }

    if(!elem) {
        return {false, fmt::format("{} {} (element not found)", pred, parts[1])};
    }

    if(pred == "text"sv) {
        // ui_assert text <name> <expected> (the rest of the line): the text in a textbox, a label, a button or a
        // type-to-search
        const std::string_view expected = args.substr(parts[2].data() - args.data());
        std::string_view actualText;
        if(auto *tb = dynamic_cast<CBaseUITextbox *>(elem)) {
            actualText = tb->getText();
        } else if(auto *search = dynamic_cast<UISearchOverlay *>(elem)) {
            actualText = search->getSearchString();
        } else if(auto *label = dynamic_cast<CBaseUIStyledLabel *>(elem)) {
            actualText = label->getText();
        } else if(auto *plainLabel = dynamic_cast<CBaseUILabel *>(elem)) {
            actualText = plainLabel->getText();
        } else if(auto *button = dynamic_cast<CBaseUIButton *>(elem)) {
            actualText = button->getText();
        } else {
            return {false, fmt::format("text {} (not a textbox, a label, a button or a search)", parts[1])};
        }
        return {actualText == expected,
                fmt::format("text {} expected='{}' actual='{}'", parts[1], expected, actualText)};
    }

    if(pred == "rows"sv || pred == "selected"sv || pred == "cell"sv) {
        // ui_assert rows|selected <name> <count>, ui_assert cell <name> <row> <column> <expected>
        const auto *list = dynamic_cast<CBaseUIList *>(elem);
        if(!list) {
            return {false, fmt::format("{} {} (not a list)", pred, parts[1])};
        }
        if(pred == "cell"sv) {
            const uSz row = Parsing::strto<uSz>(parts[2]);
            const uSz column = parts.size() > 3 ? Parsing::strto<uSz>(parts[3]) : 0;
            // (the rest of the line)
            const std::string_view wanted =
                parts.size() > 4 ? args.substr(parts[4].data() - args.data()) : std::string_view{};
            const std::string actualText =
                row < list->getModel().getRowCount() ? list->getModel().getCellText(row, column) : "(no such row)";
            return {actualText == wanted,
                    fmt::format("cell {} {} {} expected='{}' actual='{}'", parts[1], row, column, wanted, actualText)};
        }
        const uSz wanted = Parsing::strto<uSz>(parts[2]);
        const uSz actualCount = pred == "rows"sv ? list->getModel().getRowCount() : list->getSelection().size();
        return {actualCount == wanted, fmt::format("{} {} expected={} actual={}", pred, parts[1], wanted, actualCount)};
    }

    bool actual{};
    if(pred == "visible"sv)
        actual = elem->isVisible();
    else if(pred == "hovered"sv)
        actual = elem->isMouseInside();
    else if(pred == "active"sv)
        actual = elem->isActive();
    else if(pred == "focused"sv)
        actual = elem->isFocused();
    else if(pred == "enabled"sv)
        actual = elem->isEnabled();
    else if(const auto *button = dynamic_cast<CBaseUIStyledButton *>(elem); pred == "checked"sv && button)
        actual = button->isChecked();
    else {
        return {false, fmt::format("{} {} (unknown predicate)", pred, parts[1])};
    }

    return {actual == expected, fmt::format("{} {} expected={:d} actual={:d}", pred, parts[1], expected, actual)};
}

void UIDebug::debugAssert(std::string_view args) {
    const auto [ok, what] = this->check(args);
    logRaw("UITEST {} {}", ok ? "OK" : "FAIL", what);
}

void UIDebug::debugWait(std::string_view args) {
    // ui_wait <what ui_assert takes>: the script goes on once it holds, for what happens at a time the script can't
    // know (async loads, the music clock). it fails after 30 s of wall-clock time
    const auto [ok, what] = this->check(args);
    Mc::ConsoleReader *reader = engine->getConsoleReader();
    if(ok || !reader) {
        logRaw("UITEST {} wait {}", ok ? "OK" : "FAIL", what);
        return;
    }
    m_wait = reader->holdUntil(
        [this, args = std::string{args}](bool expired) {
            const Check now = this->check(args);
            if(now.ok || expired)
                logRaw("UITEST {} wait {}{}", now.ok ? "OK" : "FAIL", now.what, now.ok ? "" : " (timed out)");
            return now.ok;
        },
        30.);
}

void UIDebug::debugMouseTo(std::string_view elementName) {
    // ui_mouse_to <name> (the rest of the line): mouse_to the middle of an element, for one whose place depends on the
    // build or the host
    CBaseUIElement *elem = this->findElement(elementName);
    if(!elem || !elem->isVisible()) {
        logRaw("UITEST FAIL ui_mouse_to {} ({})", elementName, elem ? "not visible" : "element not found");
        return;
    }
    mouse->setPos(elem->getRect().getCenter());
}

void UIDebug::debugPrompt(std::string_view msg) {
    // scripted stand-in for the (online-only) real prompt() callers; logs the response for trace asserts
    m_prompt = m_ui->promptoverlay->prompt(std::string{msg}, SA::MakeDelegate([](std::string_view response) -> void {
                                               logRaw("uiprompt response='{}'", response);
                                           }));
}

void UIDebug::debugFakeOnline(std::string_view arg) {
    // headless stand-in for the (server-dependent) login flow, so online-gated UI is testable.
    // no arg or non-"0" enables ("neomod": as on a neomod server); "0" disables.
    std::string a{arg};
    SString::trim_inplace(a);
    BanchoState::set_fake_online(a.empty() || a != "0");
    if(a == "neomod" && BanchoState::fake_online) BanchoState::initialize_neomod_server_session();
}

void UIDebug::debugFakeRoom(std::string_view arg) { BanchoState::fake_join_room(arg == "map"); }

void UIDebug::debugFocus(std::string_view arg) {
    // the window losing ("0") or getting focus, which a headless window never reports
    if(arg == "0") {
        osu->onFocusLost();
    } else {
        osu->onFocusGained();
    }
}

void UIDebug::debugDrop(std::string_view path) {
    // a file dropped on the window, which a headless window never gets
    const std::string dropped{SString::trimmed(path)};
    neomod::handle_open_requests(Mc::span{&dropped, 1});
}

void UIDebug::debugTestPlay(std::string_view startMS) {
    // a test of the selected map from a time, which the editor starts otherwise
    osu->getMapInterface()->test(Parsing::strto<i32>(SString::trimmed(startMS)));
}

void UIDebug::debugChatMessage(std::string_view args) {
    // debug_chat_message <channel> <author id> <text...>: a message as if received from the server (author 0 = a
    // system message), timestamped at a local midnight so it reads 00:00 in any time zone
    const auto channelEnd = args.find(' ');
    const auto authorEnd = channelEnd == std::string_view::npos ? channelEnd : args.find(' ', channelEnd + 1);
    if(authorEnd == std::string_view::npos) {
        logRaw("UITEST FAIL debug_chat_message '{}' (usage: debug_chat_message <channel> <author id> <text>)", args);
        return;
    }
    const auto authorId = Parsing::strto<i32>(args.substr(channelEnd + 1, authorEnd - channelEnd - 1));

    struct tm midnight{};
    midnight.tm_year = 70;
    midnight.tm_mday = 2;
    midnight.tm_isdst = -1;
    m_ui->getChat()->addMessage(
        std::string{args.substr(0, channelEnd)},
        ChatMessage{
            .tms = mktime(&midnight),
            .author_id = authorId,
            .author_name = authorId == 0 ? std::string{} : BANCHO::User::get_user_info(authorId)->name,
            .text = std::string{args.substr(authorEnd + 1)},
        });
}

UIDebug::UIDebug(UI *ui_parent) : m_ui(ui_parent) {
    cv::set_active_ui_screen.setCallback(SA::MakeDelegate<&UIDebug::setScreenByName>(this));
    cv::ui_screens_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugDumpScreens>(this));
    cv::ui_dump_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugDumpElements>(this));
    cv::ui_assert_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugAssert>(this));
    cv::ui_wait_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugWait>(this));
    cv::ui_mouse_to_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugMouseTo>(this));
    cv::ui_prompt_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugPrompt>(this));
    cv::debug_fake_online_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugFakeOnline>(this));
    cv::debug_fake_room_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugFakeRoom>(this));
    cv::debug_chat_message_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugChatMessage>(this));
    cv::debug_focus_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugFocus>(this));
    cv::debug_drop_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugDrop>(this));
    cv::debug_test_play_cmd.setCallback(SA::MakeDelegate<&UIDebug::debugTestPlay>(this));
}

UIDebug::~UIDebug() {
    for(ConVar *cmd :
        {&cv::set_active_ui_screen, &cv::ui_screens_cmd, &cv::ui_dump_cmd, &cv::ui_assert_cmd, &cv::ui_wait_cmd,
         &cv::ui_mouse_to_cmd, &cv::ui_prompt_cmd, &cv::debug_fake_online_cmd, &cv::debug_fake_room_cmd,
         &cv::debug_focus_cmd, &cv::debug_drop_cmd, &cv::debug_test_play_cmd, &cv::debug_chat_message_cmd}) {
        cmd->removeAllCallbacks();
    }
}