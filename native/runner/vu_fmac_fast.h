#pragma once

#include <array>
#include <bit>
#include <cstdint>

namespace drakengard {

// Maps 4-bit lane flags (Z=1, S=2, U=4, O=8) into VU MAC register bit positions
// before shifting left by (3 - component).
inline constexpr std::array<uint16_t, 16> kVuMacSpread = [] {
    std::array<uint16_t, 16> table{};
    for (uint32_t f = 0; f < 16u; ++f) {
        table[f] = static_cast<uint16_t>((f & 1u) | ((f & 2u) << 3) |
                                         ((f & 4u) << 6) | ((f & 8u) << 9));
    }
    return table;
}();

inline void vuNormBitsAndExp(float value, uint32_t& bits, uint32_t& exp) noexcept {
    bits = std::bit_cast<uint32_t>(value);
    exp = (bits >> 23) & 0xFFu;
    if (exp == 0u) {
        bits &= 0x80000000u;
    } else if (exp == 0xFFu) {
        bits = (bits & 0x80000000u) | 0x7F7FFFFFu;
        exp = 254u;
    }
}

enum class VuFmacKind : uint8_t { Other, AddSub, Mul, MulAdd };

inline constexpr VuFmacKind classifyVuFmacOp(uint8_t effOp) noexcept {
    if (effOp == 0x2Eu) return VuFmacKind::Other;
    if (effOp <= 0x07u || effOp == 0x20u || effOp == 0x22u || effOp == 0x24u ||
        effOp == 0x26u || effOp == 0x28u || effOp == 0x2Cu) {
        return VuFmacKind::AddSub;
    }
    if ((effOp >= 0x18u && effOp <= 0x1Bu) || effOp == 0x1Cu || effOp == 0x1Eu || effOp == 0x2Au) {
        return VuFmacKind::Mul;
    }
    if ((effOp >= 0x08u && effOp <= 0x0Fu) || effOp == 0x21u || effOp == 0x23u ||
        effOp == 0x25u || effOp == 0x27u || effOp == 0x29u || effOp == 0x2Du) {
        return VuFmacKind::MulAdd;
    }
    return VuFmacKind::Other;
}

template<class State, class ExactLaneFn, class NormalizeExactFn, class FullFallbackFn>
inline void evaluateVuFmacFlags(uint32_t upper, const State& state, float* result,
                                uint8_t dest, uint8_t laneFlags[4], uint32_t& extraSticky,
                                ExactLaneFn&& exactLane, NormalizeExactFn&& normExact,
                                FullFallbackFn&& fullFallback) {
    extraSticky = 0u;
    const uint8_t op = static_cast<uint8_t>(upper & 0x3Fu);
    const uint8_t effOp = op < 0x3Cu
                              ? op
                              : static_cast<uint8_t>((upper & 3u) | ((upper >> 4) & 0x7Cu));
    const VuFmacKind kind = classifyVuFmacOp(effOp);
    if (kind == VuFmacKind::Other) {
        fullFallback();
        return;
    }

    const uint8_t fs = static_cast<uint8_t>((upper >> 11) & 0x1Fu);
    const uint8_t ft = static_cast<uint8_t>((upper >> 16) & 0x1Fu);

    bool scalarRight = false;
    uint32_t scalarRb = 0u;
    uint32_t scalarRe = 0u;
    if (kind == VuFmacKind::Mul || kind == VuFmacKind::MulAdd) {
        if ((effOp >= 0x08u && effOp <= 0x0Fu) || (effOp >= 0x18u && effOp <= 0x1Bu)) {
            vuNormBitsAndExp(state.vf[ft][effOp & 3u], scalarRb, scalarRe);
            scalarRight = true;
        } else if (effOp == 0x1Cu || effOp == 0x21u || effOp == 0x25u) {
            vuNormBitsAndExp(state.q, scalarRb, scalarRe);
            scalarRight = true;
        } else if (effOp == 0x1Eu || effOp == 0x23u || effOp == 0x27u) {
            vuNormBitsAndExp(state.i, scalarRb, scalarRe);
            scalarRight = true;
        }
    }

    for (uint32_t c = 0; c < 4u; ++c) {
        if ((dest & (0x8u >> c)) == 0u) {
            laneFlags[c] = 0u;
            continue;
        }
        const uint32_t rbits = std::bit_cast<uint32_t>(result[c]);
        const uint32_t rexp = (rbits >> 23) & 0xFFu;
        const bool resultSafe = (rexp - 26u) <= (252u - 26u);

        if (kind == VuFmacKind::AddSub) {
            if (resultSafe) {
                laneFlags[c] = static_cast<uint8_t>((rbits >> 30) & 0x2u);
            } else {
                exactLane(c);
            }
            continue;
        }

        if (kind == VuFmacKind::Mul && resultSafe) {
            laneFlags[c] = static_cast<uint8_t>((rbits >> 30) & 0x2u);
            continue;
        }

        uint32_t lb = 0u, le = 0u;
        vuNormBitsAndExp(state.vf[fs][c], lb, le);
        uint32_t rb = scalarRb, re = scalarRe;
        if (!scalarRight) {
            vuNormBitsAndExp(state.vf[ft][c], rb, re);
        }

        if (kind == VuFmacKind::Mul) {
            if (rexp == 0u && (le == 0u || re == 0u)) {
                const uint32_t sb = (lb ^ rb) & 0x80000000u;
                result[c] = std::bit_cast<float>(sb);
                laneFlags[c] = static_cast<uint8_t>((sb >> 30) | 0x1u);
            } else {
                exactLane(c);
            }
            continue;
        }

        // MulAdd: compute product sticky flags first, then classify sum result.
        const uint32_t prodSign = ((lb ^ rb) >> 30) & 0x2u;
        bool prodSafe = false;
        bool exactZeroProd = false;
        int expSum = 0;
        if (le == 0u || re == 0u) {
            extraSticky |= prodSign | 0x1u;
            prodSafe = true;
            exactZeroProd = true;
        } else {
            expSum = static_cast<int>(le) + static_cast<int>(re) - 127;
            if (expSum >= 48 && expSum <= 251) {
                extraSticky |= prodSign;
                prodSafe = true;
            } else {
                const float lf = std::bit_cast<float>(lb);
                const float rf = std::bit_cast<float>(rb);
                float prod = lf * rf;
                const long double exactProd = static_cast<long double>(lf) * static_cast<long double>(rf);
                extraSticky |= normExact(prod, exactProd) & 0xFu;
            }
        }

        // Require |result| >= 2 * ULP(product) when product is nonzero so 1-ULP
        // truncation of float(product) cannot flip sign, reach zero, or underflow.
        if (prodSafe && resultSafe && (exactZeroProd || expSum <= static_cast<int>(rexp) + 21)) {
            laneFlags[c] = static_cast<uint8_t>((rbits >> 30) & 0x2u);
        } else {
            exactLane(c);
        }
    }
}

} // namespace drakengard
