// Copyright (c) 2025, kiwec, All rights reserved.
#include "BottomBar.h"

#include "AnimationHandler.h"
#include "OsuConVars.h"
#include "Engine.h"
#include "i18n.h"
#include "VolNormalization.h"
#include "BatchDiffCalc.h"
#include "OptionsOverlay.h"
#include "ScreenBackable.h"
#include "UIBackButton.h"
#include "Osu.h"
#include "Skin.h"
#include "SkinImage.h"
#include "SongBrowser.h"
#include "UI.h"
#include "UserCard.h"
#include "Font.h"
#include "SyncMutex.h"
#include "Graphics.h"
#include "Algorithms.h"

#include <atomic>
#include <cassert>
#include <utility>

namespace {

Sync::mutex export_progress_mtx;
std::atomic<float> export_progress{-1.f};
std::string export_entry;
std::string export_collection;

}  // namespace

// a button with its hover image on top; the hitbox is the size of the hover image (see SongBrowser::getSkinDimensions())
class BottomBar::SelectionButton final : public CBaseUIElement {
    NOCOPY_NOMOVE(SelectionButton)
   public:
    SelectionButton(std::string name, SkinImage Skin::*image, SkinImage Skin::*overImage, SA::delegate<void()> action)
        : CBaseUIElement(0, 0, 0, 0, std::move(name)), image(image), overImage(overImage), action(action) {}
    ~SelectionButton() override = default;

    // the hover image (the bar draws every button image beneath all of them)
    void draw() override {
        g->setColor(Colors::WHITE);
        g->setAlpha(this->alpha);
        this->drawImage(this->overImage);
    }

    void drawImage(SkinImage Skin::*which) const {
        const SkinImage &img = osu->getSkin()->*which;
        img.drawRaw(vec2(this->getPos().x, osu->getVirtScreenSize().y), SongBrowser::getSkinScale(img),
                    AnchorPoint::BOTTOM_LEFT);
    }

    void press() {
        if(!this->bMouseInside) {
            this->alpha = 1.f;
            this->alpha.set(0.0f, 0.1f, anim::Linear, 0.05f);
        }
        this->action();
    }

    SkinImage Skin::*const image;
    SkinImage Skin::*const overImage;

   protected:
    // TODO @kiwec: do hovers make sound?
    void onMouseInside() override { this->alpha.set(1.f, 0.1f, anim::Linear); }
    void onMouseOutside() override { this->alpha.set(0.0f, f32(this->alpha) * 0.1f, anim::Linear); }
    void onMouseDownInside(MouseButtonFlags /*buttons*/ = MouseButtonFlags::MF_LEFT) override { this->press(); }

   private:
    SA::delegate<void()> action;
    AnimFloat alpha;  // hover image alpha
};

BottomBar::BottomBar(ScreenBackable *screen, const Actions &actions)
    : CBaseUIContainer(0, 0, 0, 0, "songbrowser_bottombar"), screen(screen) {
    // it draws over the carousel, which is visited after it
    this->bDrawsOnTop = true;

    this->btns = {
        new SelectionButton("bottombar_mode", &Skin::i_sel_mode, &Skin::i_sel_mode_over, actions[MODE]),
        new SelectionButton("bottombar_mods", &Skin::i_sel_mods, &Skin::i_sel_mods_over, actions[MODS]),
        new SelectionButton("bottombar_random", &Skin::i_sel_random, &Skin::i_sel_random_over, actions[RANDOM]),
        new SelectionButton("bottombar_options", &Skin::i_sel_options, &Skin::i_sel_options_over, actions[OPTIONS])};

    // Yes, the order looks whack. That's the correct order.
    // The hover images are drawn in it, and where hitboxes overlap, the later button wins.
    for(const Button btn : {RANDOM, MODS, MODE, OPTIONS}) this->addBaseUIElement(this->btns[btn]);
}

void BottomBar::update_export_progress(float progress, std::string entry_being_processed,
                                       const std::string &collection) {
    export_progress.store(progress, std::memory_order_relaxed);
    Sync::scoped_lock lk(export_progress_mtx);
    export_collection = collection;
    if(progress > 0.f) export_entry = std::move(entry_being_processed);
}

void BottomBar::press_button(Button btn) {
    assert(btn < BTN_MAX);
    this->btns[btn]->press();
}

f32 BottomBar::get_min_height() { return SongBrowser::getUIScale() * 101.f; }

f32 BottomBar::get_height() const {
    f32 max = 0.f;
    for(const auto *btn : this->btns) max = Mc::max(max, btn->getSize().y);
    return Mc::max(get_min_height(), max);
}

void BottomBar::tick() {
    // laid out every frame, the hitboxes follow animated hover images
    const vec2 screen = osu->getVirtScreenSize();
    const bool is_widescreen = (screen.x / screen.y) > (4.f / 3.f);

    for(auto *btn : this->btns) btn->setSize(SongBrowser::getSkinDimensions(osu->getSkin()->*btn->overImage));
    const f32 height = this->get_height();
    this->setPos(0, screen.y - height);
    this->setSize(screen.x, height);

    f32 x = Osu::getUIScale(is_widescreen ? 140.0f : 120.0f);
    for(const auto &[btn, gap] : {std::pair{MODE, 0.f}, {MODS, 92.5f}, {RANDOM, 77.5f}, {OPTIONS, 77.5f}}) {
        x += (f32)SongBrowser::getUIScale(gap);
        this->btns[btn]->setRelPos(x, height - this->btns[btn]->getSize().y);
    }
    this->update_pos();

    CBaseUIContainer::tick();

    UserCard *userCard = osu->getUserButton();
    userCard->setSize((f32)SongBrowser::getUIScale(320.f), (f32)SongBrowser::getUIScale(75.f));
    userCard->setPos(this->btns[OPTIONS]->getPos().x + (f32)SongBrowser::getUIScale(160.f),
                     (f32)osu->getVirtScreenHeight() - userCard->getSize().y);
    userCard->tick();
}

