#pragma once
#include <array>

namespace tf {

constexpr double kPi = 3.14159265358979323846;

struct Vec3 {
    double x = 0, y = 0, z = 0;
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    bool operator==(const Vec3&) const = default;
    double& operator[](int i) { return i == 0 ? x : i == 1 ? y : z; }
    double operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
};

double dot(const Vec3& a, const Vec3& b);
Vec3 cross(const Vec3& a, const Vec3& b);
double length(const Vec3& a);
Vec3 normalized(const Vec3& a);

// Row-major 3x3 matrix.
struct Mat3 {
    std::array<std::array<double, 3>, 3> m{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    Vec3 operator*(const Vec3& v) const;
    Mat3 operator*(const Mat3& o) const;
    Vec3 column(int c) const { return {m[0][c], m[1][c], m[2][c]}; }
    double determinant() const;
    Mat3 inverse() const;
};

// Rotation applied as X, then Y, then Z (R = Rz * Ry * Rx). Angles in degrees.
Mat3 rotationMatrix(const Vec3& eulerDeg);
Mat3 axisRotation(int axis, double degrees);
Vec3 eulerFromMatrix(const Mat3& r);
Mat3 scaleMatrix(const Vec3& s);

// p' = linear * p + translation
struct Affine {
    Mat3 linear;
    Vec3 translation;
    Vec3 apply(const Vec3& p) const { return linear * p + translation; }
    Affine inverse() const;
    // This transform after `inner`.
    Affine operator*(const Affine& inner) const
    {
        return {linear * inner.linear, apply(inner.translation)};
    }
};

struct Bounds {
    Vec3 min{1e300, 1e300, 1e300};
    Vec3 max{-1e300, -1e300, -1e300};
    bool valid() const { return min.x <= max.x; }
    void add(const Vec3& p);
    void add(const Bounds& b);
    Vec3 center() const { return (min + max) * 0.5; }
    Vec3 size() const { return max - min; }
};

} // namespace tf
