#include "core/Math.h"

#include <algorithm>
#include <cmath>

namespace tf {

double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(const Vec3& a, const Vec3& b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double length(const Vec3& a) { return std::sqrt(dot(a, a)); }
Vec3 normalized(const Vec3& a)
{
    const double l = length(a);
    return l > 1e-12 ? a * (1.0 / l) : Vec3{};
}

Vec3 Mat3::operator*(const Vec3& v) const
{
    return {m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z,
            m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
            m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z};
}

Mat3 Mat3::operator*(const Mat3& o) const
{
    Mat3 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r.m[i][j] = m[i][0] * o.m[0][j] + m[i][1] * o.m[1][j] + m[i][2] * o.m[2][j];
    return r;
}

double Mat3::determinant() const { return dot(column(0), cross(column(1), column(2))); }

Mat3 Mat3::inverse() const
{
    const double d = determinant();
    const Vec3 a = column(0), b = column(1), c = column(2);
    const Vec3 rows[3] = {cross(b, c) * (1 / d), cross(c, a) * (1 / d), cross(a, b) * (1 / d)};
    Mat3 r;
    for (int i = 0; i < 3; ++i)
        r.m[i] = {rows[i].x, rows[i].y, rows[i].z};
    return r;
}

Mat3 axisRotation(int axis, double degrees)
{
    const double a = degrees * kPi / 180.0, c = std::cos(a), s = std::sin(a);
    const int i = (axis + 1) % 3, j = (axis + 2) % 3;
    Mat3 r;
    r.m[i][i] = c;
    r.m[j][j] = c;
    r.m[i][j] = -s;
    r.m[j][i] = s;
    return r;
}

Mat3 rotationMatrix(const Vec3& e)
{
    return axisRotation(2, e.z) * axisRotation(1, e.y) * axisRotation(0, e.x);
}

Vec3 eulerFromMatrix(const Mat3& r)
{
    const double sy = -r.m[2][0];
    Vec3 e;
    if (std::abs(sy) < 1.0 - 1e-9) {
        e.x = std::atan2(r.m[2][1], r.m[2][2]);
        e.y = std::asin(sy);
        e.z = std::atan2(r.m[1][0], r.m[0][0]);
    } else { // gimbal lock: put the whole twist into Z
        e.x = 0;
        e.y = sy > 0 ? kPi / 2 : -kPi / 2;
        e.z = std::atan2(-r.m[0][1], r.m[1][1]);
    }
    e = e * (180.0 / kPi);
    for (int i = 0; i < 3; ++i) { // hide floating point noise such as -1e-15
        const double rounded = std::round(e[i] * 1e6) / 1e6;
        e[i] = rounded == 0.0 ? 0.0 : rounded;
    }
    return e;
}

Mat3 scaleMatrix(const Vec3& s)
{
    Mat3 r;
    r.m[0][0] = s.x;
    r.m[1][1] = s.y;
    r.m[2][2] = s.z;
    return r;
}

Affine Affine::inverse() const
{
    Affine r;
    r.linear = linear.inverse();
    r.translation = (r.linear * translation) * -1.0;
    return r;
}

void Bounds::add(const Vec3& p)
{
    for (int i = 0; i < 3; ++i) {
        min[i] = std::min(min[i], p[i]);
        max[i] = std::max(max[i], p[i]);
    }
}

void Bounds::add(const Bounds& b)
{
    if (b.valid()) {
        add(b.min);
        add(b.max);
    }
}

} // namespace tf
