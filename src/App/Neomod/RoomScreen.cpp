// Copyright (c) 2024, kiwec, All rights reserved.
#include "RoomScreen.h"
#include "Algorithms.h"

#include <cmath>
#include <initializer_list>
#include <memory>
#include <utility>

#include "Logging.h"
#include "Graphics.h"
#include "SoundEngine.h"
#include "Engine.h"
#include "Environment.h"
#include "Font.h"
#include "i18n.h"
#include "Mouse.h"
#include "Keyboard.h"

#include "MusicTrack.h"
#include "Osu.h"
#include "BackgroundImageHandler.h"
#include "Bancho.h"
#include "BanchoNetworking.h"
#include "BanchoUsers.h"
#include "BeatmapInterface.h"
#include "CBaseUIContainer.h"
#include "CBaseUILabel.h"
#include "CBaseUITextbox.h"
#include "Chat.h"
#include "ContainerRanges.h"
#include "OsuConVars.h"
#include "ConVarHandler.h"
#include "Database.h"
#include "MakeDelegateWrapper.h"
#include "HUD.h"
#include "ReplayFile.h"
#include "LoadingScreen.h"
#include "Lobby.h"
#include "ModSelector.h"
#include "NotificationOverlay.h"
#include "OsuDirectScreen.h"
#include "PromptOverlay.h"
#include "RankingScreen.h"
#include "ResourceManager.h"
#include "RichPresence.h"
#include "Skin.h"
#include "SkinImage.h"
#include "SongBrowser/InfoLabel.h"
#include "SongBrowser/ScoreButton.h"
#include "SongBrowser/SongBrowser.h"
#include "SongBrowser/SongButton.h"
#include "SpectatorScreen.h"
#include "SString.h"
#include "TooltipOverlay.h"
#include "UI.h"
#include "UIAvatar.h"
#include "UIButton.h"
#include "UICheckbox.h"
#include "UIContextMenu.h"
#include "UIIconButton.h"
#include "UIUserContextMenu.h"
#include "DatabaseBeatmap.h"

using namespace flags::operators;

// pointers-to-members MSVC shenanigans
// see https://learn.microsoft.com/en-us/cpp/preprocessor/pointers-to-members?view=msvc-170

struct UIModList::ModImageList : public std::vector<SkinImage Skin::*> {};

UIModList::UIModList() : CBaseUIContainer(0, 0, 0, 0, "mod_list"), mod_images(new ModImageList()) {}
UIModList::~UIModList() = default;

void UIModList::setMods(const Replay::Mods &mods) {
    if(mods == this->mods) return;
    this->mods = mods;

    Replay::Mods temp = mods;
    // clientside nightcore
    if(cv::nightcore_enjoyer.getBool() && (temp.speed == 1.5f || temp.speed == 0.75f)) {
        temp.flags |= ModFlags::NoPitchCorrection;
    } else {
        temp.flags &= ~ModFlags::NoPitchCorrection;
    }

    this->mod_images->clear();
    Skin::getModImagesForMods(*this->mod_images, temp);

    // a speed that isn't DT/HT (those have their icons), the override sliders' values, the experimental mods
    this->names.clear();
    if(mods.speed != 1.f && mods.speed != 1.5f && mods.speed != 0.75f) {
        this->names.push_back(tformat("{:.4g}x", mods.speed));
    }
    const auto addOverride = [this](std::string_view name, f32 value, bool locked) {
        if(value < 0.f) return;
        // TRANSLATORS: an override slider's value that doesn't change with the speed, e.g. "AR 9.5 (locked)"
        this->names.push_back(locked ? tformat("{} {:.4g} (locked)", name, value)
                                     : fmt::format("{} {:.4g}", name, value));
    };
    addOverride("CS", mods.cs_override, false);
    addOverride("AR", mods.ar_override, mods.has(ModFlags::AROverrideLock));
    addOverride("OD", mods.od_override, mods.has(ModFlags::ODOverrideLock));
    addOverride("HP", mods.hp_override, false);
    for(auto &name : ScoreButton::getExtraModNamesForDisplay(mods)) {
        this->names.push_back(std::move(name));
    }
    this->names_text = SString::join(this->names, ", ");
}

void UIModList::draw() {
    g->setColor(Colors::WHITE);
    vec2 mod_pos = this->getPos();

    const auto *skin = osu->getSkin();
    float last_width = 0.f;
    for(const auto memb : *this->mod_images) {
        const SkinImage &mod_icon = skin->*memb;
        float target_height = this->getSize().y;
        float scaling_factor = target_height / mod_icon.getSize().y;
        float target_width = mod_icon.getSize().x * scaling_factor;

        vec2 fixed_pos = mod_pos;
        fixed_pos.x += (target_width / 2);
        fixed_pos.y += (target_height / 2);
        mod_icon.draw(fixed_pos, scaling_factor);

        // Overlap mods a bit, just like peppy's client does
        // TODO: check if this is right... should probably re-use the logic in RankingScreen?
        mod_pos.x += target_width * 0.6f;
        last_width = target_width;
    }

    if(this->names_text.empty()) return;

    // (past the last icon, which doesn't get overlapped)
    McFont *font = engine->getDefaultFont();
    const f32 text_x = mod_pos.x + last_width * 0.4f + (last_width > 0.f ? 10.f * Osu::getUIScale() : 0.f);
    g->pushClipRect(McRect(this->getPos(), this->getSize()));
    g->pushTransform();
    {
        g->translate(std::round(text_x), std::round(this->getPos().y + (this->getSize().y + font->getHeight()) / 2.f));
        g->drawString(font, this->names_text, TextFX{});
    }
    g->popTransform();
    g->popClipRect();
}

void UIModList::updateInput(CBaseUIEventCtx &c) {
    CBaseUIContainer::updateInput(c);
    if(!this->isMouseInside() || this->names.empty()) return;

    auto *tto = ui->getTooltipOverlay();
    tto->begin();
    for(const auto &name : this->names) {
        tto->addLine(name);
    }
    tto->end();
}

bool UIModList::isVisible() { return this->bVisible && this->mods != Replay::Mods{}; }

#define INIT_LABEL(label_name, default_text, is_big)                        \
    do {                                                                    \
        (label_name) = new CBaseUILabel(0, 0, 0, 0, "label", default_text); \
        (label_name)->setFont((is_big) ? lfont : font);                     \
        (label_name)->setSizeToContent(0, 0);                               \
        (label_name)->setDrawFrame(false);                                  \
        (label_name)->setDrawBackground(false);                             \
    } while(0)

