#pragma once
// Copyright (c) 2019, PG, All rights reserved.
#include "ScreenBackable.h"
#include "UniquePtr.h"

class CBaseUIContainer;
class CBaseUIScrollView;
class UIContextMenu;
class UserCard;
class ScoreButton;

class UserStatsScreen final : public ScreenBackable {
    NOCOPY_NOMOVE(UserStatsScreen)
   public:
    UserStatsScreen();
    ~UserStatsScreen() override = default;

    void draw() override;
    void updateInput(CBaseUIEventCtx &c) override;

    CBaseUIContainer *setVisible(bool visible) override;

    void rebuildScoreButtons();

   private:
    void onBack() override;
    void updateLayout() override;

    UserCard *m_userCard = nullptr;
    Mc::unique_ptr<UIContextMenu> m_contextMenu{nullptr};

    CBaseUIScrollView *m_scores = nullptr;
    std::vector<ScoreButton *> m_scoreButtons;
};
