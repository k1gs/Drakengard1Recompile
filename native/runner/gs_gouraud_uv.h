#pragma once

#include "gs_bilinear.h"
#include "runtime/gs/gs_types.h"
#include "runtime/gs/ps2_gs_common.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace drakengard {

// Conservative per-scanline horizontal span clipper for CPU GS triangle rasterization.
// Computes a double-precision [rowMinX, rowMaxX] that strictly contains every integer x
// in [minX, maxX] whose float barycentric weights (w0, w1, w2) are all >= -edgeEpsilon.
struct GsTriangleSpanClipper {
    double origXd{}, origYd{};
    double absEdge0Xd{}, absEdge0Yd{}, absEdge1Xd{}, absEdge1Yd{}, invAbsDenomd{};
    double a0{}, b0{}, a1{}, b1{}, a2{}, b2{};

    GsTriangleSpanClipper(float x0, float y0, float x1, float y1, float x2, float y2,
                          float winding, float invAbsDenom) noexcept {
        origXd = static_cast<double>(x2);
        origYd = static_cast<double>(y2);
        absEdge0Xd = std::abs(static_cast<double>(y1 - y2));
        absEdge0Yd = std::abs(static_cast<double>(x2 - x1));
        absEdge1Xd = std::abs(static_cast<double>(y2 - y0));
        absEdge1Yd = std::abs(static_cast<double>(x0 - x2));
        invAbsDenomd = static_cast<double>(invAbsDenom);
        const double scale = static_cast<double>(winding) * invAbsDenomd;
        a0 = static_cast<double>(y1 - y2) * scale;
        b0 = static_cast<double>(x2 - x1) * scale;
        a1 = static_cast<double>(y2 - y0) * scale;
        b1 = static_cast<double>(x0 - x2) * scale;
        a2 = -(a0 + a1);
        b2 = -(b0 + b1);
    }

    bool clipRow(int y, int minX, int maxX, double minDx, double maxDx, double maxAbsDx,
                 double baseEps, int& outMinX, int& outMaxX) const noexcept {
        const double dyd = (static_cast<double>(y) + 0.5) - origYd;
        const double absDyd = std::abs(dyd);
        const double err0 = 4.0e-6 * (absEdge0Xd * maxAbsDx + absEdge0Yd * absDyd) * invAbsDenomd + 1.0e-4;
        const double err1 = 4.0e-6 * (absEdge1Xd * maxAbsDx + absEdge1Yd * absDyd) * invAbsDenomd + 1.0e-4;
        const double eps0 = baseEps + err0;
        const double eps1 = baseEps + err1;
        const double eps2 = baseEps + err0 + err1 + 1.0e-4;
        double loDx = minDx;
        double hiDx = maxDx;
        const auto clipEdge = [&](double a, double rhs) noexcept -> bool {
            if (a > 1.0e-12) loDx = std::max(loDx, rhs / a);
            else if (a < -1.0e-12) hiDx = std::min(hiDx, rhs / a);
            else if (std::max(a * loDx, a * hiDx) < rhs) return false;
            return loDx <= hiDx;
        };
        if (!clipEdge(a0, -(b0 * dyd + eps0)) ||
            !clipEdge(a1, -(b1 * dyd + eps1)) ||
            !clipEdge(a2, -(1.0 + b2 * dyd + eps2))) {
            return false;
        }
        const double loPx = std::floor(loDx + origXd - 0.5) - 2.0;
        const double hiPx = std::ceil(hiDx + origXd - 0.5) + 2.0;
        outMinX = static_cast<int>(std::max(static_cast<double>(minX), loPx));
        outMaxX = static_cast<int>(std::min(static_cast<double>(maxX), hiPx));
        return outMinX <= outMaxX;
    }
};

} // namespace drakengard

#if defined(DRAKENGARD_GS_BILINEAR_SSE2)
namespace drakengard {

// Gouraud MODULATE with a single shade per vertex shared by all four channels.
// The shade is still interpolated and truncated, even when all vertices are 128.
class GsGouraudUvTriangle {
public:
    static bool supports(const GSPrimitiveBatch& batch) noexcept {
        const auto& s = batch.state;
        return s.prim.tme && s.prim.fst && s.prim.iip && s.linearFilter &&
               s.context.tex0.psm == GS_PSM_T8 && s.context.tex0.tfx == 0 && s.context.tex0.tcc != 0 &&
               std::all_of(batch.vertices.begin(), batch.vertices.end(), [](const auto& v) {
                   return v.r == v.g && v.r == v.b && v.r == v.a;
               });
    }