#define ADD_ELEMENT_WITH_PADDING(element, x_padding, y_padding)  \
    do {                                                         \
        (element)->onResized();                                  \
        (element)->setSizeToContent(x_padding, y_padding);       \
        (element)->setPos(10.f * Osu::getUIScale(), settings_y); \
        this->settings->container.addBaseUIElement(element);     \
        settings_y += (element)->getSize().y;                    \
    } while(0)

#define ADD_ELEMENT(element) ADD_ELEMENT_WITH_PADDING(element, button_padding, button_padding)

#define PAD(x)                               \
    do {                                     \
        settings_y += x * Osu::getUIScale(); \
    } while(0)

RoomScreen::RoomScreen() : UIScreen() {
    this->font = engine->getDefaultFont();
    this->lfont = osu->getSubTitleFont();

    this->pauseButton = new PauseButton("pause_btn");
    this->pauseButton->setIconHeight(0.8f);
    this->addBaseUIElement(this->pauseButton);

    this->settings = new CBaseUIScrollView(0, 0, 0, 0, "room_settings");
    this->settings->setDrawFrame(false);  // it's off by 1 pixel, turn it OFF
    this->settings->setDrawBackground(true);
    this->settings->setBackgroundColor(rgba(0x000000, 0xdd));
    this->settings->setHorizontalScrolling(false);
    this->addBaseUIElement(this->settings);

    INIT_LABEL(this->room_name, _("Multiplayer room"), true);
    INIT_LABEL(this->host, _("Host: None"), false);  // XXX: make it an UIUserLabel

    INIT_LABEL(this->room_name_iptl, _("Room name"), false);
    this->room_name_ipt = new CBaseUITextbox(0, 0, this->settings->getSize().x, 40, "");
    this->room_name_ipt->setText(_("Multiplayer room"));

    this->change_password_btn = new UIButton(0, 0, 0, 0, "change_password_btn", _("Change password"));
    this->change_password_btn->setColor(rgb(0x0c7c99));
    this->change_password_btn->setUseDefaultSkin();
    this->change_password_btn->setClickCallback(SA::MakeDelegate<&RoomScreen::onChangePasswordClicked>(this));

    INIT_LABEL(this->win_condition, _("Win condition: Score"), false);
    this->change_win_condition_btn = new UIButton(0, 0, 0, 0, "change_win_condition_btn", _("Win condition: Score"));
    this->change_win_condition_btn->setColor(rgb(0x00d900));
    this->change_win_condition_btn->setUseDefaultSkin();
    this->change_win_condition_btn->setClickCallback(SA::MakeDelegate<&RoomScreen::onChangeWinConditionClicked>(this));

    INIT_LABEL(map_label, _("Beatmap"), true);
    this->select_map_btn = new UIButton(0, 0, 0, 0, "select_map_btn", _("Select map"));
    this->select_map_btn->setColor(rgb(0x0c7c99));
    this->select_map_btn->setUseDefaultSkin();
    this->select_map_btn->setClickCallback(SA::MakeDelegate<&RoomScreen::onSelectMapClicked>(this));
    this->online_maps_btn = new UIButton(0, 0, 0, 0, "online_maps_btn", _("Download maps"));
    this->online_maps_btn->setColor(rgb(0x0c7c99));
    this->online_maps_btn->setUseDefaultSkin();
    this->online_maps_btn->setClickCallback(SA::MakeDelegate<&RoomScreen::onDownloadMapsClicked>(this));

    INIT_LABEL(this->map_title, _("(no map selected)"), false);
    INIT_LABEL(this->map_song_info, "", false);
    INIT_LABEL(this->map_diff_info, "", false);

    INIT_LABEL(mods_label, _("Mods"), true);
    this->select_mods_btn = new UIButton(0, 0, 0, 0, "select_mods_btn", _("Select mods [F1]"));
    this->select_mods_btn->setColor(rgb(0x0c7c99));
    this->select_mods_btn->setUseDefaultSkin();
    this->select_mods_btn->setClickCallback(SA::MakeDelegate<&RoomScreen::onSelectModsClicked>(this));
    this->freemod = new UICheckbox(0, 0, 0, 0, "allow_freemod", _("Freemod"));
    this->freemod->setDrawFrame(false);
    this->freemod->setDrawBackground(false);
    this->freemod->setChangeCallback(SA::MakeDelegate<&RoomScreen::onFreemodCheckboxChanged>(this));
    this->mods = new UIModList();
    INIT_LABEL(this->no_mods_selected, _("No mods selected."), false);

    this->ready_btn = new UIButton(0, 0, 0, 0, "start_game_btn", _("Start game"));
    this->ready_btn->setColor(rgb(0x00d900));
    this->ready_btn->setUseDefaultSkin();
    this->ready_btn->setClickCallback(SA::MakeDelegate<&RoomScreen::onReadyButtonClick>(this));
    this->ready_btn->is_loading = true;

    this->player_list_label = new CBaseUILabel(50, 50, 0, 0, "label", _("Player list"));
    this->player_list_label->setFont(this->lfont);
    this->player_list_label->setSizeToContent(0, 0);
    this->player_list_label->setDrawFrame(false);
    this->player_list_label->setDrawBackground(false);
    this->addBaseUIElement(this->player_list_label);

    this->slotlist = new CBaseUIScrollView(50, 90, 0, 0, "slot_list");
    this->slotlist->setDrawFrame(true);
    this->slotlist->setDrawBackground(true);
    this->slotlist->setBackgroundColor(rgba(0x000000, 0xdd));
    this->slotlist->setHorizontalScrolling(false);
    this->addBaseUIElement(this->slotlist);

    this->addBaseUIElement(this->ready_btn);

    this->contextMenu = new UIContextMenu(50, 50, 150, 0, "", this->settings);
    this->addBaseUIElement(this->contextMenu);

    this->updateLayout(osu->getVirtScreenSize());
}

RoomScreen::~RoomScreen() {
    this->settings->invalidate();
    SAFE_DELETE(this->room_name);
    SAFE_DELETE(this->change_password_btn);
    SAFE_DELETE(this->host);
    SAFE_DELETE(this->room_name_iptl);
    SAFE_DELETE(this->room_name_ipt);
    SAFE_DELETE(this->select_map_btn);
    SAFE_DELETE(this->online_maps_btn);
    SAFE_DELETE(this->select_mods_btn);
    SAFE_DELETE(this->change_win_condition_btn);
    SAFE_DELETE(this->win_condition);
    SAFE_DELETE(this->map_label);
    SAFE_DELETE(this->map_title);
    SAFE_DELETE(this->map_song_info);
    SAFE_DELETE(this->map_diff_info);
    SAFE_DELETE(this->mods_label);
    SAFE_DELETE(this->freemod);
    SAFE_DELETE(this->no_mods_selected);
    SAFE_DELETE(this->mods);
}

