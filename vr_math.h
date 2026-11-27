#pragma once
#include <cmath>
#include <cstring>

namespace VRMath {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kRadToDeg = 180.0f / kPi;

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};

// Chrome Engine 6 mtx34: row-major 3x4 affine matrix.
// Row i has [Rx, Ux, Zx, Tx], where:
//   Col 0 (+0,+4,+8) = Right (+X)
//   Col 1 (+1,+5,+9) = Up    (+Y)
//   Col 2 (+2,+6,+A) = Back  (+Z = -Forward)
//   Col 3 (+3,+7,+B) = Pos   (Tx, Ty, Tz)
struct Mtx34 {
    float m[12];
};

inline Vec3 operator+(const Vec3& a, const Vec3& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline Vec3 operator-(const Vec3& a, const Vec3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline Vec3 operator*(const Vec3& a, float s) { return { a.x * s, a.y * s, a.z * s }; }

inline float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float LengthSq(const Vec3& a) { return Dot(a, a); }
inline float Length(const Vec3& a) { return std::sqrt(LengthSq(a)); }

inline Vec3 Normalize(const Vec3& a) {
    float len = Length(a);
    if (len < 1e-6f) return { 0.0f, 0.0f, -1.0f };
    float inv = 1.0f / len;
    return { a.x * inv, a.y * inv, a.z * inv };
}

inline Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

inline Quat QuatMul(const Quat& a, const Quat& b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
}

inline Quat QuatFromAxisAngle(const Vec3& axis, float radians) {
    float half = radians * 0.5f;
    float s = std::sin(half);
    return { axis.x * s, axis.y * s, axis.z * s, std::cos(half) };
}

inline Quat QuatNormalize(const Quat& q) {
    float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len < 1e-6f) return { 0.0f, 0.0f, 0.0f, 1.0f };
    float inv = 1.0f / len;
    return { q.x * inv, q.y * inv, q.z * inv, q.w * inv };
}

inline Quat QuatConjugate(const Quat& q) {
    return { -q.x, -q.y, -q.z, q.w };
}

inline Quat QuatFromTwoVectors(const Vec3& uIn, const Vec3& vIn) {
    Vec3 u = Normalize(uIn);
    Vec3 v = Normalize(vIn);
    float d = Dot(u, v);
    if (d > 0.99999f) return { 0.0f, 0.0f, 0.0f, 1.0f };
    if (d < -0.99999f) {
        Vec3 ortho = (std::fabs(u.x) < 0.8f) ? Vec3{ 1.0f, 0.0f, 0.0f } : Vec3{ 0.0f, 1.0f, 0.0f };
        Vec3 axis = Normalize(Cross(u, ortho));
        return QuatFromAxisAngle(axis, kPi);
    }
    Vec3 c = Cross(u, v);
    return QuatNormalize({ c.x, c.y, c.z, 1.0f + d });
}

inline Quat QuatFromEulerYXZ(float yawRad, float pitchRad, float rollRad) {
    Quat qy = QuatFromAxisAngle({ 0.0f, 1.0f, 0.0f }, yawRad);
    Quat qx = QuatFromAxisAngle({ 1.0f, 0.0f, 0.0f }, pitchRad);
    Quat qz = QuatFromAxisAngle({ 0.0f, 0.0f, 1.0f }, rollRad);
    return QuatNormalize(QuatMul(qy, QuatMul(qx, qz)));
}

inline Vec3 RotateVec(const Quat& q, const Vec3& v) {
    Vec3 u{ q.x, q.y, q.z };
    float s = q.w;
    Vec3 uv = Cross(u, v);
    Vec3 uuv = Cross(u, uv);
    return v + (uv * (2.0f * s)) + (uuv * 2.0f);
}

// Extract yaw around +Y from Chrome Engine forward vector (forward = -Col2)
inline float ExtractYawFromForward(const Vec3& fwd) {
    // OpenXR forward is -Z (yaw=0 -> fwd=(0,0,-1)), yaw+ rotates towards -X (CCW around +Y)
    return std::atan2(-fwd.x, -fwd.z);
}

inline void QuatToMtx34(const Quat& q, const Vec3& pos, Mtx34& out) {
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;

    out.m[0]  = 1.0f - 2.0f * (yy + zz);
    out.m[1]  = 2.0f * (xy - wz);
    out.m[2]  = 2.0f * (xz + wy);
    out.m[3]  = pos.x;

    out.m[4]  = 2.0f * (xy + wz);
    out.m[5]  = 1.0f - 2.0f * (xx + zz);
    out.m[6]  = 2.0f * (yz - wx);
    out.m[7]  = pos.y;

    out.m[8]  = 2.0f * (xz - wy);
    out.m[9]  = 2.0f * (yz + wx);
    out.m[10] = 1.0f - 2.0f * (xx + yy);
    out.m[11] = pos.z;
}

inline Vec3 Mtx34GetPos(const Mtx34& mtx) {
    return { mtx.m[3], mtx.m[7], mtx.m[11] };
}

inline Vec3 Mtx34GetRight(const Mtx34& mtx) {
    return { mtx.m[0], mtx.m[4], mtx.m[8] };
}

inline Vec3 Mtx34GetUp(const Mtx34& mtx) {
    return { mtx.m[1], mtx.m[5], mtx.m[9] };
}

inline Vec3 Mtx34GetForward(const Mtx34& mtx) {
    return { -mtx.m[2], -mtx.m[6], -mtx.m[10] };
}

inline Quat Mtx34ToQuat(const Mtx34& mtx) {
    // Normalize columns 0, 1, 2 to strip any scale from bone/model matrices
    Vec3 r = Normalize({ mtx.m[0], mtx.m[4], mtx.m[8] });
    Vec3 u = Normalize({ mtx.m[1], mtx.m[5], mtx.m[9] });
    Vec3 b = Normalize({ mtx.m[2], mtx.m[6], mtx.m[10] });

    float m00 = r.x, m01 = u.x, m02 = b.x;
    float m10 = r.y, m11 = u.y, m12 = b.y;
    float m20 = r.z, m21 = u.z, m22 = b.z;

    Quat q;
    float trace = m00 + m11 + m22;
    if (trace > 0.0f) {
        float s = std::sqrt(trace + 1.0f) * 2.0f;
        q.w = 0.25f * s;
        q.x = (m21 - m12) / s;
        q.y = (m02 - m20) / s;
        q.z = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q.w = (m21 - m12) / s;
        q.x = 0.25f * s;
        q.y = (m01 + m10) / s;
        q.z = (m02 + m20) / s;
    } else if (m11 > m22) {
        float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q.w = (m02 - m20) / s;
        q.x = (m01 + m10) / s;
        q.y = 0.25f * s;
        q.z = (m12 + m21) / s;
    } else {
        float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q.w = (m10 - m01) / s;
        q.x = (m02 + m20) / s;
        q.y = (m12 + m21) / s;
        q.z = 0.25f * s;
    }
    return QuatNormalize(q);
}

inline void ForwardUpPosToMtx34(const Vec3& fwd, const Vec3& upHint, const Vec3& pos, Mtx34& out) {
    Vec3 zBack = Normalize(fwd * -1.0f);
    Vec3 right = Normalize(Cross(upHint, zBack));
    Vec3 up = Normalize(Cross(zBack, right));

    out.m[0] = right.x;  out.m[1] = up.x;  out.m[2]  = zBack.x;  out.m[3]  = pos.x;
    out.m[4] = right.y;  out.m[5] = up.y;  out.m[6]  = zBack.y;  out.m[7]  = pos.y;
    out.m[8] = right.z;  out.m[9] = up.z;  out.m[10] = zBack.z;  out.m[11] = pos.z;
}

inline Quat QuatNlerpShortest(const Quat& a, const Quat& bIn, float t) {
    Quat b = bIn;
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f) {
        b = { -b.x, -b.y, -b.z, -b.w };
    }
    float u = 1.0f - t;
    return QuatNormalize({ a.x * u + b.x * t, a.y * u + b.y * t, a.z * u + b.z * t, a.w * u + b.w * t });
}

