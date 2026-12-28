#pragma once
#include <cstdint>
#include <immintrin.h>

namespace drakengard {
// Eight independent signed 16x16 products; LO and HI each have two 64-bit halves.
// Scalar MULT/DIV's existing hi/lo and hi1/lo1 are those same halves, not a shadow cache.
template<class Context>
inline __m128i eePmulth(Context* ctx,__m128i rs,__m128i rt) {
    const auto low=_mm_mullo_epi16(rs,rt),high=_mm_mulhi_epi16(rs,rt);
    const auto p03=_mm_unpacklo_epi16(low,high),p47=_mm_unpackhi_epi16(low,high);
    ctx->lo=static_cast<uint64_t>(_mm_cvtsi128_si64(p03));
    ctx->hi=static_cast<uint64_t>(_mm_extract_epi64(p03,1));
    ctx->lo1=static_cast<uint64_t>(_mm_cvtsi128_si64(p47));
    ctx->hi1=static_cast<uint64_t>(_mm_extract_epi64(p47,1));
    return _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(p03),_mm_castsi128_ps(p47),_MM_SHUFFLE(2,0,2,0)));
}
template<class Context>
inline __m128i eePmfhlUw(const Context* ctx) {
    return _mm_set_epi32(static_cast<int32_t>(ctx->hi1>>32),static_cast<int32_t>(ctx->lo1>>32),
                         static_cast<int32_t>(ctx->hi>>32),static_cast<int32_t>(ctx->lo>>32));
}
inline __m128i eePinteh(__m128i rs,__m128i rt) {
    // Destination halfwords are rt[0],rs[0],rt[2],rs[2],rt[4],rs[4],rt[6],rs[6].
    return _mm_or_si128(_mm_and_si128(rt,_mm_set1_epi32(0xffff)),_mm_slli_epi32(rs,16));
}
}