void RoomScreen::draw() {
    if(!BanchoState::is_in_a_multi_room() || osu->isInPlayMode()) return;

    // visual state only - the install pipeline is driven from update()
    if(BanchoState::room.map_md5.empty()) {
        this->map_title->setText(_("Host is selecting a map..."));
        this->map_title->setSizeToContent(0, 0);
        this->ready_btn->is_loading = true;
    } else if(BanchoState::room.map_md5 != this->current_map_md5) {
        // install in flight (or about to be targeted by update())
        const auto &fs = this->map_fetcher.state();
        if(fs.status == MapFetcher::Status::NotFound) {
            this->map_title->setText(tformat("Failed to download Beatmap #{:d} :(", BanchoState::room.map_id));
        } else {
            this->map_title->setText(tformat("Downloading... {:.2f}%", fs.progress * 100.f));
        }
        this->map_title->setSizeToContent(0, 0);
        this->ready_btn->is_loading = true;
    } else if(!this->ready_btn->is_loading) {
        // (whenever the mods in effect change, and once their star rating's calculation is done)
        this->updateMapInfo();
    }

    // XXX: Add convar for toggling room backgrounds
    osu->getBackgroundImageHandler()->draw(osu->getMapInterface()->getBeatmap());

    // the panel background goes on under the ready button
    const f32 settings_bottom = this->settings->getPos().y + this->settings->getSize().y;
    g->setColor(this->settings->getBackgroundColor());
    g->fillRect(this->settings->getPos().x, settings_bottom, this->settings->getSize().x,
                this->getSize().y - settings_bottom);

    UIScreen::draw();
}

void RoomScreen::tick() {
    UIScreen::tick();

    if(!BanchoState::is_in_a_multi_room() || osu->isInPlayMode()) return;

    // drive the host's current pick through the fetcher (retargeting is implicit when the host
    // changes the map under us); fire on_map_change exactly once when it lands.
    if(!BanchoState::room.map_md5.empty() && BanchoState::room.map_md5 != this->current_map_md5) {
        this->map_fetcher.target_map(BanchoState::room.map_id, BanchoState::room.map_md5);
        if(this->map_fetcher.tick().status == MapFetcher::Status::Found) {
            this->current_map_md5 = BanchoState::room.map_md5;
            this->map_fetcher.clear();
            this->on_map_change();
        }
    }

    const bool room_name_changed = this->room_name_ipt->getText() != BanchoState::room.name;
    if(BanchoState::room.is_host() && room_name_changed) {
        // XXX: should only update 500ms after last input
        BanchoState::room.name = this->room_name_ipt->getText();

        Packet packet;
        packet.id = OUTP_MATCH_CHANGE_SETTINGS;
        BanchoState::room.pack(packet);
        BANCHO::Net::send_packet(packet);

        // Update room name in rich presence info
        RichPresence::onMultiplayerLobby();
    }
}

void RoomScreen::updateInput(CBaseUIEventCtx &c) {
    if(!BanchoState::is_in_a_multi_room() || osu->isInPlayMode()) return;

    this->contextMenu->updateInput(c);

    UIScreen::updateInput(c);
}

void RoomScreen::onKeyDown(KeyboardEvent &key) {
    if(!this->bVisible) return;

    // a focused room name box takes its keys first (its Escape only gives up the focus), an open dropdown its Escape
    UIScreen::onKeyDown(key);
    if(key.isConsumed()) return;

    // the discord activity has nothing but its own room
    if(key.getScanCode() == KEY_ESCAPE && !Osu::isDiscordActivity()) {
        key.consume();

        static f64 last_escape_press = 0.0;
        if(last_escape_press + 1.0 < engine->getTime()) {
            last_escape_press = engine->getTime();
            ui->getNotificationOverlay()->addNotification(_("Hit 'Escape' once more to exit this multiplayer match."),
                                                          Colors::WHITE, false, 0.75f);
        } else {
            this->ragequit();
        }

        return;
    }

    if(key.getScanCode() == KEY_F1) {
        key.consume();
        if(BanchoState::room.freemods || BanchoState::room.is_host()) {
            ui->getModSelector()->setVisible(true);
        }
        return;
    }
}

void RoomScreen::onKeyUp(KeyboardEvent &key) {
    if(!this->bVisible) return;
    UIScreen::onKeyUp(key);
}

void RoomScreen::onResolutionChange(vec2 newResolution) { this->updateLayout(newResolution); }

CBaseUIContainer *RoomScreen::setVisible(bool visible) {
    if(this->bVisible == visible) return this;

    // NOTE: Calling setVisible(false) does not quit the room! Call ragequit() instead.
    this->bVisible = visible;

    if(visible) {
        soundEngine->play(osu->getSkin()->s_menu_back);
    }

    ui->getChat()->updateVisibility();
    return this;
}