    GsGouraudUvTriangle(const GSPrimitiveBatch& batch, float x0, float y0, float x1, float y1,
                        float x2, float y2, float winding, float invAbsDenom) noexcept
        : originX(_mm_set1_ps(x2)), originY(y2),
          edge0X(_mm_set1_ps(y1 - y2)), edge0Y(x2 - x1),
          edge1X(_mm_set1_ps(y2 - y0)), edge1Y(x0 - x2),
          sign(_mm_set1_ps(winding)), inverseArea(_mm_set1_ps(invAbsDenom)),
          u(batch.vertices[0].u, batch.vertices[1].u, batch.vertices[2].u),
          v(batch.vertices[0].v, batch.vertices[1].v, batch.vertices[2].v),
          shade(batch.vertices[0].r, batch.vertices[1].r, batch.vertices[2].r),
          origXd(static_cast<double>(x2)), origYd(static_cast<double>(y2)),
          absEdge0Xd(std::abs(static_cast<double>(y1 - y2))),
          absEdge0Yd(std::abs(static_cast<double>(x2 - x1))),
          absEdge1Xd(std::abs(static_cast<double>(y2 - y0))),
          absEdge1Yd(std::abs(static_cast<double>(x0 - x2))),
          invAbsDenomd(std::abs(static_cast<double>(invAbsDenom))) {
        const double scale = static_cast<double>(winding) * static_cast<double>(invAbsDenom);
        a0 = static_cast<double>(y1 - y2) * scale;
        b0 = static_cast<double>(x2 - x1) * scale;
        a1 = static_cast<double>(y2 - y0) * scale;
        b1 = static_cast<double>(x0 - x2) * scale;
        a2 = -(a0 + a1);
        b2 = -(b0 + b1);
    }

