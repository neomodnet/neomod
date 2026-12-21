#pragma once
// Copyright (c) 2015, PG, All rights reserved.
#ifndef CAMERA_H
#define CAMERA_H

#include "Matrices_fwd.h"
#include "Vectors.h"

class Camera {
   public:
    static Matrix4 buildMatrixOrtho2D(float left, float right, float bottom, float top, float zn,
                                      float zf);  // OpenGL
    static Matrix4 buildMatrixOrtho2DDXLH(float left, float right, float bottom, float top, float zn,
                                          float zf);                     // DirectX
    static Matrix4 buildMatrixLookAt(vec3 eye, vec3 target, vec3 up);    // OpenGL
    static Matrix4 buildMatrixLookAtLH(vec3 eye, vec3 target, vec3 up);  // DirectX
    static Matrix4 buildMatrixPerspectiveFovVertical(float fovRad, float aspectRatioWidthToHeight, float zn,
                                                     float zf);  // OpenGL
    static Matrix4 buildMatrixPerspectiveFovVerticalDXLH(float fovRad, float aspectRatioWidthToHeight, float zn,
                                                         float zf);  // DirectX
    static Matrix4 buildMatrixPerspectiveFovHorizontal(float fovRad, float aspectRatioHeightToWidth, float zn,
                                                       float zf);  // OpenGL
    static Matrix4 buildMatrixPerspectiveFovHorizontalDXLH(float fovRad, float aspectRatioHeightToWidth, float zn,
                                                           float zf);  // DirectX

   public:
    Camera(vec3 pos, vec3 viewDir);

    void rotateX(float pitchDeg);
    void rotateY(float yawDeg);

    void lookAt(vec3 target);

    void setPos(vec3 pos) { this->vPos = pos; }

    void setRotation(float yawDeg, float pitchDeg, float rollDeg);
    void setYaw(float yawDeg);
    void setPitch(float pitchDeg);
    void setRoll(float rollDeg);

    [[nodiscard]] vec3 getPos() const { return this->vPos; }
    [[nodiscard]] vec3 getViewDirection() const { return this->vViewDir; }
    [[nodiscard]] vec3 getViewUp() const { return this->vViewUp; }
    [[nodiscard]] vec3 getViewRight() const { return this->vViewRight; }

    [[nodiscard]] float getPitch() const { return this->fPitch; }
    [[nodiscard]] float getYaw() const { return this->fYaw; }
    [[nodiscard]] float getRoll() const { return this->fRoll; }

   private:
    void updateVectors();

    vec3 vPos;
    float fPitch{0.f};
    float fYaw{0.f};
    float fRoll{0.f};

    // relative coordinate system
    vec3 vViewDir;
    vec3 vViewRight{1.f, 0.f, 0.f};
    vec3 vViewUp{0.f, 1.f, 0.f};
};

#endif