void RoomScreen::updateSettingsLayout(vec2 newResolution) {
    const f32 button_padding = 10.f * Osu::getUIScale();
    const bool is_host = BanchoState::room.is_host();
    int settings_y = 10.f * Osu::getUIScale();

    const f32 chat_width = Chat::getSmallChatWidth(newResolution);
    this->settings->invalidate();
    this->settings->setPos(chat_width, 0);
    this->settings->setSize(newResolution.x - chat_width, newResolution.y);

    // buttons go right of their label and wrap below it when the panel is too narrow
    const auto add_buttons = [&](CBaseUILabel *label, std::initializer_list<UIButton *> buttons) {
        label->onResized();
        label->setSizeToContent(0, 0);

        f32 x = label->getRelPos().x + label->getSize().x + button_padding;
        f32 row_y = label->getRelPos().y;
        f32 row_height = label->getSize().y;
        for(auto *button : buttons) {
            button->onResized();
            button->setSizeToContent(button_padding, button_padding);
            if(x + button->getSize().x > this->settings->getSize().x - button_padding) {
                x = button_padding;
                row_y = settings_y;
                row_height = button->getSize().y;
                settings_y += row_height + button_padding / 2.f;
            }
            button->setPos(x, row_y + (row_height - button->getSize().y) / 2.f);
            this->settings->container.addBaseUIElement(button);
            x += button->getSize().x + button_padding;
        }
    };

    // Room name (title)
    this->room_name->setText(BanchoState::room.name);
    this->room_name->setSizeToContent();
    ADD_ELEMENT(this->room_name);
    if(is_host) {
        add_buttons(this->room_name, {this->change_password_btn});
    }

    // Host name
    if(!is_host) {
        std::string host_str = _("Host: None");
        if(BanchoState::room.host_id != 0) {
            const auto *host = BANCHO::User::get_user_info(BanchoState::room.host_id, true);
            host_str = tformat("Host: {}", host->name.c_str());
        }
        this->host->setText(std::move(host_str));
        ADD_ELEMENT(this->host);
    }

    if(is_host) {
        // Room name (input)
        ADD_ELEMENT(this->room_name_iptl);
        this->room_name_ipt->setSize(this->settings->getSize().x - 20.f * Osu::getUIScale(), 40.f * Osu::getUIScale());
        ADD_ELEMENT(this->room_name_ipt);
        PAD(10.f);
    }

    // Win condition
    if(BanchoState::room.win_condition == WinCondition::SCOREV1) {
        this->win_condition->setText(_("Win condition: Score"));
    } else if(BanchoState::room.win_condition == WinCondition::ACCURACY) {
        this->win_condition->setText(_("Win condition: Accuracy"));
    } else if(BanchoState::room.win_condition == WinCondition::CURRENT_COMBO) {
        this->win_condition->setText(_("Win condition: Combo"));
    } else if(BanchoState::room.win_condition == WinCondition::SCOREV2) {
        this->win_condition->setText(_("Win condition: ScoreV2"));
    } else if(BanchoState::room.win_condition == WinCondition::PP) {
        this->win_condition->setText(_("Win condition: pp"));
    } else {
        this->win_condition->setText(_("Win condition: ???"));
    }
    if(is_host) {
        this->change_win_condition_btn->setText(std::string{this->win_condition->getText()});
        this->change_win_condition_btn->setSizeToContent(button_padding, button_padding);
        ADD_ELEMENT(this->change_win_condition_btn);
    } else {
        ADD_ELEMENT(this->win_condition);
    }

    // Beatmap
    PAD(20.f);
    ADD_ELEMENT(map_label);
    if(is_host) {
        add_buttons(map_label, {this->select_map_btn, this->online_maps_btn});
    }
    ADD_ELEMENT(this->map_title);
    if(!this->ready_btn->is_loading) {
        ADD_ELEMENT(this->map_song_info);
        ADD_ELEMENT(this->map_diff_info);
    }

    // Mods
    PAD(20.f);
    ADD_ELEMENT(mods_label);
    if(is_host || BanchoState::room.freemods) {
        add_buttons(mods_label, {this->select_mods_btn});
    }
    if(is_host) {
        this->freemod->setChecked(BanchoState::room.freemods);
        ADD_ELEMENT(this->freemod);
    }
    if(BanchoState::room.mods == Replay::Mods{}) {
        ADD_ELEMENT(this->no_mods_selected);
    } else {
        this->mods->setMods(BanchoState::room.mods);
        this->mods->setSize(this->settings->getSize().x - 20.f * Osu::getUIScale(), 90.f * Osu::getUIScale());
        ADD_ELEMENT(this->mods);
    }

    // Ready button
    const u32 nb_ready = BanchoState::room.nb_ready();
    bool is_ready = false;
    for(auto &slot : BanchoState::room.slots) {
        if(slot.has_player() && slot.is_ready() && slot.player_id == BanchoState::get_uid()) {
            is_ready = true;
        }
    }
    if(is_host && is_ready) {
        const std::string force_start_str =
            BanchoState::room.all_players_ready()
                ? std::string{_("Start game")}
                : tformat("Force start ({:d}/{:d})", nb_ready, BanchoState::room.nb_players);
        this->ready_btn->setText(force_start_str);
        this->ready_btn->setColor(rgb(0x00d900));
    } else {
        this->ready_btn->setText(is_ready ? _("Not ready") : _("Ready!"));
        this->ready_btn->setColor(is_ready ? rgb(0xd90000) : rgb(0x00d900));
    }

    // the ready button stays at the bottom of the panel and the settings scroll above it
    this->ready_btn->onResized();
    this->ready_btn->setSizeToContent(button_padding, button_padding * 1.5f);
    this->ready_btn->setSize(this->settings->getSize().x - 2.f * button_padding, this->ready_btn->getSize().y);
    this->ready_btn->setPos(this->settings->getPos().x + button_padding,
                            newResolution.y - button_padding - this->ready_btn->getSize().y);
    this->settings->setSize(this->settings->getSize().x, this->ready_btn->getPos().y - button_padding);
    this->settings->setScrollSizeToContent();
}

void RoomScreen::updateMapInfo() {
    const auto *map = osu->getMapInterface()->getBeatmap();
    if(!map || map->getMD5() != BanchoState::room.map_md5) return;

    const auto update = [](CBaseUILabel *label, std::string text) {
        if(text != label->getText()) label->setText(std::move(text));
    };
    update(this->map_song_info, InfoLabel::buildSongInfoString());
    update(this->map_diff_info, InfoLabel::buildDiffInfoString());
}