    template<class Emit>
    int drawRows(int minX, int maxX, int firstY, int endY, float edgeEpsilon, Emit&& emit) const {
        if (minX > maxX || firstY >= endY) return -1;
        int lastSampledY = -1;
        const auto limit = _mm_set1_ps(-edgeEpsilon);
        const double minDx = static_cast<double>(minX) + 0.5 - origXd;
        const double maxDx = static_cast<double>(maxX) + 0.5 - origXd;
        const double maxAbsDx = std::max(std::abs(minDx), std::abs(maxDx));
        const double baseEps = static_cast<double>(edgeEpsilon);
        for (int y = firstY; y < endY; ++y) {
            const double dyd = (static_cast<double>(y) + 0.5) - origYd;
            const double absDyd = std::abs(dyd);
            const double err0 = 4.0e-6 * (absEdge0Xd * maxAbsDx + absEdge0Yd * absDyd) * invAbsDenomd + 1.0e-4;
            const double err1 = 4.0e-6 * (absEdge1Xd * maxAbsDx + absEdge1Yd * absDyd) * invAbsDenomd + 1.0e-4;
            const double eps0 = baseEps + err0;
            const double eps1 = baseEps + err1;
            const double eps2 = baseEps + err0 + err1 + 1.0e-4;
            double loDx = minDx;
            double hiDx = maxDx;
            auto clipEdge = [&](double a, double rhs) noexcept -> bool {
                if (a > 1.0e-12) loDx = std::max(loDx, rhs / a);
                else if (a < -1.0e-12) hiDx = std::min(hiDx, rhs / a);
                else if (std::max(a * loDx, a * hiDx) < rhs) return false;
                return loDx <= hiDx;
            };
            if (!clipEdge(a0, -(b0 * dyd + eps0)) ||
                !clipEdge(a1, -(b1 * dyd + eps1)) ||
                !clipEdge(a2, -(1.0 + b2 * dyd + eps2))) {
                continue;
            }
            const double loPx = std::floor(loDx + origXd - 0.5) - 2.0;
            const double hiPx = std::ceil(hiDx + origXd - 0.5) + 2.0;
            int rowMinX = static_cast<int>(std::max(static_cast<double>(minX), loPx));
            const int rowMaxX = static_cast<int>(std::min(static_cast<double>(maxX), hiPx));
            if (rowMinX > rowMaxX) continue;
            // Align down to minX + 4*k so px values are bit-identical to stepping from minX.
            rowMinX = minX + ((rowMinX - minX) & ~3);
            const float dy = (static_cast<float>(y) + 0.5f) - originY;
            const auto row0 = _mm_set1_ps(edge0Y * dy);
            const auto row1 = _mm_set1_ps(edge1Y * dy);
            auto px = _mm_add_ps(_mm_set1_ps(static_cast<float>(rowMinX)), _mm_setr_ps(0.5f, 1.5f, 2.5f, 3.5f));
            for (int x = rowMinX; x <= rowMaxX; x += 4, px = _mm_add_ps(px, _mm_set1_ps(4.0f))) {
                const auto dx = _mm_sub_ps(px, originX);
                const auto w0 = weight(edge0X, dx, row0);
                const auto w1 = weight(edge1X, dx, row1);
                const auto w2 = _mm_sub_ps(_mm_sub_ps(_mm_set1_ps(1.0f), w0), w1);
                const auto rejected = _mm_or_ps(_mm_cmplt_ps(w0, limit),
                                      _mm_or_ps(_mm_cmplt_ps(w1, limit), _mm_cmplt_ps(w2, limit)));
                unsigned covered = static_cast<unsigned>(~_mm_movemask_ps(rejected)) & 15u;
                if (x + 3 > maxX) covered &= (1u << (maxX - x + 1)) - 1;
                if (!covered) continue;

                alignas(16) float us[4], vs[4], shades[4];
                _mm_store_ps(us, u.interpolate(w0, w1, w2));
                _mm_store_ps(vs, v.interpolate(w0, w1, w2));
                _mm_store_ps(shades, shade.interpolate(w0, w1, w2));
                lastSampledY = y;
                do {
                    // Sample and blend one pixel at a time in the original X
                    // order, including reads crossing a texture-cache page.
                    const auto lane = std::countr_zero(covered);
                    emit(x + lane, y, static_cast<uint16_t>(us[lane]), static_cast<uint16_t>(vs[lane]),
                         GSInternal::clampU8(static_cast<int>(shades[lane])));
                    covered &= covered - 1;
                } while (covered);
            }
        }
        return lastSampledY;
    }

    static uint32_t modulate(uint32_t texel, uint8_t factor) noexcept {
        if (factor == 128) return texel;
        const auto channels = _mm_unpacklo_epi8(_mm_cvtsi32_si128(static_cast<int>(texel)), _mm_setzero_si128());
        // The unsigned product fits in 16 bits. After the logical shift it is
        // 0..508 and packus reproduces clampU8 for each channel.
        const auto scaled = _mm_srli_epi16(_mm_mullo_epi16(channels, _mm_set1_epi16(factor)), 7);
        return static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_packus_epi16(scaled, scaled)));
    }

private:
    struct Attribute {
        __m128 a, b, c;
        Attribute(float v0, float v1, float v2) noexcept
            : a(_mm_set1_ps(v0)), b(_mm_set1_ps(v1)), c(_mm_set1_ps(v2)) {}

        __m128 interpolate(__m128 w0, __m128 w1, __m128 w2) const noexcept {
            return _mm_add_ps(_mm_add_ps(_mm_mul_ps(a, w0), _mm_mul_ps(b, w1)), _mm_mul_ps(c, w2));
        }
    };

    __m128 weight(__m128 coefficient, __m128 dx, __m128 row) const noexcept {
        // Keep the two multiplications after the edge sum in scalar evaluation order.
        return _mm_mul_ps(_mm_mul_ps(_mm_add_ps(_mm_mul_ps(coefficient, dx), row), sign), inverseArea);
    }

    __m128 originX;
    float originY;
    __m128 edge0X;
    float edge0Y;
    __m128 edge1X;
    float edge1Y;
    __m128 sign, inverseArea;
    Attribute u, v, shade;
    double origXd{}, origYd{};
    double absEdge0Xd{}, absEdge0Yd{}, absEdge1Xd{}, absEdge1Yd{}, invAbsDenomd{};
    double a0{}, b0{}, a1{}, b1{}, a2{}, b2{};
};
}
#endif