void BottomBar::updateInput(CBaseUIEventCtx &c) {
    if(!this->bVisible) return;

    // the user card draws on top of the carousel at the bottom of the screen, so it must win the
    // click there; its bDrawsOnTop flag (set after construction) ranks it above the full-height
    // carousel scrollview that is visited later in the songbrowser walk. the buttons draw over it,
    // so they come after it
    osu->getUserButton()->updateInput(c);

    CBaseUIContainer::updateInput(c);
}

void BottomBar::draw() {
    if(!this->bVisible) return;

    const auto *skin = osu->getSkin();
    const vec2 screen_size = osu->getVirtScreenSize();

    g->pushTransform();
    {
        const f32 bar_height = get_min_height();
        const Image *img = skin->i_songselect_bot;
        g->setColor(Colors::WHITE);
        g->scale((f32)screen_size.x / (f32)img->getWidth(), bar_height / (f32)img->getHeight());
        g->translate(0, screen_size.y - bar_height);
        g->drawImage(img, AnchorPoint::TOP_LEFT);
    }
    g->popTransform();

    // don't double-draw the back button
    if(this->screen->backable && !ui->getOptionsOverlay()->isVisible()) {
        this->screen->backButton->draw();
    }

    // Draw the user card under selection elements, which can cover it for fancy effects
    // (we don't match stable perfectly, but close enough)
    osu->getUserButton()->draw();

    // Careful, these buttons are often used as overlays
    // eg. selection-mode usually covers the whole screen, drawing topbar, bottom right osu cookie etc
    g->setColor(Colors::WHITE);
    for(const auto *btn : this->btns) btn->drawImage(btn->image);

    // Ok, and now for the hover images... which are drawn in a weird order, see the constructor
    CBaseUIContainer::draw();

    // mode-osu-small (often used as overlay)
    const SkinImage &mos_img = skin->i_mode_osu_small;
    if(!mos_img.isMissingTexture()) {
        const f32 mode_x = this->btns[MODE]->getPos().x;
        const f32 mods_x = this->btns[MODS]->getPos().x;
        f32 mos_scale = SongBrowser::getSkinScale(mos_img);
        g->setBlendMode(DrawBlendMode::ADDITIVE);
        g->setColor(Colors::WHITE);
        mos_img.drawRaw(vec2(mode_x + (mods_x - mode_x) / 2.f, screen_size.y - SongBrowser::getUIScale(56.f)),
                        mos_scale, AnchorPoint::CENTER);
        g->setBlendMode(DrawBlendMode::ALPHA);
    }

    // background task busy notification
    g->setColor(rgb(0x333333));

    // XXX: move this to permanent toasts
    McFont *font = engine->getDefaultFont();
    i32 calcx = osu->getUserButton()->getPos().x + osu->getUserButton()->getSize().x + 20;
    i32 calcy = osu->getUserButton()->getPos().y + 15;
    if(BatchDiffCalc::get_maps_total() > 0) {
        std::string msg = tformat("Calculating stars ({}/{}) ...", BatchDiffCalc::get_maps_processed(),
                                  BatchDiffCalc::get_maps_total());
        g->pushTransform();
        g->translate(calcx, calcy);
        g->drawString(font, msg);
        g->popTransform();
        calcy += font->getHeight() + 10;
    }
    if(float progress = export_progress.load(std::memory_order_relaxed); progress > 0.f && progress < 1.f) {
        std::string export_entry_copy;
        std::string export_collection_copy;
        {
            Sync::scoped_lock lk(export_progress_mtx);
            export_entry_copy = export_entry;
            export_collection_copy = export_collection;
        }
        const std::string_view collection = export_collection_copy;
        std::string msg1 =
            // TRANSLATORS: {} is the name of the exported collection, or "mapset"
            tformat("Exporting {} {:.2f}%", !collection.empty() ? collection : _("mapset"), progress * 100.f);
        std::string msg2 = tformat(" {:s}", export_entry_copy);
        g->pushTransform();
        g->translate(calcx, calcy);
        g->drawString(font, msg1);
        g->translate(0, font->getHeight() + 10);
        g->drawString(font, msg2);
        g->popTransform();
        calcy += font->getHeight() + 20;
    }
    if(cv::normalize_loudness.getBool() && VolNormalization::get_total() > 0 &&
       VolNormalization::get_computed() < VolNormalization::get_total()) {
        std::string msg =
            tformat("Computing loudness ({}/{}) ...", VolNormalization::get_computed(), VolNormalization::get_total());
        g->pushTransform();
        g->translate(calcx, calcy);
        g->drawString(font, msg);
        g->popTransform();
        calcy += font->getHeight() + 10;
    }
    const auto calc_total = BatchDiffCalc::get_scores_total();
    const auto calc_computed = BatchDiffCalc::get_scores_processed();
    if(calc_total > 0 && calc_computed < calc_total) {
        std::string msg = tformat("Converting scores ({}/{}) ...", calc_computed, calc_total);
        g->pushTransform();
        g->translate(calcx, calcy);
        g->drawString(font, msg);
        g->popTransform();
        calcy += font->getHeight() + 10;
    }
}

// TODO @kiwec: default icon for mode-osu-small
