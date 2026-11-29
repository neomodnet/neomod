// Copyright (c) 2016, PG, All rights reserved.
#include "PauseOverlay.h"
#include "Algorithms.h"

#include <cmath>
#include <utility>

#include "AnimationHandler.h"
#include "Bancho.h"
#include "BeatmapInterface.h"
#include "CBaseUIContainer.h"
#include "Chat.h"
#include "OsuConVars.h"
#include "MakeDelegateWrapper.h"
#include "Engine.h"
#include "BanchoNetworking.h"
#include "HUD.h"
#include "i18n.h"
#include "KeyBindings.h"
#include "Keyboard.h"
#include "OsuKeyBinds.h"
#include "OptionsOverlay.h"
#include "Osu.h"
#include "ResourceManager.h"
#include "RichPresence.h"
#include "Skin.h"
#include "SoundEngine.h"
#include "Graphics.h"
#include "UI.h"
#include "UIPauseMenuButton.h"

PauseOverlay::PauseOverlay() : UIScreen() {
    // modal + closeOnScreenSwitch are declared in UI.h's screen registry. while visible, input
    // below the pause menu is blocked by the modal floor (replaces the all-except-a-few onKeyDown
    // eat-all). GAME_PAUSE/Escape/offset still reach Osu's post-ui->onKeyDown handler because the
    // floor returns WITHOUT consuming (!isConsumed).
    this->setSize(osu->getVirtScreenWidth(), osu->getVirtScreenHeight());
    using ImageGetter = UIPauseMenuButton::BasicSkinImageGetter;

    auto addButton = [this](ImageGetter imageGetter, std::string btn_name) -> UIPauseMenuButton * {
        auto *button = new UIPauseMenuButton(std::move(imageGetter), 0, 0, 0, 0, std::move(btn_name));
        this->addBaseUIElement(button);
        this->buttons.push_back(button);
        return button;
    };
#define MKIMGGETR(sipmr) SA::MakeDelegate([](const Skin *skin) -> const Image * { return (skin->*&Skin::sipmr).img; })

    addButton(MKIMGGETR(i_pause_continue), _("Resume"))
        ->setClickCallback(SA::MakeDelegate<&PauseOverlay::onContinueClicked>(this));
    addButton(MKIMGGETR(i_pause_retry), _("Retry"))
        ->setClickCallback(SA::MakeDelegate<&PauseOverlay::onRetryClicked>(this));
    addButton(MKIMGGETR(i_pause_back), _("Quit"))
        ->setClickCallback(SA::MakeDelegate<&PauseOverlay::onBackClicked>(this));

#undef MKIMGGETR

    this->updateLayout();
}

PauseOverlay::~PauseOverlay() = default;

void PauseOverlay::draw() {
    const bool isAnimating = this->fDimAnim.animating();
    if(!this->bVisible && !isAnimating) return;

    // draw dim
    if(cv::pause_dim_background.getBool()) {
        g->setColor(argb((f32)this->fDimAnim * cv::pause_dim_alpha.getFloat(), 0.078f, 0.078f, 0.078f));
        g->fillRect(0, 0, osu->getVirtScreenWidth(), osu->getVirtScreenHeight());
    }

    // draw background image
    if((this->bVisible || isAnimating)) {
        Image *image = nullptr;
        if(this->bContinueEnabled)
            image = osu->getSkin()->i_pause_overlay;
        else
            image = osu->getSkin()->i_fail_bg;

        if(image != MISSING_TEXTURE) {
            const float scale = Osu::getImageScaleToFillResolution(image, osu->getVirtScreenSize());
            const vec2 centerTrans = (osu->getVirtScreenSize() / 2.f);

            g->setColor(argb((f32)this->fDimAnim, 1.0f, 1.0f, 1.0f));
            g->pushTransform();
            {
                g->scale(scale, scale);
                g->translate((int)centerTrans.x, (int)centerTrans.y);
                g->drawImage(image);
            }
            g->popTransform();
        }
    }

    // draw buttons
    for(auto &button : this->buttons) {
        button->setAlpha(1.0f - (1.0f - this->fDimAnim) * (1.0f - this->fDimAnim) * (1.0f - this->fDimAnim));
        button->setBrightness(this->fButtonBrightnessAnim);
    }
    UIScreen::draw();

    // draw selection arrows
    if(this->selectedButton != nullptr) {
        const Color arrowColor = argb(255, 0, 114, 255);
        float animation = std::fmod((float)(engine->getTime() - this->fWarningArrowsAnimStartTime) * 3.2f, 2.0f);
        if(animation > 1.0f) animation = 2.0f - animation;

        animation = -animation * (animation - 2);  // quad out
        const float offset = Osu::getUIScale(20.0f + 45.0f * animation);

        g->setColor(Color(arrowColor).setA(this->fWarningArrowsAnimAlpha * this->fDimAnim));

        ui->getHUD()->drawWarningArrow(vec2((f32)this->fWarningArrowsAnimX, (f32)this->fWarningArrowsAnimY) +
                                           vec2(0, this->selectedButton->getSize().y / 2) - vec2(offset, 0),
                                       false, false);
        ui->getHUD()->drawWarningArrow(
            vec2(osu->getVirtScreenWidth() - this->fWarningArrowsAnimX, (f32)this->fWarningArrowsAnimY) +
                vec2(0, this->selectedButton->getSize().y / 2) + vec2(offset, 0),
            true, false);
    }
}