void RoomScreen::updateLayout(vec2 newResolution) {
    this->setSize(newResolution);
    this->updateSettingsLayout(newResolution);

    const float dpiScale = Osu::getUIScale();
    const f32 column_width = this->settings->getPos().x;
    const f32 margin = std::round(Mc::min(50.f * dpiScale, newResolution.x * 0.05f));

    this->player_list_label->onResized();
    this->player_list_label->setSizeToContent(0, 0);
    this->player_list_label->setPos(margin, margin);

    this->pauseButton->setSize(30 * dpiScale, 30 * dpiScale);
    this->pauseButton->setPos(
        column_width - margin - this->pauseButton->getSize().x,
        margin + std::round((this->player_list_label->getSize().y - this->pauseButton->getSize().y) / 2.f));

    // HACK: the chat takes the bottom of the column unless it is hidden in the discord activity
    const f32 slotlist_y = margin + this->player_list_label->getSize().y + 10.f * dpiScale;
    const f32 slotlist_bottom =
        Osu::isDiscordActivity() ? newResolution.y - margin : std::round(newResolution.y * 0.6f) - 10.f * dpiScale;

    // XXX: Display detailed user presence
    this->slotlist->setPos(margin, slotlist_y);
    this->slotlist->setSize(column_width - 2.f * margin, slotlist_bottom - slotlist_y);
    this->slotlist->freeElements();
    i32 y_total = 10.f * dpiScale;
    u32 nb_shown = 0;
    for(auto &slot : BanchoState::room.slots) {
        if(slot.has_player()) {
            nb_shown++;
            const auto *user_info = BANCHO::User::get_user_info(slot.player_id, true);

            Color color = Colors::WHITE;
            std::string username = user_info->name;
            if(slot.is_player_playing()) {
                username = tformat("[playing] {}", user_info->name);
            } else if(slot.no_map()) {
                username = tformat("[no map] {}", user_info->name);
            } else if(slot.is_ready()) {
                color = Colors::GREEN;
            }

            const f32 SLOT_HEIGHT = 40.f * dpiScale;
            auto avatar =
                new UIAvatar(this->slotlist, slot.player_id, 10.f * dpiScale, y_total, SLOT_HEIGHT, SLOT_HEIGHT);
            this->slotlist->container.addBaseUIElement(avatar);

            auto user_box = new UIUserLabel(slot.player_id, username);
            user_box->setFont(this->lfont);
            user_box->setPos(avatar->getRelPos().x + avatar->getSize().x + 10, y_total);
            user_box->setTextColor(color);
            user_box->show_user_color = !slot.is_ready();
            user_box->setSizeToContent();
            user_box->setSize(user_box->getSize().x, SLOT_HEIGHT);
            this->slotlist->container.addBaseUIElement(user_box);

            auto user_mods = new UIModList();
            user_mods->setMods(slot.mods);
            user_mods->setPos(user_box->getPos().x + user_box->getSize().x + 30.f * dpiScale, y_total);
            user_mods->setSize(Mc::max(0.f, this->slotlist->getSize().x - user_mods->getPos().x - 10.f * dpiScale),
                               SLOT_HEIGHT);
            this->slotlist->container.addBaseUIElement(user_mods);

            y_total += SLOT_HEIGHT + 5.f * dpiScale;
        }
    }
    if(BanchoState::room.nb_players > nb_shown) {
        auto others = new CBaseUILabel(10.f * dpiScale, y_total, 0.f, 0.f, {},
                                       tformat("and {:d} more", BanchoState::room.nb_players - nb_shown));
        others->setFont(this->lfont);
        others->setDrawFrame(false);
        others->setDrawBackground(false);
        others->setSizeToContent(0, 0);
        this->slotlist->container.addBaseUIElement(others);
    }
    this->slotlist->setScrollSizeToContent();
}

class RoomScreen::ActivityOverlay final : public LoadingScreen {
    NOCOPY_NOMOVE(ActivityOverlay)
   public:
    ActivityOverlay() = delete;
    ActivityOverlay(RoomScreen *room_screen) : LoadingScreen(room_screen), room_screen(room_screen) {}
    ~ActivityOverlay() override = default;

    // there's nothing to go back to
    void onKeyDown(KeyboardEvent &e) override { e.consume(); }

   protected:
    f32 updateProgress() override {
        if(BanchoState::is_in_a_multi_room()) return 1.f;

        const f64 now = engine->getTime();
        if(!BanchoState::is_online()) {
            if(!BanchoState::is_logging_in() && now >= this->next_login) {
                this->next_login = now + RETRY_DELAY;
                BanchoState::reconnect();
            }
        } else if(!db->isFinished()) {
            // Not having a loaded database causes a bunch of issues in multi
            ui->getSongBrowser()->refreshBeatmaps(this->room_screen);
        } else if(now >= this->next_join) {
            this->next_join = now + RETRY_DELAY;

            Packet packet;
            packet.id = OUTP_JOIN_ACTIVITY_ROOM;
            packet.write_string(Environment::getEnvVariable("NEOMOD_DISCORD_INSTANCE"));
            BANCHO::Net::send_packet(packet);
        }
        return 0.f;
    }

    [[nodiscard]] std::string getProgressMessage() const override {
        if(BanchoState::is_online()) return _("Joining room...");
        return BanchoState::is_logging_in() ? _("Connecting...") : _("Failed to connect. Retrying...");
    }

    void finish() override {
        this->progress = 1.f;
        this->room_screen->activity_overlay = nullptr;

        // kill ourselves, popOverlay switches to the room
        auto tmp = ui->popOverlay(this);
    }

   private:
    static constexpr f64 RETRY_DELAY{10.0};

    RoomScreen *room_screen;
    f64 next_login{engine->getTime() + RETRY_DELAY};
    f64 next_join{0.0};
};

void RoomScreen::showActivityOverlay() {
    if(this->activity_overlay) return;

    auto overlay = std::make_unique<ActivityOverlay>(this);
    this->activity_overlay = overlay.get();
    ui->pushOverlay(std::move(overlay));
}

// Exit to the lobby (or to the main menu, without a server to be in a lobby of)
void RoomScreen::ragequit(bool play_sound) {
    BanchoState::match_started = false;
    ui->getHUD()->updateScoringMetric();

    Packet packet;
    packet.id = OUTP_EXIT_ROOM;
    BANCHO::Net::send_packet(packet);

    BanchoState::room = Room();
    this->selectionHold.reset();

    // the protection lock and the room's mods go away as one change: what got set below the lock while we were in
    // here never was in effect, and doesn't get to be for the moment in between either
    cvars().change([] {
        cvars().setProtectionEnforced(false);
        Replay::Mods::end_session();
    });
    ui->getModSelector()->updateButtons();

    if(Osu::isDiscordActivity()) {
        this->showActivityOverlay();
    } else {
        ui->setScreen(BanchoState::is_online() ? ui->getLobbyBase() : ui->getMainMenuBase());
    }
    ui->getChat()->removeChannel("#multiplayer");
    ui->getChat()->updateVisibility();

    if(play_sound) {
        soundEngine->play(osu->getSkin()->s_menu_back);
    }
}

void RoomScreen::on_map_change() {
    if(BanchoState::is_playing_a_multi_map()) return;

    debugLog("Map changed to ID {:d}, MD5 {:s}: {:s}", BanchoState::room.map_id, BanchoState::room.map_md5,
             BanchoState::room.map_name);
    this->ready_btn->is_loading = true;

    // Deselect current map
    osu->getMapInterface()->deselectBeatmap();
    this->selectionHold = !BanchoState::room.map_md5.empty() ? osu->getMusicTrack()->hold() : Mc::Registration{};

    if(BanchoState::room.map_md5.empty()) {
        this->map_title->setText(_("(no map selected)"));
        this->map_title->setSizeToContent(0, 0);
        this->ready_btn->is_loading = true;
    } else {
        auto beatmap = db->getBeatmapDifficulty(BanchoState::room.map_md5);
        if(beatmap != nullptr) {
            ui->getSongBrowser()->onDifficultySelected(beatmap, false);
            this->map_title->setText(BanchoState::room.map_name);
            this->map_title->setSizeToContent(0, 0);
            this->updateMapInfo();
            this->ready_btn->is_loading = false;

            Packet packet;
            packet.id = OUTP_MATCH_HAS_BEATMAP;
            BANCHO::Net::send_packet(packet);
        } else {
            Packet packet;
            packet.id = OUTP_MATCH_NO_BEATMAP;
            BANCHO::Net::send_packet(packet);
        }
    }

    this->updateLayout(osu->getVirtScreenSize());
}

