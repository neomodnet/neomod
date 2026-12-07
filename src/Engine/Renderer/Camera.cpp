// Copyright (c) 2015, PG, All rights reserved.
#include "Camera.h"

#include "Matrices.h"
#include "Quaternion.h"

struct Camera::CamImpl {
    void setPos(vec3 pos);

    void updateVectors();

    void lookAt(vec3 eye, vec3 target);

    // vars
    CAMERA_TYPE camType{CAMERA_TYPE_FIRST_PERSON};
    vec3 vPos{0.f};
    vec3 vOrbitTarget{0.f};
    float fOrbitDistance{5.f};

    // derived axes
    vec3 vXAxis{1.f, 0.f, 0.f};
    vec3 vYAxis{0.f, 1.f, 0.f};
    vec3 vZAxis{0.f, 0.f, 1.f};

    // rotation
    Quaternion rotation;
    float fPitch{0.f};
    float fYaw{0.f};

    // relative coordinate system
    vec3 vViewDir{0.f};
    vec3 vViewRight{1.f, 0.f, 0.f};
    vec3 vViewUp{0.f, 1.f, 0.f};
};

Matrix4 Camera::buildMatrixOrtho2D(float left, float right, float bottom, float top, float zn, float zf) {
    return buildMatrixOrtho2DGLLH(left, right, bottom, top, zn, zf);
}

Matrix4 Camera::buildMatrixOrtho2DGLLH(float left, float right, float bottom, float top, float zn, float zf) {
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

Matrix4 Camera::buildMatrixPerspectiveFov(float fovRad, float aspect, float zn, float zf) {
    return buildMatrixPerspectiveFovVertical(fovRad, aspect, zn, zf);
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

Matrix4 Camera::buildMatrixPerspectiveFovHorizontal(float fovRad, float aspectRatioHeightToWidth, float zn, float zf) {
    float verticalFov = 2.0f * std::atan(std::tan(fovRad * 0.5f) * aspectRatioHeightToWidth);
    return buildMatrixPerspectiveFovVertical(verticalFov, 1.0f / aspectRatioHeightToWidth, zn, zf);
}

//*************************//
//	Camera implementation  //
//*************************//

Camera::Camera(vec3 pos, vec3 viewDir, CAMERA_TYPE camType) : m_impl() {
    m_impl->vPos = pos;
    m_impl->vViewDir = viewDir;
    m_impl->camType = camType;

    this->lookAt(pos + viewDir);
}

Camera::~Camera() = default;

Camera::Camera(const Camera &) = default;
Camera &Camera::operator=(const Camera &) = default;
Camera::Camera(Camera &&) = default;
Camera &Camera::operator=(Camera &&) = default;

// get
Camera::CAMERA_TYPE Camera::getType() const { return m_impl->camType; }
vec3 Camera::getPos() const { return m_impl->vPos; }

vec3 Camera::getViewDirection() const { return m_impl->vViewDir; }
vec3 Camera::getViewUp() const { return m_impl->vViewUp; }
vec3 Camera::getViewRight() const { return m_impl->vViewRight; }

void Camera::CamImpl::updateVectors() {
    // update rotation
    if(this->camType == CAMERA_TYPE_FIRST_PERSON)
        this->rotation.fromEuler(0.f, this->fYaw, -this->fPitch);
    else if(this->camType == CAMERA_TYPE_ORBIT) {
        this->rotation.identity();

        // yaw
        Quaternion tempQuat;
        tempQuat.fromAxis(this->vYAxis, this->fYaw);

        this->rotation = tempQuat * this->rotation;

        // pitch
        tempQuat.fromAxis(this->vXAxis, -this->fPitch);
        this->rotation = this->rotation * tempQuat;

        this->rotation.normalize();
    }

    // calculate new coordinate system
    this->vViewDir = this->rotation * this->vZAxis;
    this->vViewRight = this->rotation * this->vXAxis;
    this->vViewUp = this->rotation * this->vYAxis;

    // update pos if we are orbiting (with the new coordinate system from above)
    if(this->camType == CAMERA_TYPE_ORBIT) this->setPos(this->vOrbitTarget);
}

void Camera::rotateX(float pitchDeg) {
    m_impl->fPitch += pitchDeg;

    if(m_impl->fPitch > 89.0f)
        m_impl->fPitch = 89.0f;
    else if(m_impl->fPitch < -89.0f)
        m_impl->fPitch = -89.0f;

    m_impl->updateVectors();
}

void Camera::rotateY(float yawDeg) {
    m_impl->fYaw += yawDeg;

    if(m_impl->fYaw > 360.0f)
        m_impl->fYaw = m_impl->fYaw - 360.0f;
    else if(m_impl->fYaw < 0.0f)
        m_impl->fYaw = 360.0f + m_impl->fYaw;

    m_impl->updateVectors();
}

void Camera::lookAt(vec3 target) { m_impl->lookAt(m_impl->vPos, target); }

void Camera::CamImpl::lookAt(vec3 eye, vec3 target) {
    if(vec::length(eye - target) < 0.001f) return;

    this->vPos = eye;

    // https://stackoverflow.com/questions/1996957/conversion-euler-to-matrix-and-matrix-to-euler
    // https://gamedev.stackexchange.com/questions/50963/how-to-extract-euler-angles-from-transformation-matrix

    Matrix4 lookAtMatrix = Camera::buildMatrixLookAt(eye, target, this->vYAxis);

    // extract Euler angles from the matrix
    const float yaw = std::atan2(-lookAtMatrix[8], lookAtMatrix[0]);
    const float pitch = std::asin(-lookAtMatrix[6]);
    /// float roll = std::atan2(lookAtMatrix[4], lookAtMatrix[5]);

    this->fYaw = 180.0f + vec::degrees(yaw);
    this->fPitch = vec::degrees(pitch);

    this->updateVectors();
}

void Camera::setType(CAMERA_TYPE camType) {
    if(camType == m_impl->camType) return;

    m_impl->camType = camType;

    if(m_impl->camType == CAMERA_TYPE_ORBIT)
        m_impl->setPos(m_impl->vOrbitTarget);
    else
        m_impl->vPos = m_impl->vOrbitTarget;
}

void Camera::setPos(vec3 pos) { m_impl->setPos(pos); }

void Camera::CamImpl::setPos(vec3 pos) {
    this->vOrbitTarget = pos;

    if(this->camType == CAMERA_TYPE_ORBIT)
        this->vPos = this->vOrbitTarget + this->vViewDir * -this->fOrbitDistance;
    else if(this->camType == CAMERA_TYPE_FIRST_PERSON)
        this->vPos = pos;
}