void PauseOverlay::tick() {
    UIScreen::tick();
    if(!this->bVisible) return;

    // hide retry button in multiplayer
    this->buttons[1]->setVisible(!BanchoState::is_playing_a_multi_map());

    // disable buttons until the activation delay expires
    const bool buttonsActive = this->areButtonsActive();
    for(auto &button : this->buttons) {
        button->setEnabled(buttonsActive);
    }

    if(this->bScheduledVisibilityChange) {
        this->bScheduledVisibilityChange = false;
        this->setVisible(this->bScheduledVisibility);
    }

    if(this->fWarningArrowsAnimX.animating()) this->fWarningArrowsAnimStartTime = engine->getTime();
}

void PauseOverlay::updateInput(CBaseUIEventCtx &c) {
    if(!this->bVisible) return;

    // update and focus handling
    UIScreen::updateInput(c);
}

void PauseOverlay::onContinueClicked() {
    if(!this->areButtonsActive()) return;
    if(!this->bContinueEnabled) return;
    if(this->fDimAnim.animating()) return;

    soundEngine->play(osu->getSkin()->s_click_pause_continue);
    osu->getMapInterface()->pause();

    this->scheduleVisibilityChange(false);
}

void PauseOverlay::onRetryClicked() {
    if(!this->areButtonsActive()) return;
    if(BanchoState::is_playing_a_multi_map()) return;  // sanity
    if(this->fDimAnim.animating()) return;

    soundEngine->play(osu->getSkin()->s_click_pause_retry);
    osu->getMapInterface()->restart();

    this->scheduleVisibilityChange(false);
}

void PauseOverlay::onBackClicked() {
    if(!this->areButtonsActive()) return;
    if(this->fDimAnim.animating()) return;

    soundEngine->play(osu->getSkin()->s_click_pause_back);
    osu->getMapInterface()->stop(true);

    this->scheduleVisibilityChange(false);
}

void PauseOverlay::onSelectionChange() {
    if(this->selectedButton != nullptr) {
        if(this->bInitialWarningArrowFlyIn) {
            this->bInitialWarningArrowFlyIn = false;

            this->fWarningArrowsAnimY = this->selectedButton->getPos().y;
            this->fWarningArrowsAnimX = this->selectedButton->getPos().x - Osu::getUIScale(170.0f);

            this->fWarningArrowsAnimAlpha.set(1.0f, 0.3f, anim::Linear);
            this->fWarningArrowsAnimX.set(this->selectedButton->getPos().x, 0.3f, anim::QuadIn);
        } else
            this->fWarningArrowsAnimX = this->selectedButton->getPos().x;

        this->fWarningArrowsAnimY.set(this->selectedButton->getPos().y, 0.1f, anim::QuadOut);
    }
}

