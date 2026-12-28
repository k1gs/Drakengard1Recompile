#include "gs_bilinear.h"

#if defined(DRAKENGARD_GS_BILINEAR_SSE2)
#include "gs_gouraud_uv.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <vector>

namespace {
struct Fragment {
    int x, y;
    uint16_t u, v;
    uint8_t shade;
    bool operator==(const Fragment&) const = default;
};

bool checkRows(const GSPrimitiveBatch& batch, int maxX, bool expectTruncated128) {
    const auto& a = batch.vertices[0];
    const auto& b = batch.vertices[1];
    const auto& c = batch.vertices[2];
    const float denom = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
    const float sign = denom < 0 ? -1.f : 1.f;
    const float inverse = 1.f / std::abs(denom);
    constexpr int minX = 3, minY = 6, endY = 128;
    constexpr float epsilon = 0.0001f;
    std::vector<Fragment> expected, actual;
    for (int y = minY; y < endY; ++y) {
        for (int x = minX; x <= maxX; ++x) {
            const float px = x + .5f, py = y + .5f;
            const float wa = (((b.y - c.y) * (px - c.x) + (c.x - b.x) * (py - c.y)) * sign) * inverse;
            const float wb = (((c.y - a.y) * (px - c.x) + (a.x - c.x) * (py - c.y)) * sign) * inverse;
            const float wc = 1.f - wa - wb;
            if (wa < -epsilon || wb < -epsilon || wc < -epsilon) continue;
            expected.push_back({x, y, uint16_t(a.u * wa + b.u * wb + c.u * wc),
                                      uint16_t(a.v * wa + b.v * wb + c.v * wc),
                                      uint8_t(std::clamp(int(a.r * wa + b.r * wb + c.r * wc), 0, 255))});
        }
    }
    const drakengard::GsGouraudUvTriangle triangle(batch, a.x, a.y, b.x, b.y, c.x, c.y, sign, inverse);
    const int last = triangle.drawRows(minX, maxX, minY, endY, epsilon,
        [&](int x, int y, uint16_t u, uint16_t v, uint8_t shade) { actual.push_back({x, y, u, v, shade}); });
    if (expectTruncated128 && std::ranges::find(expected, uint8_t(127), &Fragment::shade) == expected.end())
        return false;
    return !expected.empty() && last == expected.back().y && expected == actual;
}
}