void RoomScreen::on_room_joined(const Room &room) {
    BanchoState::room = room;

    // the host would otherwise rename the room the server made for the activity to what's in the textbox
    if(Osu::isDiscordActivity()) this->room_name_ipt->setText(room.name);

    // protected convars read as their default for as long as we are in the room
    cvars().setProtectionEnforced(true);

    debugLog("Joined room #{:d}\nPlayers:", room.id);
    for(auto &slot : room.slots) {
        if(slot.has_player()) {
            const UserInfo *user_info = BANCHO::User::get_user_info(slot.player_id, true);
            debugLog("- {:s}", user_info->name);
        }
    }

    this->on_map_change();

    // Close all screens and stop any activity the player is in
    Spectating::stop();
    if(osu->isInPlayMode()) {
        osu->getMapInterface()->stop(true);
    }

    this->updateLayout(osu->getVirtScreenSize());
    ui->setScreen(ui->getRoomScreen());

    RichPresence::setBanchoStatus(room.name, Action::MULTIPLAYER);
    RichPresence::onMultiplayerLobby();
    ui->getChat()->openChannel("#multiplayer");

    // the room's mods are only for as long as we are in here
    Replay::Mods::begin_session();
    this->useRoomMods();
}

void RoomScreen::useRoomMods() {
    const auto &room = BanchoState::room;
    const auto slot = Mc::ranges::find(room.slots, BanchoState::get_uid(), &Slot::player_id);
    Replay::Mods mods = slot != room.slots.end() ? room.get_player_mods(*slot) : room.mods;

    // (there is no pausing in multiplayer)
    mods.flags |= ModFlags::NoPausing;
    Replay::Mods::use(mods);
}

void RoomScreen::onModsChanged() {
    auto &room = BanchoState::room;
    const auto slot = Mc::ranges::find(room.slots, BanchoState::get_uid(), &Slot::player_id);
    if(!BanchoState::is_in_a_multi_room() || slot == room.slots.end()) return;

    // our options menu's settings that are part of a play's mods aren't the room's business (see Replay::Mods::use()),
    // except for the nightcore our DT button shows then, and the no pausing goes without saying
    Replay::Mods mods = Replay::Mods::from_cvars();
    mods.flags &= ~(ModFlags::NoHP | ModFlags::FPoSu | ModFlags::NoPausing | ModFlags::RelaxInputs);
    mods.notelock_type = Replay::Mods{}.notelock_type;
    if(!room.has_full_mods) {
        mods = Replay::Mods::from_legacy(mods.to_legacy());
    }

    // (as the server will have it)
    if(room.is_host()) {
        room.mods = room.freemods ? Room::with_shared_mods({}, mods) : mods;
    } else if(room.freemods) {
        mods = Room::with_shared_mods(mods, room.mods);
    }
    if(room.freemods) slot->mods = mods;

    Packet packet;
    packet.id = OUTP_MATCH_CHANGE_MODS;
    packet.write<LegacyFlags>(mods.to_legacy());
    if(room.has_full_mods) Replay::Mods::pack_and_write(packet, mods);
    BANCHO::Net::send_packet(packet);

    // Don't wait on server response to update UI (that also takes back what the room has no room for)
    this->useRoomMods();
    this->updateLayout(osu->getVirtScreenSize());
}

void RoomScreen::on_room_updated(const Room &room) {
    if(BanchoState::is_playing_a_multi_map() || !BanchoState::is_in_a_multi_room()) return;

    if(BanchoState::room.nb_players < room.nb_players) {
        soundEngine->play(osu->getSkin()->s_room_joined);
    } else if(BanchoState::room.nb_players > room.nb_players) {
        soundEngine->play(osu->getSkin()->s_room_quit);
    }
    if(BanchoState::room.nb_ready() < room.nb_ready()) {
        soundEngine->play(osu->getSkin()->s_room_ready);
    } else if(BanchoState::room.nb_ready() > room.nb_ready()) {
        soundEngine->play(osu->getSkin()->s_room_not_ready);
    }
    if(!BanchoState::room.all_players_ready() && room.all_players_ready()) {
        soundEngine->play(osu->getSkin()->s_match_confirm);
    }

    bool was_host = BanchoState::room.is_host();
    bool map_changed = BanchoState::room.map_md5 != room.map_md5;
    BanchoState::room = room;

    Slot *player_slot = nullptr;
    for(auto &slot : BanchoState::room.slots) {
        if(slot.player_id == BanchoState::get_uid()) {
            player_slot = &slot;
            break;
        }
    }
    if(player_slot == nullptr) {
        // Player got kicked
        this->ragequit();
        return;
    }

    if(map_changed) {
        this->on_map_change();
    }

    if(!was_host && BanchoState::room.is_host()) {
        if(this->room_name_ipt->getText() != BanchoState::room.name) {
            this->room_name_ipt->setText(BanchoState::room.name);

            // Update room name in rich presence info
            RichPresence::onMultiplayerLobby();
        }
    }

    if(ui->getModSelector()->isVisible() && !BanchoState::room.is_host() && !BanchoState::room.freemods) {
        // Force close mod selector if host disabled freemods
        ui->getModSelector()->close(true);
    }
    this->useRoomMods();
    // (whether we are the host might have changed)
    if(ui->getModSelector()->isVisible()) ui->getModSelector()->updateButtons();

    this->updateLayout(osu->getVirtScreenSize());
}

void RoomScreen::on_match_started(const Room &room) {
    BanchoState::room = room;
    if(osu->getMapInterface()->getBeatmap() == nullptr) {
        debugLog("We received MATCH_STARTED without being ready, wtf!");
        return;
    }

    // Re-apply mods to make sure we are in sync (instant abort->start edge case)
    this->useRoomMods();

    this->last_score_packet_time = engine->getTime();

    if(osu->getMapInterface()->play()) {
        BanchoState::match_started = true;
        ui->getHUD()->updateScoringMetric();
        ui->getChat()->updateVisibility();

        soundEngine->play(osu->getSkin()->s_match_start);
    } else {
        ui->getNotificationOverlay()->addToast(_("Failed to load map"), ToastClr::ERROR);
        this->ragequit();  // map failed to load
    }
}

