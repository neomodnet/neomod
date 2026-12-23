// Copyright (c) 2024, kiwec, All rights reserved.
#include "ScoreboardSlot.h"

#include "Algorithms.h"
#include "AnimationHandler.h"
#include "BanchoUsers.h"
#include "OsuConVars.h"
#include "Engine.h"
#include "Font.h"
#include "Osu.h"
#include "SongBrowser/SongBrowser.h"
#include "Skin.h"
#include "SkinImage.h"
#include "SString.h"
#include "UIAvatar.h"
#include "Graphics.h"

#include <cmath>

namespace {
float getScoreboardScale() { return cv::hud_scale.getFloat() * cv::hud_scoreboard_scale.getFloat(); }
}  // namespace

ScoreboardSlot::ScoreboardSlot(const SCORE_ENTRY &score, int index, bool use_dummy_avatar, int override_is_friend) {
    if(!use_dummy_avatar) {
        this->avatar = Mc::make_unique<UIAvatar>(nullptr, score.player_id, 0.f, 0.f, 0.f, 0.f);
    }
    this->score = score;
    this->index = index;

    if(override_is_friend >= 0) {
        this->is_friend = override_is_friend > 0;
    } else {
        const UserInfo *user = BANCHO::User::try_get_user_info(score.player_id);
        this->is_friend = user && user->is_friend();
    }
}

void ScoreboardSlot::drawAvatar(vec2 pos, vec2 size, float alpha) const {
    if(this->avatar) {
        this->avatar->setPos(pos);
        this->avatar->setSize(size);
        this->avatar->setVisible(true);
        this->avatar->draw_avatar(alpha);
    } else if(const auto &avatar_image = osu->getSkin()->i_user_icon; avatar_image != MISSING_TEXTURE) {
        // mostly copied from UIAvatar::drawAvatar
        g->setColor(argb(alpha, 1.f, 1.f, 1.f));
        g->pushTransform();
        {
            g->scale(size.x / avatar_image.getWidth(), size.y / avatar_image.getHeight());
            g->translate(pos.x + size.x / 2.0f, pos.y + size.y / 2.0f);
            g->drawImage(avatar_image);
        }
        g->popTransform();
    }
}

