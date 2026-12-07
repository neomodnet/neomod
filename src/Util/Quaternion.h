// Copyright (c) 2013, PG, All rights reserved.
#ifndef QUATERNION_H
#define QUATERNION_H

#include "Vectors.h"

class Quaternion {
   public:
    float x, y, z, w;

    Quaternion() { this->identity(); }
    Quaternion(float x, float y, float z, float w) {
        this->x = x;
        this->y = y;
        this->z = z;
        this->w = w;
    }

    void identity() {
        this->x = this->y = this->z = 0.0f;
        this->w = 1.0f;
    }
    void normalize();

    void fromAxis(const vec3 &axis, float angleDeg);
    void fromEuler(float yawDeg, float pitchDeg, float rollDeg);

    [[nodiscard]] inline Quaternion getConjugate() const { return {-this->x, -this->y, -this->z, this->w}; }

    Quaternion operator*(const Quaternion &quat) const;
    vec3 operator*(const vec3 &vec) const;

   private:
    static constexpr float EPSILON = 0.00001f;
};

#endif
