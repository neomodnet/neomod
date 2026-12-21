#pragma once
// Copyright (c) 2016, PG, All rights reserved.

#include "CBaseUIImage.h"

class LiveScore;
class SkinImage;
struct FinishedScore;

class UIRankingScreenRankingPanel final : public CBaseUIImage {
   public:
    UIRankingScreenRankingPanel();

    void draw() override;

    void setScore(LiveScore *score);
    void setScore(const FinishedScore &score);

   private:
    void drawHitImage(const SkinImage &img, vec2 pos) const;
    void drawNumHits(int numHits, float scale, vec2 pos) const;

    u64 iScore{0};
    int iNum300s{0};
    int iNum300gs{0};
    int iNum100s{0};
    int iNum100ks{0};
    int iNum50s{0};
    int iNumMisses{0};
    int iCombo{0};
    float fAccuracy{0.0f};
    bool bPerfect{false};
};
