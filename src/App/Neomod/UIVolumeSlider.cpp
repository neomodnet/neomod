// Copyright (c) 2018, PG, All rights reserved.
#include "UIVolumeSlider.h"
#include "Algorithms.h"

#include <utility>

#include "AnimationHandler.h"
#include "Engine.h"
#include "Osu.h"
#include "ResourceManager.h"
#include "Font.h"
#include "Graphics.h"
#include "Icons.h"
#include "Image.h"
#include "UniString.h"

UIVolumeSlider::Resources UIVolumeSlider::imageResources{};  // shared
bool UIVolumeSlider::resourcesReady = false;

UIVolumeSlider::UIVolumeSlider(float xPos, float yPos, float xSize, float ySize, std::string name)
    : CBaseUISlider(xPos, yPos, xSize, ySize, std::move(name)) {
    this->type = TYPE::MASTER;
    this->bSelected = false;

    this->bWentMouseInside = false;

    this->font = engine->getDefaultFont();
    if(!imageResources.disabled[0]) {  // init all at once, once
        for(auto& [res, fileName, resourceName] : std::array{
                std::tuple{&imageResources.disabled[0], "ic_volume_mute_white_48dp.png", "UI_VOLUME_SLIDER_BLOCK_0"},
                std::tuple{&imageResources.enabled[0], "ic_volume_up_white_48dp.png", "UI_VOLUME_SLIDER_BLOCK_1"},
                std::tuple{&imageResources.disabled[1], "ic_music_off_48dp.png", "UI_VOLUME_SLIDER_MUSIC_0"},
                std::tuple{&imageResources.enabled[1], "ic_music_48dp.png", "UI_VOLUME_SLIDER_MUSIC_1"},
                std::tuple{&imageResources.disabled[2], "ic_effects_off_48dp.png", "UI_VOLUME_SLIDER_EFFECTS_0"},
                std::tuple{&imageResources.enabled[2], "ic_effects_48dp.png", "UI_VOLUME_SLIDER_EFFECTS_1"}}) {
            resourceManager->requestNextLoadAsync();
            *res = resourceManager->loadImage(fileName, resourceName);
        }
    }

    this->setFrameColor(rgb(0x7f7f7f));
}

UIVolumeSlider::~UIVolumeSlider() = default;

void UIVolumeSlider::drawBlock() {
    if(!resourcesReady) {
        for(const auto& type : std::array{imageResources.disabled, imageResources.enabled}) {
            for(const auto* image : type) {
                if(!image || !image->isReady()) {
                    return;
                }
            }
        }
        resourcesReady = true;
    }

    // draw icon
    const float scaleMultiplier = 0.95f + 0.2f * this->fSelectionAnim;
    const vec2 blockCenter = this->getPos() + this->blockPos() + this->vBlockSize / 2.0f;
    if(this->type == TYPE::SPEED) {
        McFont* iconFont = osu->getFontIcons();
        const std::string glyph = UniString::to_utf8(std::u32string_view{&Icons::TACHOMETER, 1});
        const float glyphHeight = iconFont->getGlyphHeight(Icons::TACHOMETER);
        const float scale = glyphHeight > 0.f ? Mc::min(1.f, this->vBlockSize.y * 0.75f / glyphHeight) : 0.f;

        g->pushTransform();
        {
            g->scale(scale, scale);
            g->translate(std::round(blockCenter.x - iconFont->getStringWidth(glyph) * scale / 2.0f),
                         std::round(blockCenter.y + glyphHeight * scale / 2.0f));
            g->setColor(Colors::WHITE);
            g->drawString(iconFont, glyph);
        }
        g->popTransform();
    } else {
        Image* img = nullptr;
        if(this->getFloat() < 0.01f)
            img = imageResources.disabled[(size_t)this->type];
        else
            img = imageResources.enabled[(size_t)this->type];

        g->pushTransform();
        {
            g->scale((this->vBlockSize.y / img->getSize().x) * scaleMultiplier,
                     (this->vBlockSize.y / img->getSize().y) * scaleMultiplier);
            g->translate(blockCenter.x, blockCenter.y + 1);
            g->setColor(Colors::WHITE);
            g->drawImage(img);
        }
        g->popTransform();
    }

    // draw percentage
    const std::string valueText = this->type == TYPE::SPEED
                                      ? fmt::format("{:.2f}x", this->getFloat())
                                      : fmt::format("{}%", (int)(std::round(this->getFloat() * 100.0f)));
    g->pushTransform();
    {
        g->translate((int)(this->getPos().x + this->getSize().x + this->getSize().x * 0.0335f),
                     (int)(this->getPos().y + this->getSize().y / 2 + this->font->getHeight() / 2));
        g->setColor(Colors::BLACK);
        g->translate(1, 1);
        g->drawString(this->font, valueText);
        g->setColor(Colors::WHITE);
        g->translate(-1, -1);
        g->drawString(this->font, valueText);
    }
    g->popTransform();
}

void UIVolumeSlider::onMouseInside() {
    CBaseUISlider::onMouseInside();

    this->bWentMouseInside = true;
}

void UIVolumeSlider::setSelected(bool selected) {
    this->bSelected = selected;

    if(this->bSelected) {
        this->setFrameColor(Colors::WHITE);
        this->fSelectionAnim.set(1.0f, 0.1f, anim::QuadOut);
        this->fSelectionAnim.append(0.0f, 0.15f, anim::QuadIn, 0.1f);
    } else {
        this->setFrameColor(rgb(0x7f7f7f));
        this->fSelectionAnim.set(0.0f, 0.15f * this->fSelectionAnim, anim::Linear);
    }
}

bool UIVolumeSlider::checkWentMouseInside() {
    const bool temp = this->bWentMouseInside;
    this->bWentMouseInside = false;
    return temp;
}

float UIVolumeSlider::getMinimumExtraTextWidth() {
    return this->getSize().x * 0.0335f * 2.0f + this->font->getStringWidth("100%");
}
