#pragma once
// Copyright (c) 2018, PG, All rights reserved.
#include "AnimationHandler.h"
#include "CBaseUIButton.h"
#include "UniquePtr.h"

class UIAvatar;

class UserCard final : public CBaseUIButton {
    NOCOPY_NOMOVE(UserCard)
   public:
    UserCard(i32 user_id);
    ~UserCard() override;

    void draw() override;
    void tick() override;

    void updateUserStats();
    void setID(i32 new_id);

   private:
    Mc::unique_ptr<UIAvatar> avatar{nullptr};

    i32 user_id = 0;
    float fPP{0.f};
    float fAcc{0.f};
    int iLevel{0};
    float fPercentToNextLevel{0.f};

    float fPPDelta{0.f};
    AnimFloat fPPDeltaAnim{0.f};
};
