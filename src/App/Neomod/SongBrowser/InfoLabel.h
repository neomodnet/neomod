#pragma once
// Copyright (c) 2016, PG, All rights reserved.
#include "CBaseUIButton.h"

class McFont;
class DatabaseBeatmap;

class InfoLabel final : public CBaseUIButton {
   public:
    InfoLabel(f32 xPos, f32 yPos, f32 xSize, f32 ySize, std::string name);

    void draw() override;
    void updateInput(CBaseUIEventCtx &c) override;

    void onResized() override;

    void setFromBeatmap(const DatabaseBeatmap *map);

    [[nodiscard]] f32 getMinimumHeight() const;

    [[nodiscard]] i32 getBeatmapID() const { return this->iBeatmapId; }
    [[nodiscard]] i32 getBeatmapSetID() const { return this->iBeatmapSetId; }

    // the selected map's length, BPM and object count, and its difficulty settings, star rating and pp, all with the
    // mods in effect (speed included): what anything showing the selected map's stats should show ("" without one)
    [[nodiscard]] static std::string buildSongInfoString();
    [[nodiscard]] static std::string buildDiffInfoString();

   private:
    void updateScaling();
    [[nodiscard]] f32 getTitleFontRatio() const;

    McFont *titleFont;

    static constexpr f32 SPACING_MARGIN{8.f};

    // updated in updateScaling
    f32 fTitleScale{1.f};
    f32 fSubTitleScale{1.f};
    f32 fSongInfoScale{1.f};
    f32 fDiffInfoScale{1.f};
    f32 fOffsetInfoScale{1.f};

    std::string sArtist{"Artist"};
    std::string sTitle{"Title"};
    std::string sDiff{"Difficulty"};
    std::string sMapper{"Mapper"};

    i32 iLocalOffset{0};
    i32 iOnlineOffset{0};

    // custom
    i32 iBeatmapId{-1};
    i32 iBeatmapSetId{-1};
};