inline void ApplyRigidDeltaMtx34(const Mtx34& src, const Vec3& srcPivot, const Vec3& dstPivot,
                                 const Quat& qDeltaFull, float weight, Mtx34& out) {
    if (weight <= 0.0001f) {
        out = src;
        return;
    }
    Quat qDelta = (qDeltaFull.w < 0.0f)
        ? Quat{ -qDeltaFull.x, -qDeltaFull.y, -qDeltaFull.z, -qDeltaFull.w }
        : qDeltaFull;
    Quat qW = (weight >= 0.9999f) ? qDelta : QuatNlerpShortest({ 0.0f, 0.0f, 0.0f, 1.0f }, qDelta, weight);

    Vec3 c0 = RotateVec(qW, { src.m[0], src.m[4], src.m[8] });
    Vec3 c1 = RotateVec(qW, { src.m[1], src.m[5], src.m[9] });
    Vec3 c2 = RotateVec(qW, { src.m[2], src.m[6], src.m[10] });

    Vec3 pSrc = { src.m[3], src.m[7], src.m[11] };
    Vec3 pFull = dstPivot + RotateVec(qDelta, pSrc - srcPivot);
    Vec3 pOut  = pSrc + (pFull - pSrc) * weight;

    out.m[0] = c0.x; out.m[1] = c1.x; out.m[2]  = c2.x; out.m[3]  = pOut.x;
    out.m[4] = c0.y; out.m[5] = c1.y; out.m[6]  = c2.y; out.m[7]  = pOut.y;
    out.m[8] = c0.z; out.m[9] = c1.z; out.m[10] = c2.z; out.m[11] = pOut.z;
}