void PauseOverlay::onKeyDown(KeyboardEvent &e) {
    UIScreen::onKeyDown(e);  // only used for options menu
    if(!this->bVisible || e.isConsumed()) return;

    // left clicks already click the buttons as mouse events
    if(e != KEY_MOUSE_LEFT &&
       (e == binds::LEFT_CLICK || e == binds::RIGHT_CLICK || e == binds::LEFT_CLICK_2 || e == binds::RIGHT_CLICK_2)) {
        bool fireButtonClick = false;
        if((e == binds::LEFT_CLICK || e == binds::LEFT_CLICK_2) && !this->bClick1Down) {
            this->bClick1Down = true;
            fireButtonClick = true;
        }
        if((e == binds::RIGHT_CLICK || e == binds::RIGHT_CLICK_2) && !this->bClick2Down) {
            this->bClick2Down = true;
            fireButtonClick = true;
        }
        if(fireButtonClick && this->areButtonsActive()) {
            for(auto &button : this->buttons) {
                if(button->isMouseInside()) {
                    button->click();
                    break;
                }
            }
        }
    }

    // handle arrow keys selection
    if(this->buttons.size() > 0) {
        if(!keyboard->isAltDown() && e == KEY_DOWN) {
            UIPauseMenuButton *nextSelectedButton = this->buttons[0];

            // get first visible button
            for(auto &button : this->buttons) {
                if(!button->isVisible()) continue;

                nextSelectedButton = button;
                break;
            }

            // next selection logic
            bool next = false;
            for(auto &button : this->buttons) {
                if(!button->isVisible()) continue;

                if(next) {
                    nextSelectedButton = button;
                    break;
                }
                if(this->selectedButton == button) next = true;
            }
            this->selectedButton = nextSelectedButton;
            this->onSelectionChange();
            e.consume();  // arrows that navigate the pause menu must not also fall to the volume sink
        }

        if(!keyboard->isAltDown() && e == KEY_UP) {
            UIPauseMenuButton *nextSelectedButton = this->buttons.back();

            // get first visible button
            for(int i = this->buttons.size() - 1; i >= 0; i--) {
                if(!this->buttons[i]->isVisible()) continue;

                nextSelectedButton = this->buttons[i];
                break;
            }

            // next selection logic
            bool next = false;
            for(int i = this->buttons.size() - 1; i >= 0; i--) {
                if(!this->buttons[i]->isVisible()) continue;

                if(next) {
                    nextSelectedButton = this->buttons[i];
                    break;
                }
                if(this->selectedButton == this->buttons[i]) next = true;
            }
            this->selectedButton = nextSelectedButton;
            this->onSelectionChange();
            e.consume();
        }

        if(this->selectedButton != nullptr && (e == KEY_ENTER || e == KEY_NUMPAD_ENTER) && this->areButtonsActive())
            this->selectedButton->click();
    }
}

void PauseOverlay::onKeyUp(KeyboardEvent &e) {
    if(e == binds::LEFT_CLICK || e == binds::LEFT_CLICK_2) this->bClick1Down = false;

    if(e == binds::RIGHT_CLICK || e == binds::RIGHT_CLICK_2) this->bClick2Down = false;
}

bool PauseOverlay::areButtonsActive() const { return engine->getTime() >= this->fButtonsActiveTime; }

void PauseOverlay::scheduleVisibilityChange(bool visible) {
    if(visible != this->bVisible) {
        this->bScheduledVisibilityChange = true;
        this->bScheduledVisibility = visible;
    }

    // HACKHACK:
    if(!visible) this->setContinueEnabled(true);
}

void PauseOverlay::updateLayout() {
    const float height = (osu->getVirtScreenHeight() / (float)this->buttons.size());
    const float half = (this->buttons.size() - 1) / 2.0f;

    float maxWidth = 0.0f;
    float maxHeight = 0.0f;
    for(auto &button : this->buttons) {
        const Image *img = button->getImage();
        if(img == nullptr) img = MISSING_TEXTURE;

        const float scale = Osu::getUIScale(256) / (411.0f * (osu->getSkin()->i_pause_continue.scale()));

        button->setBaseScale(scale, scale);
        button->setSize(img->getWidth() * scale, img->getHeight() * scale);

        if(button->getSize().x > maxWidth) maxWidth = button->getSize().x;
        if(button->getSize().y > maxHeight) maxHeight = button->getSize().y;
    }

    for(int i = 0; i < this->buttons.size(); i++) {
        vec2 newPos =
            vec2(osu->getVirtScreenWidth() / 2.0f - maxWidth / 2, (i + 1) * height - height / 2.0f - maxHeight / 2.0f);

        const float pinch = Mc::max(0.0f, (height / 2.0f - maxHeight / 2.0f));
        if((float)i < half)
            newPos.y += pinch;
        else if((float)i > half)
            newPos.y -= pinch;

        this->buttons[i]->setPos(newPos);
        this->buttons[i]->setSize(maxWidth, maxHeight);
    }

    this->onSelectionChange();
}