namespace {
void set_slot_score(Slot &slot, const ScoreFrame &frame) {
    slot.last_update_tms = frame.time;
    slot.num300 = frame.num300;
    slot.num100 = frame.num100;
    slot.num50 = frame.num50;
    slot.num_geki = frame.num_geki;
    slot.num_katu = frame.num_katu;
    slot.num_miss = frame.num_miss;
    slot.total_score = frame.total_score;
    slot.max_combo = frame.max_combo;
    slot.current_combo = frame.current_combo;
    slot.is_perfect = frame.is_perfect;
    slot.current_hp = frame.current_hp;
    slot.tag = frame.tag;

    // hit_score != total_score: total_score also accounts for spinner bonus & mods
    const u64 hit_score = 300UL * slot.num300 + 100UL * slot.num100 + 50UL * slot.num50;
    const u64 max_score = 300UL * (slot.num300 + slot.num100 + slot.num50 + slot.num_miss);
    slot.accuracy = (max_score > 0) ? (hit_score / (f64)max_score) : 0.f;
}
}  // namespace

void RoomScreen::on_match_score_updated(PacketReader &packet) {
    auto frame = packet.read<ScoreFrame>();
    if(frame.slot_id >= BanchoState::room.slots.size()) return;

    auto slot = &BanchoState::room.slots[frame.slot_id];
    // our own score is always more recent here
    if(slot->player_id == BanchoState::get_uid()) return;
    set_slot_score(*slot, frame);

    bool is_scorev2 = packet.read<u8>();
    if(is_scorev2) {
        slot->sv2_combo = packet.read<f64>();
        slot->sv2_bonus = packet.read<f64>();
    }

    ui->getHUD()->updateScoreboard(true);
}

void RoomScreen::on_match_scores(PacketReader &packet) {
    if(!BanchoState::is_in_a_multi_room()) return;
    auto &room = BanchoState::room;

    // the server only tells us about the top players, who might not be the ones we know about
    bool players_changed = false;
    for(u32 nb_removed = packet.read_uleb128(); nb_removed > 0 && packet.good(); nb_removed--) {
        const i32 player_id = packet.read<i32>();
        if(player_id == BanchoState::get_uid()) continue;
        players_changed |= std::erase_if(room.slots, [=](const Slot &s) { return s.player_id == player_id; }) > 0;
    }

    for(u32 nb_scores = packet.read_uleb128(); nb_scores > 0 && packet.good(); nb_scores--) {
        const i32 player_id = packet.read<i32>();
        const u32 total_score = packet.read<u32>();
        const u16 max_combo = packet.read<u16>();
        const u16 metric = packet.read<u16>();
        const u8 flags = packet.read<u8>();

        // our own score is always more recent here
        if(player_id == BanchoState::get_uid()) continue;

        auto slot = Mc::ranges::find(room.slots, player_id, &Slot::player_id);
        if(slot == room.slots.end()) {
            slot = room.slots.emplace(room.slots.end());
            slot->player_id = player_id;
            slot->status = 0b00100000;  // playing
            players_changed = true;
        }

        slot->total_score = (i32)total_score;
        slot->max_combo = max_combo;
        slot->current_hp = (flags & MATCH_SCORE_DEAD) ? 0 : 1;
        if(room.win_condition == WinCondition::ACCURACY) {
            slot->accuracy = metric / 10000.f;
        } else if(room.win_condition == WinCondition::CURRENT_COMBO) {
            slot->current_combo = metric;
        } else if(room.win_condition == WinCondition::PP) {
            slot->pp = metric / 10.f;
        }
    }

    if(players_changed) {
        ui->getHUD()->resetScoreboard();
    } else {
        ui->getHUD()->updateScoreboard(true);
    }
}

void RoomScreen::on_room_players_updated(PacketReader &packet) {
    if(!BanchoState::is_in_a_multi_room() || packet.read<u16>() != BanchoState::room.id) return;

    Room room = BanchoState::room;
    room.nb_ready_players = packet.read_uleb128();
    for(u32 nb_players = packet.read_uleb128(); nb_players > 0 && packet.good(); nb_players--) {
        room.read_player(packet);
    }
    this->on_room_updated(room);
}

void RoomScreen::on_player_failed(i32 slot_id) {
    if(slot_id < 0 || slot_id >= BanchoState::room.slots.size()) return;
    BanchoState::room.slots[slot_id].died = true;
}

FinishedScore RoomScreen::get_approximate_score() {
    FinishedScore score;

    score.player_id = BanchoState::get_uid();
    score.playerName = BanchoState::get_username();

    score.map = osu->getMapInterface()->getBeatmap();

    for(const auto &slot : BanchoState::room.slots) {
        if(slot.player_id != BanchoState::get_uid()) continue;

        score.mods = BanchoState::room.get_player_mods(slot);
        score.passed = !slot.died;
        score.unix_timestamp = slot.last_update_tms;
        score.num300s = slot.num300;
        score.num100s = slot.num100;
        score.num50s = slot.num50;
        score.numGekis = slot.num_geki;
        score.numKatus = slot.num_katu;
        score.numMisses = slot.num_miss;
        score.score = slot.total_score;
        score.comboMax = slot.max_combo;
        score.perfect = slot.is_perfect;
    }

    score.grade = score.calculate_grade();

    return score;
}

// All players have finished.
void RoomScreen::on_match_finished() {
    if(!BanchoState::is_playing_a_multi_map()) return;
    osu->onPlayEnd(this->get_approximate_score(), false, /*just_played=*/true);

    BanchoState::match_started = false;
    ui->getHUD()->updateScoringMetric();

    // Display room presence instead of map again
    RichPresence::onMultiplayerLobby();
}

void RoomScreen::on_player_skip(i32 user_id) {
    for(auto &slot : BanchoState::room.slots) {
        if(slot.player_id == user_id) {
            slot.skipped = true;
            break;
        }
    }
    ui->getHUD()->updateScoreboard(true);
}

void RoomScreen::on_match_aborted() {
    if(!BanchoState::is_playing_a_multi_map()) return;
    if(osu->isInPlayMode()) {
        osu->getMapInterface()->stop(true);
    }
    BanchoState::match_started = false;
    ui->getHUD()->updateScoringMetric();
    ui->setScreen(ui->getRoomScreen());

    // Display room presence instead of map again
    RichPresence::onMultiplayerLobby();
}