// In-place uniform bone scaling (DI2 UEVR body.lua 0.001 bone hiding without mesh teleport stretching)
inline void ScaleMtx34InPlace(const Mtx34& src, float scale, Mtx34& out) {
    out.m[0] = src.m[0] * scale; out.m[1] = src.m[1] * scale; out.m[2]  = src.m[2]  * scale; out.m[3]  = src.m[3];
    out.m[4] = src.m[4] * scale; out.m[5] = src.m[5] * scale; out.m[6]  = src.m[6]  * scale; out.m[7]  = src.m[7];
    out.m[8] = src.m[8] * scale; out.m[9] = src.m[9] * scale; out.m[10] = src.m[10] * scale; out.m[11] = src.m[11];
}

inline Vec3 ProjectOnPlane(const Vec3& v, const Vec3& unitNormal) {
    return v - unitNormal * Dot(v, unitNormal);
}

inline float WrapAngleRad(float rad) {
    while (rad > kPi)  rad -= 2.0f * kPi;
    while (rad < -kPi) rad += 2.0f * kPi;
    return rad;
}

inline float SignedAngleAroundAxis(const Vec3& fromDir, const Vec3& toDir, const Vec3& unitAxis) {
    Vec3 a = ProjectOnPlane(fromDir, unitAxis);
    Vec3 b = ProjectOnPlane(toDir, unitAxis);
    float la = Length(a);
    float lb = Length(b);
    if (la < 1e-5f || lb < 1e-5f) return 0.0f;
    a = a * (1.0f / la);
    b = b * (1.0f / lb);
    float sinVal = Dot(unitAxis, Cross(a, b));
    float cosVal = Dot(a, b);
    return std::atan2(sinVal, cosVal);
}

inline float DecomposeTwistAngleRad(const Quat& qRel, const Vec3& unitAxis) {
    float p = qRel.x * unitAxis.x + qRel.y * unitAxis.y + qRel.z * unitAxis.z;
    float w = qRel.w;
    if (w < 0.0f) {
        w = -w;
        p = -p;
    }
    return WrapAngleRad(2.0f * std::atan2(p, w));
}

} // namespace VRMath
