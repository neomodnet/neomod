#pragma once
// Copyright (c) 2019, Colin Brook & PG, All rights reserved.
#include "noinclude.h"

#include "Vectors_fwd.h"
#include "StaticPImpl.h"

class KeyboardEvent;

class ModFPoSu final {
    NOCOPY_NOMOVE(ModFPoSu);

   private:
    static constexpr const int SUBDIVISIONS = 4;

   public:
    ModFPoSu();
    ~ModFPoSu();

    void draw();
    void update();
    // turns the camera by the mouse motion since the last call and puts the cursor on the crosshair. update() does it
    // every frame, input handlers call it for the crosshair at the time of their event (absolute mode doesn't need it)
    void aim();

    void onResolutionChange(vec2 newResolution);

    void onKeyDown(KeyboardEvent &key);
    void onKeyUp(KeyboardEvent &key);

    [[nodiscard]] bool isCrosshairIntersectingScreen() const;

    void resetCamera();

   private:
    void onResolutionChange0Args();
    void onCurvedChange();
    void onDistanceChange();
    void onNoclipChange();
    void makeBackgroundCube();

    struct FPoSuImpl;
    StaticPImpl<FPoSuImpl, 500> m_impl;
};
