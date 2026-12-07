#pragma once
// Copyright (c) 2015, PG, All rights reserved.
#ifndef CAMERA_H
#define CAMERA_H

#include "noinclude.h"
#include "StaticPImpl.h"

#include "Matrices_fwd.h"
#include "Vectors_fwd.h"

class Camera {
   public:
    static Matrix4 buildMatrixOrtho2D(float left, float right, float bottom, float top, float zn,
                                      float zf);  // DEPRECATED (OpenGL specific)
    static Matrix4 buildMatrixOrtho2DGLLH(float left, float right, float bottom, float top, float zn,
                                          float zf);  // OpenGL
    static Matrix4 buildMatrixOrtho2DDXLH(float left, float right, float bottom, float top, float zn,
                                          float zf);                   // DirectX
    static Matrix4 buildMatrixLookAt(vec3 eye, vec3 target, vec3 up);  // DEPRECATED
    static Matrix4 buildMatrixPerspectiveFov(float fovRad, float aspect, float zn,
                                             float zf);  // DEPRECATED (OpenGL specific)
    static Matrix4 buildMatrixPerspectiveFovVertical(float fovRad, float aspectRatioWidthToHeight, float zn,
                                                     float zf);  // DEPRECATED
    static Matrix4 buildMatrixPerspectiveFovHorizontal(float fovRad, float aspectRatioHeightToWidth, float zn,
                                                       float zf);  // DEPRECATED

   public:
    enum CAMERA_TYPE : uint8_t { CAMERA_TYPE_FIRST_PERSON, CAMERA_TYPE_ORBIT };

    Camera(vec3 pos /* = vec3(0, 0, 0) */, vec3 viewDir /* = vec3(0, 0, 1) */,
           CAMERA_TYPE camType = CAMERA_TYPE_FIRST_PERSON);
    ~Camera();
    Camera(const Camera &);
    Camera &operator=(const Camera &);
    Camera(Camera &&);
    Camera &operator=(Camera &&);

    void rotateX(float pitchDeg);
    void rotateY(float yawDeg);

    void lookAt(vec3 target);

    // set
    void setType(CAMERA_TYPE camType);
    void setPos(vec3 pos);

    // get
    [[nodiscard]] CAMERA_TYPE getType() const;
    [[nodiscard]] vec3 getPos() const;

    [[nodiscard]] vec3 getViewDirection() const;
    [[nodiscard]] vec3 getViewUp() const;
    [[nodiscard]] vec3 getViewRight() const;

   private:
    struct CamImpl;
    StaticPImpl<CamImpl, 256> m_impl;
};

#endif
