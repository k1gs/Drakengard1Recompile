#pragma once
#include <immintrin.h>

namespace drakengard {
// VU compares signed-magnitude encodings, including exponent255 and denormals,
// rather than applying IEEE unordered/NaN rules. No normalization or flag writes.
// Crosscheck: https://github.com/PCSX2/pcsx2/blob/master/pcsx2/VUops.cpp (fp_min/fp_max).
inline __m128i vuOrderKey(__m128i bits) {
    return _mm_xor_si128(bits,_mm_and_si128(_mm_srai_epi32(bits,31),_mm_set1_epi32(0x7fffffff)));
}
inline __m128 vuMin(__m128 a,__m128 b) {
    const auto x=_mm_castps_si128(a),y=_mm_castps_si128(b);
    const auto select=_mm_cmpgt_epi32(vuOrderKey(y),vuOrderKey(x));
    return _mm_castsi128_ps(_mm_xor_si128(y,_mm_and_si128(select,_mm_xor_si128(x,y))));
}
inline __m128 vuMax(__m128 a,__m128 b) {
    const auto x=_mm_castps_si128(a),y=_mm_castps_si128(b);
    const auto select=_mm_cmpgt_epi32(vuOrderKey(x),vuOrderKey(y));
    return _mm_castsi128_ps(_mm_xor_si128(y,_mm_and_si128(select,_mm_xor_si128(x,y))));
}
}
