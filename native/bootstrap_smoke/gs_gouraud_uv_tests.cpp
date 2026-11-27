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
    std::cout << "Gouraud UV coverage, sample order, truncation and modulation passed\n";
}
#else
int main() { return 77; }
#endif