int main() {
    using Triangle = drakengard::GsGouraudUvTriangle;
    GSPrimitiveBatch batch{};
    batch.vertexCount = 3;
    auto& state = batch.state;
    state.prim.type = GS_PRIM_TRIANGLE;
    state.prim.tme = state.prim.fst = state.prim.iip = state.linearFilter = true;
    state.context.tex0.psm = GS_PSM_T8;
    state.context.tex0.tcc = 1;
    batch.vertices[0] = {3.0625f, 6.1875f};
    batch.vertices[1] = {248.5625f, 11.75f};
    batch.vertices[2] = {7.875f, 126.5625f};
    const std::array<uint16_t, 3> us{2034, 2115, 2052}, vs{1007, 1018, 1027};
    for (size_t i = 0; i < batch.vertices.size(); ++i) {
        auto& vertex = batch.vertices[i];
        vertex.u = us[i];
        vertex.v = vs[i];
        vertex.r = vertex.g = vertex.b = vertex.a = 128;
    }
    if (!Triangle::supports(batch) || !checkRows(batch, 195, true)) return 1;
    std::swap(batch.vertices[0], batch.vertices[1]);
    auto& vertex = batch.vertices[1];
    vertex.r = vertex.g = vertex.b = vertex.a = 71;
    if (!Triangle::supports(batch) || !checkRows(batch, 196, false) || !checkRows(batch, 197, false)) return 2;
    ++vertex.a;
    if (Triangle::supports(batch)) return 3;
    --vertex.a;
    state.context.tex0.tcc = 0;
    if (Triangle::supports(batch)) return 4;

    constexpr uint32_t texel = 0x03ff8081;
    for (unsigned shade : {0u, 1u, 127u, 128u, 129u, 255u}) {
        uint32_t expected = 0;
        for (unsigned shift = 0; shift < 32; shift += 8)
            expected |= std::min(255u, (uint8_t(texel >> shift) * shade) / 128u) << shift;
        if (Triangle::modulate(texel, uint8_t(shade)) != expected) return 5;
    }

    // Wide-scissor slanted & partially off-screen triangles (empty rows and clipped X spans).
    state.context.tex0.tcc = 1;
    batch.vertices[0] = {420.125f, -40.5f};
    batch.vertices[1] = {780.75f, 180.25f};
    batch.vertices[2] = {150.5f, 92.875f};
    for (size_t i = 0; i < 3; ++i) {
        batch.vertices[i].u = static_cast<uint16_t>(100 + i * 320);
        batch.vertices[i].v = static_cast<uint16_t>(200 + i * 180);
        batch.vertices[i].r = batch.vertices[i].g = batch.vertices[i].b = batch.vertices[i].a =
            static_cast<uint8_t>(80 + i * 24);
    }
    if (!Triangle::supports(batch) || !checkRows(batch, 639, false)) return 6;
    batch.vertices[0] = {-100.0f, 30.0f};
    batch.vertices[1] = {60.5f, 40.25f};
    batch.vertices[2] = {12.25f, 120.75f};
    if (!Triangle::supports(batch) || !checkRows(batch, 639, false)) return 7;

    // Exact 12.4 fixed-point float-cancellation reproducer and Y-flipped variant.
    auto checkRange = [](const GSPrimitiveBatch& b, int minX, int maxX, int minY, int endY) {
        const auto& va = b.vertices[0];
        const auto& vb = b.vertices[1];
        const auto& vc = b.vertices[2];
        const float denom = (vb.y - vc.y) * (va.x - vc.x) + (vc.x - vb.x) * (va.y - vc.y);
        const float sign = denom < 0 ? -1.f : 1.f;
        const float inverse = 1.f / std::abs(denom);
        constexpr float epsilon = 0.0001f;
        std::vector<Fragment> expected, actual;
        for (int y = minY; y < endY; ++y) {
            for (int x = minX; x <= maxX; ++x) {
                const float px = x + .5f, py = y + .5f;
                const float wa = (((vb.y - vc.y) * (px - vc.x) + (vc.x - vb.x) * (py - vc.y)) * sign) * inverse;
                const float wb = (((vc.y - va.y) * (px - vc.x) + (va.x - vc.x) * (py - vc.y)) * sign) * inverse;
                const float wc = 1.f - wa - wb;
                if (wa < -epsilon || wb < -epsilon || wc < -epsilon) continue;
                expected.push_back({x, y, uint16_t(va.u * wa + vb.u * wb + vc.u * wc),
                                          uint16_t(va.v * wa + vb.v * wb + vc.v * wc),
                                          uint8_t(std::clamp(int(va.r * wa + vb.r * wb + vc.r * wc), 0, 255))});
            }
        }
        const Triangle tri(b, va.x, va.y, vb.x, vb.y, vc.x, vc.y, sign, inverse);
        const int last = tri.drawRows(minX, maxX, minY, endY, epsilon,
            [&](int x, int y, uint16_t u, uint16_t v, uint8_t shade) { actual.push_back({x, y, u, v, shade}); });
        return !expected.empty() && last == expected.back().y && expected == actual;
    };
    batch.vertices[0] = {0.9375f, 1.0f};
    batch.vertices[1] = {0.9375f, 0.9375f};
    batch.vertices[2] = {800.9375f, 800.9375f};
    if (!Triangle::supports(batch) || !checkRange(batch, 0, 801, 0, 802)) return 8;
    batch.vertices[0] = {0.9375f, 800.0f};
    batch.vertices[1] = {0.9375f, 800.0625f};
    batch.vertices[2] = {800.9375f, 0.0625f};
    if (!Triangle::supports(batch) || !checkRange(batch, 0, 801, 0, 802)) return 9;
    std::cout << "Gouraud UV coverage, sample order, truncation and modulation passed\n";
}
#else
int main() { return 77; }
#endif