void ScoreboardSlot::draw(WinCondition scoring_metric, float start_y) const {
    g->pushTransform();

    g->setBlendMode(DrawBlendMode::PREMUL_ALPHA);

    McFont *font_normal = osu->getSongBrowserFont();
    McFont *font_bold = osu->getSongBrowserFontBold();

    const SlotColEffect cur_slot_color_effect = this->getCurSlotEffect();

    const float height = getHeight();
    const float width = std::round(height * 2.6f);  // does not include avatar_width
    const float avatar_height = height;
    const float avatar_width = avatar_height;
    const float padding = std::round(height * 0.05f);

    if(this->fFlash > 0.f && !cv::avoid_flashes.getBool()) {
        g->setColor(rgba(0xffffff, (f32)this->fFlash));

        g->fillRect(0, start_y, avatar_width + width, height);
    }

    // Draw background
    g->setColor(slot_colors[BKGND][cur_slot_color_effect]);

    g->setAlpha(0.3f);

    if(cv::hud_scoreboard_use_menubuttonbackground.getBool()) {
        // XXX: Doesn't work on resolutions more vertical than 4:3
        const float bg_scale = 0.625f * getScoreboardScale();
        const auto &bg_img = osu->getSkin()->i_menu_button_bg2;
        float oScale = bg_img.getResolutionScale() * 0.99f;
        g->fillRect(0, start_y, avatar_width, height);
        bg_img.draw(vec2(avatar_width + (bg_img.getSizeBase().x / 2) * bg_scale - (470 * oScale) * bg_scale,
                         start_y + height / 2),
                    bg_scale);
    } else {
        g->fillRect(0, start_y, avatar_width + width, height);
    }

    // Draw avatar
    this->drawAvatar({0, start_y}, {avatar_width, avatar_height}, 0.8f);

    // Draw index
    g->pushTransform();
    {
        const std::string indexString = fmt::format("{:d}", this->index + 1);
        const float scale = (avatar_height / font_bold->getHeight()) * 0.5f;
        const TextFX indexShadow{.col_text = rgba(0xffffff, 0.7f), .col_shadow = rgba(0x000000, 0.3f), .offs_px = 0.5f};

        g->scale(scale, scale);

        // * 0.9f because the returned font height isn't accurate :c
        g->translate(avatar_width / 2.0f - (font_bold->getStringWidth(indexString) * scale / 2.0f),
                     start_y + (avatar_height / 2.0f) + font_bold->getHeight() * scale / 2.0f * 0.9f);

        g->drawString(font_bold, indexString, indexShadow);
    }
    g->popTransform();

    const bool drawTextShadow = (cv::background_dim.getFloat() < 0.7f);
    TextFX textShadow{.col_shadow = drawTextShadow ? Colors::BLACK : Color{}};

    // Draw name
    const float nameScale = 0.315f;

    g->pushTransform();
    {
        g->pushClipRect(McRect(avatar_width, start_y, width, height));

        const float scale = (height / font_normal->getHeight()) * nameScale;
        g->scale(scale, scale);
        g->translate(avatar_width + padding, start_y + padding + font_normal->getHeight() * scale);

        const Color textColor = slot_colors[OTHER][cur_slot_color_effect];
        // text color is not applied in drawString if no text effects are used (e.g. text shadow with 0 alpha)
        // so set color manually in that case
        if(drawTextShadow) {
            textShadow.col_text = textColor;
        } else {
            g->setColor(textColor);
        }

        const std::string nameEllipsized = font_normal->ellipsize(this->score.name, (width - 2 * padding) / scale);
        g->drawString(font_normal, nameEllipsized, textShadow);
        g->popClipRect();
    }
    g->popTransform();

    // Draw combo
    const f32 comboScale = 0.26f;
    const f32 scoreScale = (height / font_normal->getHeight()) * comboScale;

    // draw combo
    g->pushTransform();
    {
        const std::string comboString{fmt::format("{:s}x", SString::thousands(this->score.maxCombo))};
        const float stringWidth = font_normal->getStringWidth(comboString);

        g->scale(scoreScale, scoreScale);
        g->translate(avatar_width + width - stringWidth * scoreScale - padding * 1.35f, start_y + height - 2 * padding);

        const Color textColor = slot_colors[COMBOACC][cur_slot_color_effect];
        if(drawTextShadow) {
            textShadow.col_text = textColor;
        } else {
            g->setColor(textColor);
        }

        g->drawString(font_normal, comboString, textShadow);
    }
    g->popTransform();

    // draw win condition score text
    {
        std::string wincond_based_scoretext;
        SlotColType wincond_based_coltype = OTHER;
        switch(scoring_metric) {
            case WinCondition::ACCURACY: {
                wincond_based_coltype = COMBOACC;
                wincond_based_scoretext = fmt::format("{:.2f}%", this->score.accuracy * 100.0f);
            } break;
            case WinCondition::MISSES: {
                wincond_based_scoretext = fmt::format("{:d} misses", this->score.misses);
            } break;
            case WinCondition::PP: {
                wincond_based_scoretext = fmt::format("{:.2f}pp", this->score.pp);
            } break;
            // other conditions fall through to scorev1
            default: {
                wincond_based_scoretext = SString::thousands(this->score.score);
            } break;
        }

        g->pushTransform();
        {
            g->scale(scoreScale, scoreScale);
            g->translate(avatar_width + padding * 1.35f, start_y + height - 2 * padding);

            const Color textColor = slot_colors[wincond_based_coltype][cur_slot_color_effect];
            if(drawTextShadow) {
                textShadow.col_text = textColor;
            } else {
                g->setColor(textColor);
            }

            g->drawString(font_normal, wincond_based_scoretext, textShadow);
        }
        g->popTransform();
    }

    g->setBlendMode(DrawBlendMode::ALPHA);

    g->popTransform();
}

float ScoreboardSlot::getHeight() {
    return Mc::max(1.f, std::round(osu->getVirtScreenHeight() * 0.07f * getScoreboardScale()));
}

float ScoreboardSlot::getRowY(float row) {
    const float height = getHeight();
    const float screen_height = osu->getVirtScreenHeight();
    const float center_y = screen_height * (0.5f + cv::hud_scoreboard_offset_y_percent.getFloat());
    // kept on the screen, from the top if it's too high to fit
    const float first_row_y =
        Mc::max(0.f, Mc::min(center_y - height * NUM_ROWS / 2.f, screen_height - height * NUM_ROWS));
    return std::round(first_row_y + row * height);
}

float ScoreboardSlot::getStartY(float move_percent) const {
    return getRowY(Mc::max(0.f, std::lerp(this->start_row, this->target_row, move_percent)));
}

bool ScoreboardSlot::isPassedBy(const ScoreboardSlot &other) const {
    return this->start_row >= 0.f && other.start_row > this->start_row && other.target_row < this->target_row;
}

void ScoreboardSlot::updateIndex(int new_index, int new_row, float move_percent, bool animate) {
    if(animate && this->score.highlight && new_index < this->index) {
        this->fFlash = 1.f;
        this->fFlash.set(0.0f, 0.5f, anim::QuartOut);
    }

    // longer moves skip the rows in between
    const float max_distance = animate ? NUM_ROWS - 1 : 0;
    this->start_row = Mc::clamp(std::lerp(this->start_row, this->target_row, move_percent), new_row - max_distance,
                                new_row + max_distance);
    this->target_row = (float)new_row;
    this->index = new_index;
}
