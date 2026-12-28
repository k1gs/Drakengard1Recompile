#pragma once

#include <bit>
#include <cstdint>
#if defined(_MSC_VER) || defined(__SSE2__)
#include <emmintrin.h>
#define DRAKENGARD_VU_SSE2 1
#endif

namespace drakengard {

inline float normalizeVuOperand(float value) noexcept {
    auto bits = std::bit_cast<uint32_t>(value);
    const auto exponent = bits & 0x7f800000u;
    if (exponent == 0)
        bits &= 0x80000000u;
    else if (exponent == 0x7f800000u)
        bits = (bits & 0x80000000u) | 0x7f7fffffu;
    return std::bit_cast<float>(bits);
}

#if defined(DRAKENGARD_VU_SSE2)
// Branchless 4-lane SSE2 operand normalization bit-identical to normalizeVuOperand:
// - exponent == 0x00 -> preserve sign bit only (subnormals -> +/-0.0f)
// - exponent == 0xFF -> clamp to +/-FLT_MAX (0x7F7FFFFF with original sign)
// - otherwise        -> unchanged
inline __m128 normalizeVuVec4(const float* src) noexcept {
    const __m128i raw = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src));
    const __m128i expMask = _mm_set1_epi32(0x7f800000);
    const __m128i signMask = _mm_set1_epi32(static_cast<int>(0x80000000u));
    const __m128i maxMag = _mm_set1_epi32(0x7f7fffff);
    const __m128i exp = _mm_and_si128(raw, expMask);
    const __m128i isZero = _mm_cmpeq_epi32(exp, _mm_setzero_si128());
    const __m128i isInfNan = _mm_cmpeq_epi32(exp, expMask);
    const __m128i sign = _mm_and_si128(raw, signMask);
    const __m128i clamped = _mm_or_si128(sign, maxMag);
    // Select: isZero ? sign : (isInfNan ? clamped : raw)
    const __m128i nonZero = _mm_or_si128(_mm_and_si128(isInfNan, clamped),
                                         _mm_andnot_si128(isInfNan, raw));
    const __m128i out = _mm_or_si128(_mm_and_si128(isZero, sign),
                                     _mm_andnot_si128(isZero, nonZero));
    return _mm_castsi128_ps(out);
}

inline void vuUpperAddVec(float* dst, const float* vs, const float* vt) noexcept {
    _mm_storeu_ps(dst, _mm_add_ps(normalizeVuVec4(vs), normalizeVuVec4(vt)));
}
inline void vuUpperSubVec(float* dst, const float* vs, const float* vt) noexcept {
    _mm_storeu_ps(dst, _mm_sub_ps(normalizeVuVec4(vs), normalizeVuVec4(vt)));
}
inline void vuUpperMulVec(float* dst, const float* vs, const float* vt) noexcept {
    _mm_storeu_ps(dst, _mm_mul_ps(normalizeVuVec4(vs), normalizeVuVec4(vt)));
}
inline void vuUpperMaddVec(float* dst, const float* acc, const float* vs, const float* vt) noexcept {
    _mm_storeu_ps(dst, _mm_add_ps(normalizeVuVec4(acc), _mm_mul_ps(normalizeVuVec4(vs), normalizeVuVec4(vt))));
}
inline void vuUpperMsubVec(float* dst, const float* acc, const float* vs, const float* vt) noexcept {
    _mm_storeu_ps(dst, _mm_sub_ps(normalizeVuVec4(acc), _mm_mul_ps(normalizeVuVec4(vs), normalizeVuVec4(vt))));
}
inline void vuUpperAddScalar(float* dst, const float* vs, float scalar) noexcept {
    _mm_storeu_ps(dst, _mm_add_ps(normalizeVuVec4(vs), _mm_set1_ps(scalar)));
}
inline void vuUpperSubScalar(float* dst, const float* vs, float scalar) noexcept {
    _mm_storeu_ps(dst, _mm_sub_ps(normalizeVuVec4(vs), _mm_set1_ps(scalar)));
}
inline void vuUpperMulScalar(float* dst, const float* vs, float scalar) noexcept {
    _mm_storeu_ps(dst, _mm_mul_ps(normalizeVuVec4(vs), _mm_set1_ps(scalar)));
}
inline void vuUpperMaddScalar(float* dst, const float* acc, const float* vs, float scalar) noexcept {
    _mm_storeu_ps(dst, _mm_add_ps(normalizeVuVec4(acc), _mm_mul_ps(normalizeVuVec4(vs), _mm_set1_ps(scalar))));
}
inline void vuUpperMsubScalar(float* dst, const float* acc, const float* vs, float scalar) noexcept {
    _mm_storeu_ps(dst, _mm_sub_ps(normalizeVuVec4(acc), _mm_mul_ps(normalizeVuVec4(vs), _mm_set1_ps(scalar))));
}
inline void vuUpperMaxVec(float* dst, const float* vs, const float* vt) noexcept {
    const __m128 a = normalizeVuVec4(vs);
    const __m128 b = normalizeVuVec4(vt);
    const __m128 gt = _mm_cmpgt_ps(a, b);
    _mm_storeu_ps(dst, _mm_or_ps(_mm_and_ps(gt, a), _mm_andnot_ps(gt, b)));
}
inline void vuUpperMinVec(float* dst, const float* vs, const float* vt) noexcept {
    const __m128 a = normalizeVuVec4(vs);
    const __m128 b = normalizeVuVec4(vt);
    const __m128 lt = _mm_cmplt_ps(a, b);
    _mm_storeu_ps(dst, _mm_or_ps(_mm_and_ps(lt, a), _mm_andnot_ps(lt, b)));
}
inline void vuUpperMaxScalar(float* dst, const float* vs, float scalar) noexcept {
    const __m128 a = normalizeVuVec4(vs);
    const __m128 b = _mm_set1_ps(scalar);
    const __m128 gt = _mm_cmpgt_ps(a, b);
    _mm_storeu_ps(dst, _mm_or_ps(_mm_and_ps(gt, a), _mm_andnot_ps(gt, b)));
}
inline void vuUpperMinScalar(float* dst, const float* vs, float scalar) noexcept {
    const __m128 a = normalizeVuVec4(vs);
    const __m128 b = _mm_set1_ps(scalar);
    const __m128 lt = _mm_cmplt_ps(a, b);
    _mm_storeu_ps(dst, _mm_or_ps(_mm_and_ps(lt, a), _mm_andnot_ps(lt, b)));
}
#endif