void PauseOverlay::onResolutionChange(vec2 newResolution) {
    this->setSize(newResolution);
    this->updateLayout();
}

CBaseUIContainer *PauseOverlay::setVisible(bool visible) {
    const bool wasVisible = this->bVisible;
    this->bVisible = visible;

    const bool can_pause = !cv::mod_no_pausing.getBool();
    if(can_pause) {
        if(visible) {
            if(!osu->getScore()->isDead()) {
                soundEngine->play(osu->getSkin()->s_pause_loop);
            }
        } else {
            soundEngine->stop(osu->getSkin()->s_fail);
            soundEngine->stop(osu->getSkin()->s_pause_loop);
        }
    }

    if(!osu->isInPlayMode()) return this;  // sanity

    this->setContinueEnabled(!osu->getMapInterface()->hasFailed());

    if(can_pause) {
        if(visible) {
            if(this->bContinueEnabled) {
                RichPresence::setBanchoStatus("Taking a break", Action::PAUSED);

                if(!BanchoState::spectators.empty()) {
                    Packet packet;
                    packet.id = OUTP_SPECTATE_FRAMES;
                    packet.write<i32>(0);
                    packet.write<u16>(0);
                    packet.write<u8>((u8)LiveReplayAction::PAUSE);
                    packet.write<ScoreFrame>(ScoreFrame::get());
                    packet.write<u16>(osu->getMapInterface()->spectator_sequence++);
                    BANCHO::Net::send_packet(packet);
                }
            } else {
                RichPresence::setBanchoStatus("Failed", Action::SUBMITTING);
            }
        } else {
            RichPresence::onPlayStart();

            if(!BanchoState::spectators.empty()) {
                Packet packet;
                packet.id = OUTP_SPECTATE_FRAMES;
                packet.write<i32>(0);
                packet.write<u16>(0);
                packet.write<u8>((u8)LiveReplayAction::UNPAUSE);
                packet.write<ScoreFrame>(ScoreFrame::get());
                packet.write<u16>(osu->getMapInterface()->spectator_sequence++);
                BANCHO::Net::send_packet(packet);
            }
        }
    }

    // reset
    this->selectedButton = nullptr;
    this->bInitialWarningArrowFlyIn = true;
    this->fWarningArrowsAnimAlpha = 0.0f;
    this->bScheduledVisibility = visible;
    this->bScheduledVisibilityChange = false;

    // delay button activation to prevent accidental clicks when opening the menu
    if(this->bVisible) {
        const float delay = cv::pausemenu_button_delay.getFloat();
        this->fButtonsActiveTime = engine->getTime() + delay;
        this->fButtonBrightnessAnim = 0.3f;
        this->fButtonBrightnessAnim.set(1.0f, delay, anim::QuadIn);
    }

    if(this->bVisible) this->updateLayout();

    osu->updateConfineCursor();
    osu->updateWindowsKeyDisable();

    if(this->bVisible != wasVisible) {
        this->fDimAnim.set(
            (this->bVisible ? 1.0f : 0.0f),
            cv::pause_anim_duration.getFloat() * (this->bVisible ? 1.0f - this->fDimAnim : this->fDimAnim),
            anim::QuadOut);
    }
    ui->getChat()->updateVisibility();
    return this;
}

void PauseOverlay::setContinueEnabled(bool continueEnabled) {
    this->bContinueEnabled = continueEnabled;
    if(this->buttons.size() > 0) this->buttons[0]->setVisible(this->bContinueEnabled);
}
