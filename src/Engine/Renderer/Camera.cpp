// Copyright (c) 2015, PG, All rights reserved.
#include "Camera.h"

#include "Matrices.h"
#include "Quaternion.h"

Matrix4 Camera::buildMatrixOrtho2D(float left, float right, float bottom, float top, float zn, float zf) {
    Matrix4 m;
    m[0] = 2.0f / (right - left);
    m[5] = 2.0f / (top - bottom);
    m[10] = -2.0f / (zf - zn);
    m[12] = -(right + left) / (right - left);
    m[13] = -(top + bottom) / (top - bottom);
    m[14] = -(zf + zn) / (zf - zn);
    return m;
}

Matrix4 Camera::buildMatrixOrtho2DDXLH(float left, float right, float bottom, float top, float zn, float zf) {
    Matrix4 m;
    m[0] = 2.0f / (right - left);
    m[5] = 2.0f / (top - bottom);
    m[10] = 1.0f / (zf - zn);
    m[12] = -(right + left) / (right - left);
    m[13] = -(top + bottom) / (top - bottom);
    m[14] = -zn / (zf - zn);
    return m;
}

Matrix4 Camera::buildMatrixLookAt(vec3 eye, vec3 target, vec3 up) {
    const vec3 f = vec::normalize(target - eye);
    const vec3 s = vec::normalize(vec::cross(f, up));
    const vec3 u = vec::cross(s, f);
    Matrix4 m;
    m.setRow(0, vec4(s, -vec::dot(s, eye)));
    m.setRow(1, vec4(u, -vec::dot(u, eye)));
    m.setRow(2, vec4(-f, vec::dot(f, eye)));
    return m;
}

Matrix4 Camera::buildMatrixLookAtLH(vec3 eye, vec3 target, vec3 up) {
    const vec3 f = vec::normalize(target - eye);
    const vec3 s = vec::normalize(vec::cross(up, f));
    const vec3 u = vec::cross(f, s);
    Matrix4 m;
    m.setRow(0, vec4(s, -vec::dot(s, eye)));
    m.setRow(1, vec4(u, -vec::dot(u, eye)));
    m.setRow(2, vec4(f, -vec::dot(f, eye)));
    return m;
}

Matrix4 Camera::buildMatrixPerspectiveFovVertical(float fovRad, float aspectRatioWidthToHeight, float zn, float zf) {
    const float tanHalfFov = std::tan(fovRad / 2.0f);
    Matrix4 m{0.0f};
    m[0] = 1.0f / (aspectRatioWidthToHeight * tanHalfFov);
    m[5] = 1.0f / tanHalfFov;
    m[10] = -(zf + zn) / (zf - zn);
    m[11] = -1.0f;
    m[14] = -(2.0f * zf * zn) / (zf - zn);
    return m;
}

Matrix4 Camera::buildMatrixPerspectiveFovVerticalDXLH(float fovRad, float aspectRatioWidthToHeight, float zn,
                                                      float zf) {
    const float tanHalfFov = std::tan(fovRad / 2.0f);
    Matrix4 m{0.0f};
    m[0] = 1.0f / (aspectRatioWidthToHeight * tanHalfFov);
    m[5] = 1.0f / tanHalfFov;
    m[10] = zf / (zf - zn);
    m[11] = 1.0f;
    m[14] = -(zf * zn) / (zf - zn);
    return m;
}

Matrix4 Camera::buildMatrixPerspectiveFovHorizontal(float fovRad, float aspectRatioHeightToWidth, float zn, float zf) {
    float verticalFov = 2.0f * std::atan(std::tan(fovRad * 0.5f) * aspectRatioHeightToWidth);
    return buildMatrixPerspectiveFovVertical(verticalFov, 1.0f / aspectRatioHeightToWidth, zn, zf);
}

Matrix4 Camera::buildMatrixPerspectiveFovHorizontalDXLH(float fovRad, float aspectRatioHeightToWidth, float zn,
                                                        float zf) {
    float verticalFov = 2.0f * std::atan(std::tan(fovRad * 0.5f) * aspectRatioHeightToWidth);
    return buildMatrixPerspectiveFovVerticalDXLH(verticalFov, 1.0f / aspectRatioHeightToWidth, zn, zf);
}

//*************************//
//	Camera implementation  //
//*************************//

Camera::Camera(vec3 pos, vec3 viewDir) : vPos(pos), vViewDir(viewDir) { this->lookAt(pos + viewDir); }

void Camera::updateVectors() {
    Quaternion rotation;
    rotation.fromEuler(this->fRoll, this->fYaw, -this->fPitch);

    // calculate new coordinate system
    this->vViewDir = rotation * vec3{0.f, 0.f, 1.f};
    this->vViewRight = rotation * vec3{1.f, 0.f, 0.f};
    this->vViewUp = rotation * vec3{0.f, 1.f, 0.f};
}

void Camera::rotateX(float pitchDeg) {
    this->fPitch += pitchDeg;

    if(this->fPitch > 89.0f)
        this->fPitch = 89.0f;
    else if(this->fPitch < -89.0f)
        this->fPitch = -89.0f;

    this->updateVectors();
}

void Camera::rotateY(float yawDeg) {
    this->fYaw += yawDeg;

    if(this->fYaw > 360.0f)
        this->fYaw = this->fYaw - 360.0f;
    else if(this->fYaw < 0.0f)
        this->fYaw = 360.0f + this->fYaw;

    this->updateVectors();
}

void Camera::setRotation(float yawDeg, float pitchDeg, float rollDeg) {
    this->fYaw = yawDeg;
    this->fPitch = pitchDeg;
    this->fRoll = rollDeg;
    this->updateVectors();
}

void Camera::setYaw(float yawDeg) {
    this->fYaw = yawDeg;
    this->updateVectors();
}

void Camera::setPitch(float pitchDeg) {
    this->fPitch = pitchDeg;
    this->updateVectors();
}

void Camera::setRoll(float rollDeg) {
    this->fRoll = rollDeg;
    this->updateVectors();
}

void Camera::lookAt(vec3 target) {
    if(vec::length(this->vPos - target) < 0.001f) return;

    // https://stackoverflow.com/questions/1996957/conversion-euler-to-matrix-and-matrix-to-euler
    // https://gamedev.stackexchange.com/questions/50963/how-to-extract-euler-angles-from-transformation-matrix

    Matrix4 lookAtMatrix = Camera::buildMatrixLookAt(this->vPos, target, vec3{0.f, 1.f, 0.f});

    // extract Euler angles from the matrix
    const float yaw = std::atan2(-lookAtMatrix[8], lookAtMatrix[0]);
    const float pitch = std::asin(-lookAtMatrix[6]);

    this->fYaw = 180.0f + vec::degrees(yaw);
    this->fPitch = vec::degrees(pitch);

    this->updateVectors();
}