#if !defined(DRAKENGARD_VU_SSE2)
inline void vuUpperAddVec(float* dst, const float* vs, const float* vt) noexcept {
    for (int c = 0; c < 4; ++c) dst[c] = normalizeVuOperand(vs[c]) + normalizeVuOperand(vt[c]);
}
inline void vuUpperSubVec(float* dst, const float* vs, const float* vt) noexcept {
    for (int c = 0; c < 4; ++c) dst[c] = normalizeVuOperand(vs[c]) - normalizeVuOperand(vt[c]);
}
inline void vuUpperMulVec(float* dst, const float* vs, const float* vt) noexcept {
    for (int c = 0; c < 4; ++c) dst[c] = normalizeVuOperand(vs[c]) * normalizeVuOperand(vt[c]);
}
inline void vuUpperMaddVec(float* dst, const float* acc, const float* vs, const float* vt) noexcept {
    for (int c = 0; c < 4; ++c) dst[c] = normalizeVuOperand(acc[c]) + normalizeVuOperand(vs[c]) * normalizeVuOperand(vt[c]);
}
inline void vuUpperMsubVec(float* dst, const float* acc, const float* vs, const float* vt) noexcept {
    for (int c = 0; c < 4; ++c) dst[c] = normalizeVuOperand(acc[c]) - normalizeVuOperand(vs[c]) * normalizeVuOperand(vt[c]);
}
inline void vuUpperAddScalar(float* dst, const float* vs, float scalar) noexcept {
    for (int c = 0; c < 4; ++c) dst[c] = normalizeVuOperand(vs[c]) + scalar;
}
inline void vuUpperSubScalar(float* dst, const float* vs, float scalar) noexcept {
    for (int c = 0; c < 4; ++c) dst[c] = normalizeVuOperand(vs[c]) - scalar;
}
inline void vuUpperMulScalar(float* dst, const float* vs, float scalar) noexcept {
    for (int c = 0; c < 4; ++c) dst[c] = normalizeVuOperand(vs[c]) * scalar;
}
inline void vuUpperMaddScalar(float* dst, const float* acc, const float* vs, float scalar) noexcept {
    for (int c = 0; c < 4; ++c) dst[c] = normalizeVuOperand(acc[c]) + normalizeVuOperand(vs[c]) * scalar;
}
inline void vuUpperMsubScalar(float* dst, const float* acc, const float* vs, float scalar) noexcept {
    for (int c = 0; c < 4; ++c) dst[c] = normalizeVuOperand(acc[c]) - normalizeVuOperand(vs[c]) * scalar;
}
inline void vuUpperMaxVec(float* dst, const float* vs, const float* vt) noexcept {
    for (int c = 0; c < 4; ++c) { const float a = normalizeVuOperand(vs[c]), b = normalizeVuOperand(vt[c]); dst[c] = (a > b) ? a : b; }
}
inline void vuUpperMinVec(float* dst, const float* vs, const float* vt) noexcept {
    for (int c = 0; c < 4; ++c) { const float a = normalizeVuOperand(vs[c]), b = normalizeVuOperand(vt[c]); dst[c] = (a < b) ? a : b; }
}
inline void vuUpperMaxScalar(float* dst, const float* vs, float scalar) noexcept {
    for (int c = 0; c < 4; ++c) { const float a = normalizeVuOperand(vs[c]); dst[c] = (a > scalar) ? a : scalar; }
}
inline void vuUpperMinScalar(float* dst, const float* vs, float scalar) noexcept {
    for (int c = 0; c < 4; ++c) { const float a = normalizeVuOperand(vs[c]); dst[c] = (a < scalar) ? a : scalar; }
}
#endif

// An upper instruction evaluates its sources before committing its result.
// These views normalize a register only when the selected opcode reads it.
struct VuUpperLanes {
    const float* values;
    float operator[](unsigned lane) const noexcept { return normalizeVuOperand(values[lane]); }
};

struct VuUpperScalar {
    const float& value;
    operator float() const noexcept { return normalizeVuOperand(value); }
};

}
