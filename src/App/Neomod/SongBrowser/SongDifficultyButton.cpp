// Copyright (c) 2016, PG, All rights reserved.
#include "SongDifficultyButton.h"

#include "Font.h"
#include "SongBrowser.h"
#include "UI.h"

// ---

#include "AnimationHandler.h"
#include "OsuConVars.h"
#include "DatabaseBeatmap.h"
#include "Graphics.h"
#include "Osu.h"
#include "Skin.h"
#include "Algorithms.h"

void SongDifficultyButton::draw() {
    if(!this->bVisible) {
        return;
    }
    SongButton::draw();

    const bool selected = this->isSelected();
    const DatabaseBeatmap* map = this->getDatabaseBeatmap();

    const auto& skin = osu->getSkin();

    // scaling
    const vec2 pos = this->getActualPos();
    const vec2 size = this->getActualSize();

    // draw diff name
    McFont* fontBold = osu->getSongBrowserFontBold();
    const float titleScale = (size.y * this->fTitleScale) / this->font->getHeight();
    const float subTitleScale = (size.y * this->fSubTitleScale) / this->font->getHeight();
    const float diffScale = (size.y * this->fDiffScale) / fontBold->getHeight();
    g->setColor(selected ? skin->c_song_select_active_text : skin->c_song_select_inactive_text);
    g->pushTransform();
    {
        g->scale(diffScale, diffScale);
        g->translate(pos.x + this->fTextOffset,
                     pos.y + size.y * this->fTextMarginScale + this->font->getHeight() * titleScale +
                         size.y * this->fTextSpacingScale + this->font->getHeight() * subTitleScale * 0.85f +
                         size.y * this->fTextSpacingScale + fontBold->getHeight() * diffScale * 0.8f);
        g->drawString(fontBold, map->getDifficultyName());
    }
    g->popTransform();

    // draw stars
    // NOTE: stars can sometimes be infinity! (e.g. broken osu!.db database)
    float stars = map->getStarRating(StarPrecalc::active_idx);
    if(stars > 0) {
        const float starOffsetY = (size.y * 0.85);
        const float starWidth = (size.y * 0.2);
        const float starScale = starWidth / skin->i_star.getHeight();
        const int numFullStars = Mc::clamp<int>((int)stars, 0, 25);
        const float partialStarScale =
            Mc::max(0.5f, Mc::clamp<float>(stars - numFullStars, 0.0f, 1.0f));  // at least 0.5x

        g->setColor(selected ? skin->c_song_select_active_text : skin->c_song_select_inactive_text);

        const auto drawStar = [&](int i, float scale) {
            g->pushTransform();
            {
                g->scale(scale, scale);
                g->translate(pos.x + this->fTextOffset + starWidth / 2 + i * starWidth * 1.75f, pos.y + starOffsetY);
                g->drawImage(skin->i_star);
            }
            g->popTransform();
        };

        // full stars
        for(int i = 0; i < numFullStars; i++) {
            // more stars = getting bigger, up to a limit
            drawStar(i, Mc::min(starScale * 1.175f, starScale + i * 0.015f));
        }

        // partial star
        drawStar(numFullStars, starScale * partialStarScale);

        // fill leftover space up to 10 stars total (background stars)
        g->setColor(rgba(0xffffff, 0x1e));
        const float backgroundStarScale = 0.6f;

        g->setBlendMode(DrawBlendMode::ADDITIVE);
        for(int i = (numFullStars + 1); i < 10; i++) drawStar(i, starScale * backgroundStarScale);
        g->setBlendMode(DrawBlendMode::ALPHA);
    }
}

void SongDifficultyButton::tick() {
    SongButton::tick();
    if(!this->bVisible) {
        return;
    }

    const bool newOffsetPercentSelectionState = this->isIndented();

    if(this->lastOffsetState == OffsetState::UNINITIALIZED ||
       newOffsetPercentSelectionState != (this->lastOffsetState == OffsetState::SELECTED)) {
        this->lastOffsetState = newOffsetPercentSelectionState ? OffsetState::SELECTED : OffsetState::DESELECTED;
        const f32 targetAnim = newOffsetPercentSelectionState ? 1.f : 0.f;

        if(targetAnim != this->fOffsetPercentAnim) {
            this->fOffsetPercentAnim.set(targetAnim, 0.25f * (std::abs(targetAnim - this->fOffsetPercentAnim)),
                                         anim::QuadOut);
        }
    }

    this->setOffsetPercent(std::lerp(0.0f, 0.075f, this->fOffsetPercentAnim));

    ui->getSongBrowser()->maybeUpdateGrade(this->node.idx);
}

bool SongDifficultyButton::isIndented() const {
    return this->isSelected() || !ui->getSongBrowser()->isIndependentDiff(this->node);
}

void SongDifficultyButton::assign(CarouselNode node, bool shownBefore) {
    SongButton::assign(node, shownBefore);
    this->fOffsetPercentAnim.stop();
    if(shownBefore) {
        const bool offset = this->isIndented();
        this->lastOffsetState = offset ? OffsetState::SELECTED : OffsetState::DESELECTED;
        this->fOffsetPercentAnim = offset ? 1.f : 0.f;
    } else {
        this->lastOffsetState = OffsetState::UNINITIALIZED;
        this->fOffsetPercentAnim = 0.f;
    }
    this->setOffsetPercent(std::lerp(0.0f, 0.075f, this->fOffsetPercentAnim));
}

void SongDifficultyButton::resetAnimations() {
    CarouselButton::resetAnimations();

    // force reanimate in update()
    this->lastOffsetState = OffsetState::UNINITIALIZED;
    this->fOffsetPercentAnim.stop();
    this->fOffsetPercentAnim = 0.f;
}

Color SongDifficultyButton::getInactiveBackgroundColor() const {
    if(ui->getSongBrowser()->isIndependentDiff(this->node))
        return SongButton::getInactiveBackgroundColor();
    else
        return ARGB_CV_TO_COL(songbrowser_button_difficulty_inactive_color);
}
