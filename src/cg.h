#pragma once
#define _USE_MATH_DEFINES
#include <cmath>

struct Vector3 {
  float x, y, z;
  
  constexpr float length() const { return sqrt(x*x+y*y+z*z); }

  constexpr void normalize() {
    float divider=length();
    x/=divider;
    y/=divider;
    z/=divider;
  }
};

constexpr Vector3 operator+(const Vector3 lhs, const Vector3 rhs) {
  return {lhs.x+rhs.x, lhs.y+rhs.y, lhs.z+rhs.z};
}

constexpr Vector3 operator-(const Vector3 lhs, const Vector3 rhs) {
  return {lhs.x-rhs.x, lhs.y-rhs.y, lhs.z-rhs.z};
}

constexpr Vector3 operator-(const Vector3 vec) {
  return {-vec.x, -vec.y, -vec.z};
}

constexpr Vector3 operator*(const Vector3 lhs, const Vector3 rhs) {
  return {lhs.x*rhs.x, lhs.y*rhs.y, lhs.z*rhs.z};
}

constexpr Vector3 operator*(const float scaler, const Vector3 vec) {
  return {scaler*vec.x, scaler*vec.y, scaler*vec.z};
}

constexpr Vector3 operator*(const Vector3 vec, const float scaler) {
  return scaler*vec;
}

constexpr Vector3 operator/(const Vector3 lhs, const Vector3 rhs) {
  return {lhs.x/rhs.x, lhs.y/rhs.y, lhs.z/rhs.z};
}

constexpr Vector3 operator/(const Vector3 vec, const float divider) {
  return {vec.x/divider, vec.y/divider, vec.z/divider};
}

constexpr float dot(const Vector3 lhs, const Vector3 rhs) {
  return lhs.x*rhs.x+lhs.y*rhs.y+lhs.z*rhs.z;
}

constexpr Vector3 cross(const Vector3 lhs, const Vector3 rhs) {
  return {lhs.y*rhs.z-lhs.z*rhs.y,
          -(lhs.x*rhs.z-lhs.z*rhs.x),
          lhs.x*rhs.y-lhs.y*rhs.x};
}

void produceOrthonormal(const Vector3 zDirection, const Vector3 yDirection,
                        Vector3 &u, Vector3 &v, Vector3 &w) {
  w=zDirection;
  w.normalize();
  u=cross(yDirection, w);
  u.normalize();
  v=cross(w, u);
}

void produceOrthonormal(const Vector3 zDirection, Vector3 &u, Vector3 &v,
                                                  Vector3 &w) {
  w=zDirection;
  w.normalize();
  v=w;
  
  if (std::abs(v.x)<std::abs(v.y))
    if (std::abs(v.x)<std::abs(v.z))
      v.x=1.0f;
    else
      v.z=1.0f;
  else
    if (std::abs(v.y)<std::abs(v.z))
      v.y=1.0f;
    else
      v.z=1.0f;
  
  u=cross(v, w);
  u.normalize();
  v=cross(w, u);  
  v.normalize();
}

constexpr float degs2rads(const float degrees) {
  return degrees/180.0*M_PI;
}