void RoomScreen::onClientScoreChange(bool force) {
    if(!BanchoState::is_playing_a_multi_map()) return;

    const ScoreFrame frame = ScoreFrame::get();

    // get_approximate_score() reads our own slot
    auto &slots = BanchoState::room.slots;
    if(const auto own = Mc::ranges::find(slots, BanchoState::get_uid(), &Slot::player_id); own != slots.end()) {
        set_slot_score(*own, frame);
    }

    // Update at most once every 500ms, which is how often the server passes scores on
    const f64 now = engine->getTime();
    if(!force && now < this->last_score_packet_time + 0.5) return;
    this->last_score_packet_time = now;

    Packet packet;
    if(BanchoState::fully_supports_neomod) {
        // only what the scoreboard shows
        u16 metric = 0;
        if(BanchoState::room.win_condition == WinCondition::ACCURACY) {
            metric = (u16)std::round(osu->getScore()->getAccuracy() * 10000.f);
        } else if(BanchoState::room.win_condition == WinCondition::CURRENT_COMBO) {
            metric = frame.current_combo;
        } else if(BanchoState::room.win_condition == WinCondition::PP) {
            metric = (u16)Mc::clamp(osu->getMapInterface()->live_pp() * 10.f, 0.f, 65535.f);
        }

        packet.id = OUTP_MATCH_SCORE;
        packet.write<u32>((u32)Mc::max(frame.total_score, 0));
        packet.write<u16>(frame.max_combo);
        packet.write<u16>(metric);
        packet.write<u8>((frame.current_hp == 0 ? MATCH_SCORE_DEAD : 0) |
                         (frame.num_miss > 0 ? MATCH_SCORE_HAS_MISS : 0) |
                         (frame.is_perfect ? MATCH_SCORE_PERFECT : 0));
    } else {
        packet.id = OUTP_UPDATE_MATCH_SCORE;
        packet.write<ScoreFrame>(frame);
    }
    BANCHO::Net::send_packet(packet);
}

void RoomScreen::onReadyButtonClick() {
    if(this->ready_btn->is_loading) return;
    soundEngine->play(osu->getSkin()->s_menu_hit);

    bool is_ready = false;
    for(auto &slot : BanchoState::room.slots) {
        if(slot.has_player() && slot.is_ready() && slot.player_id == BanchoState::get_uid()) {
            is_ready = true;
        }
    }
    if(BanchoState::room.is_host() && is_ready) {
        Packet packet;
        packet.id = OUTP_START_MATCH;
        BANCHO::Net::send_packet(packet);
    } else {
        Packet packet;
        packet.id = is_ready ? OUTP_MATCH_NOT_READY : OUTP_MATCH_READY;
        BANCHO::Net::send_packet(packet);
    }
}

void RoomScreen::onSelectModsClicked() {
    ui->getModSelector()->setVisible(true);
    soundEngine->play(osu->getSkin()->s_menu_hit);
}

void RoomScreen::onSelectMapClicked() {
    if(!BanchoState::room.is_host()) return;

    ui->setScreen(ui->getSongBrowser());
    soundEngine->play(osu->getSkin()->s_menu_hit);

    Packet packet;
    packet.id = OUTP_MATCH_CHANGE_SETTINGS;
    BanchoState::room.map_id = -1;
    BanchoState::room.map_name = "";
    BanchoState::room.map_md5 = {};
    BanchoState::room.pack(packet);
    BANCHO::Net::send_packet(packet);
    this->selectionHold.reset();
}

void RoomScreen::onDownloadMapsClicked() {
    if(!BanchoState::room.is_host()) return;

    ui->setScreen(ui->getOsuDirectScreen());
    soundEngine->play(osu->getSkin()->s_menu_hit);

    Packet packet;
    packet.id = OUTP_MATCH_CHANGE_SETTINGS;
    BanchoState::room.map_id = -1;
    BanchoState::room.map_name = "";
    BanchoState::room.map_md5 = {};
    BanchoState::room.pack(packet);
    BANCHO::Net::send_packet(packet);
    this->selectionHold.reset();
}

void RoomScreen::onChangePasswordClicked() {
    this->passwordPrompt =
        ui->getPromptOverlay()->prompt(_("New password:"), SA::MakeDelegate<&RoomScreen::set_new_password>(this));
}

void RoomScreen::onChangeWinConditionClicked() {
    this->contextMenu->setVisible(false);
    this->contextMenu->begin();
    this->contextMenu->addButton(_("Score V1"), (int)WinCondition::SCOREV1);
    this->contextMenu->addButton(_("Score V2"), (int)WinCondition::SCOREV2);
    this->contextMenu->addButton(_("Accuracy"), (int)WinCondition::ACCURACY);
    this->contextMenu->addButton(_("Combo"), (int)WinCondition::CURRENT_COMBO);
    if(BanchoState::fully_supports_neomod) this->contextMenu->addButton(_("pp"), (int)WinCondition::PP);
    this->contextMenu->end(false, false);
    this->contextMenu->setPos(mouse->getPos());
    this->contextMenu->setClickCallback(SA::MakeDelegate<&RoomScreen::onWinConditionSelected>(this));
    this->contextMenu->setVisible(true);
}

void RoomScreen::onWinConditionSelected(std::string_view /*win_condition_str*/, int win_condition) {
    assert(win_condition >= 0 && win_condition <= 255);

    BanchoState::room.win_condition = (WinCondition)win_condition;

    Packet packet;
    packet.id = OUTP_MATCH_CHANGE_SETTINGS;
    BanchoState::room.pack(packet);
    BANCHO::Net::send_packet(packet);

    this->updateLayout(osu->getVirtScreenSize());
}

void RoomScreen::set_new_password(std::string_view new_password) {
    BanchoState::room.has_password = new_password.length() > 0;
    BanchoState::room.password = new_password;

    Packet packet;
    packet.id = OUTP_CHANGE_ROOM_PASSWORD;
    BanchoState::room.pack(packet);
    BANCHO::Net::send_packet(packet);
}

void RoomScreen::set_current_map(const DatabaseBeatmap *map) {
    if(!BanchoState::room.is_host()) return;
    if(!map) return;

    BanchoState::room.map_name =
        fmt::format("{:s} - {:s} [{:s}]", map->getArtistLatin(), map->getTitleLatin(), map->getDifficultyName());
    BanchoState::room.map_md5 = map->getMD5();
    BanchoState::room.map_id = map->getID();

    Packet packet;
    packet.id = OUTP_MATCH_CHANGE_SETTINGS;
    BanchoState::room.pack(packet);
    BANCHO::Net::send_packet(packet);

    this->on_map_change();
}

void RoomScreen::onFreemodCheckboxChanged(CBaseUICheckbox *checkbox) {
    if(!BanchoState::room.is_host()) return;

    BanchoState::room.freemods = checkbox->isChecked();

    Packet packet;
    packet.id = OUTP_MATCH_CHANGE_SETTINGS;
    BanchoState::room.pack(packet);
    BANCHO::Net::send_packet(packet);

    this->on_room_updated(BanchoState::room);
}
