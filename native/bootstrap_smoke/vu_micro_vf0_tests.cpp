#include "runtime/ps2_vu1.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/ps2_memory.h"
#include "vu_fmac_fast.h"
#include "vu_upper_operands.h"
#include <array>
#include <bit>
#include <cfenv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>

// These programs contain no GIF instructions. Trap unexpected collaborators.
GS::GS() = default;
void GS::processGIFPacket(const uint8_t*,uint32_t) { std::abort(); }
void PS2Memory::submitGifPacket(GifPathId,const uint8_t*,uint32_t,bool,bool) { std::abort(); }
namespace {
void check(bool value) { if(!value)throw std::runtime_error("Micro VU VF0 regression"); }
struct Result {
    std::array<float,4> stored,vf1,acc;
    uint32_t mac,status;
    uint64_t cycles;
    bool operator==(const Result&) const = default;
};
Result run(uint32_t upper,VU1Interpreter::Unit unit,std::array<float,4> input={2,3,4,5}, bool split=false) {
    auto vu=std::make_unique<VU1Interpreter>(unit); auto gs=std::make_unique<GS>();
    std::array<uint8_t,16384> data{};
    // Lower SQ.xyzw VF0,0(VI0), E-bit upper, then a NOP delay slot.
    const std::array<uint32_t,4> words{0x03e00000u,upper|0x40000000u,0x8000033cu,0x000002ffu};
    std::array<uint8_t,16> code{}; std::memcpy(code.data(),words.data(),code.size());
    std::memcpy(vu->state().vf[1],input.data(),16);
    vu->execute(code.data(),code.size(),data.data(),data.size(),*gs,nullptr,0,0,0,split ? 1 : 32);
    if (split)
        vu->resume(code.data(),code.size(),data.data(),data.size(),*gs,nullptr,0,0,31);
    Result r{};std::memcpy(r.stored.data(),data.data(),16);
    std::memcpy(r.vf1.data(),vu->state().vf[1],16);std::memcpy(r.acc.data(),vu->state().acc,16);
    r.mac=vu->state().mac;r.status=vu->state().status;r.cycles=vu->state().cycles;return r;
}

uint64_t runIntegerDependencies(VU1Interpreter::Unit unit, bool split) {
    auto vu = std::make_unique<VU1Interpreter>(unit);
    auto gs = std::make_unique<GS>();
    constexpr uint32_t nop = 0x000002ffu;
    const std::array<uint32_t,10> words{
        0x10010002u, nop,                  // IADDIU VI1, VI0, 2
        0x090f0800u, nop,                  // ILW.x VI15, 0(VI1)
        0x0bef0801u, nop,                  // ISW.xyzw VI15, 1(VI1)
        0x10007801u, nop | 0x40000000u,    // IADDIU VI0, VI15, 1 with E-bit
        0x8000033cu, nop
    };
    std::array<uint8_t,sizeof(words)> code{};
    std::memcpy(code.data(), words.data(), code.size());
    std::array<uint8_t,16384> data{};
    constexpr uint32_t input = 0x8abcu;
    std::memcpy(data.data() + 32, &input, sizeof(input));
    vu->execute(code.data(), code.size(), data.data(), data.size(), *gs, nullptr, 0, 0, 0, split ? 2 : 32);
    if (split)
        vu->resume(code.data(), code.size(), data.data(), data.size(), *gs, nullptr, 0, 0, 30);
    std::array<uint32_t,4> stored{};
    std::memcpy(stored.data(), data.data() + 48, sizeof(stored));
    check(stored == std::array<uint32_t,4>{input,input,input,input});
    check(vu->state().vi[0] == 0 && vu->state().vi[1] == 2 && vu->state().vi[15] == static_cast<int16_t>(input));
    return vu->state().cycles;
}

uint64_t runVectorWrites(VU1Interpreter::Unit unit, bool split) {
    auto vu = std::make_unique<VU1Interpreter>(unit);
    auto gs = std::make_unique<GS>();
    constexpr uint32_t upperNop = 0x000002ffu;
    constexpr uint32_t lowerNop = 0x8000033cu;
    const std::array<uint32_t,8> words{
        lowerNop, 0x01e21068u,              // ADD.xyzw VF1, VF2, VF2
        lowerNop, 0x01031868u,              // ADD.x VF1, VF3, VF3
        0x03e00800u, upperNop | 0x40000000u, // SQ.xyzw VF1, 0(VI0), E-bit
        lowerNop, upperNop
    };
    std::array<uint8_t,sizeof(words)> code{};
    std::memcpy(code.data(), words.data(), code.size());
    std::array<uint8_t,16384> data{};
    const std::array<float,4> first{2,3,4,5};
    const std::array<float,4> second{7,8,9,10};
    std::memcpy(vu->state().vf[2], first.data(), sizeof(first));
    std::memcpy(vu->state().vf[3], second.data(), sizeof(second));
    vu->execute(code.data(), code.size(), data.data(), data.size(), *gs, nullptr, 0, 0, 0, split ? 2 : 32);
    if (split)
        vu->resume(code.data(), code.size(), data.data(), data.size(), *gs, nullptr, 0, 0, 30);
    std::array<float,4> stored{};
    std::memcpy(stored.data(), data.data(), sizeof(stored));
    check(stored == std::array<float,4>{14,6,8,10});
    return vu->state().cycles;
}

void checkFlagRetirement(VU1Interpreter::Unit unit) {
    auto vu = std::make_unique<VU1Interpreter>(unit);
    auto gs = std::make_unique<GS>();
    constexpr uint32_t upperNop = 0x000002ffu, lowerNop = 0x8000033cu;
    constexpr uint32_t setStatus = (0x15u << 25) | (1u << 21) | 0x2c0u; // FSSET 0xac0
    constexpr uint32_t setClip = (0x11u << 25) | 0x234567u;
    constexpr uint32_t clip = (1u << 11) | 0x1ffu; // CLIPw.xyz VF1, VF0
    const std::array<uint32_t,14> pairs{
        setStatus, 0x01e10828u, // ADD VF0, VF1, VF1 still writes MAC.
        setClip, clip,          // FCSET supersedes the CLIP from this pair.
        lowerNop, clip,
        lowerNop, upperNop, lowerNop, upperNop, lowerNop, upperNop, lowerNop, upperNop
    };
    std::array<uint8_t,sizeof(pairs)> code{};
    std::memcpy(code.data(), pairs.data(), code.size());
    std::array<uint8_t,16384> data{};
    const std::array<float,4> input{-2,0,3,0.5f};
    std::memcpy(vu->state().vf[1], input.data(), sizeof(input));
    vu->state().status = 5;
    vu->state().clip = 0x42;
    auto execute = [&](uint32_t pc, uint32_t cycles) {
        vu->execute(code.data(), code.size(), data.data(), data.size(), *gs, nullptr, pc, 0, 0, cycles);
    };
    // A new execution drops outstanding writes; resuming preserves them.
    execute(0, 2);
    execute(24, 4);
    check(vu->state().mac == 0 && vu->state().status == 5 && vu->state().clip == 0x42);
    execute(0, 1);
    for (unsigned cycle = 2; cycle <= 6; ++cycle) {
        vu->resume(code.data(), code.size(), data.data(), data.size(), *gs, nullptr, 0, 0, 1);
        check(vu->state().mac == (cycle < 4 ? 0u : 0x84u));
        check(vu->state().status == (cycle < 4 ? 5u : 0xac5u));
        const uint32_t expectedClip = cycle < 5 ? 0x42u : cycle == 5 ? 0x234567u :
                                      ((0x234567u << 6) | 0x12u) & 0xffffffu;
        check(vu->state().clip == expectedClip);
    }
}
void checkFmacFastPathEquivalence() {
    const int prevRound = std::fegetround();
    std::fesetround(FE_TOWARDZERO);
    auto normExact = [](float& value, long double exact) -> uint8_t {
        const bool neg = std::signbit(exact);
        const long double mag = std::fabs(exact);
        const long double maxF = static_cast<long double>(std::numeric_limits<float>::max());
        const long double minF = static_cast<long double>(std::numeric_limits<float>::min());
        uint8_t flags = neg ? 0x2u : 0u;
        uint32_t bits = neg ? 0x80000000u : 0u;
        if (mag == 0.0L) {
            flags |= 0x1u;
            std::memcpy(&value, &bits, sizeof(value));
        } else if (mag > maxF) {
            flags |= 0x8u;
            bits |= 0x7F7FFFFFu;
            std::memcpy(&value, &bits, sizeof(value));
        } else if (mag < minF) {
            flags |= 0x5u;
            std::memcpy(&value, &bits, sizeof(value));
        }
        return flags;
    };
    const auto opFloat = [](float v) { return drakengard::normalizeVuOperand(v); };
    const auto makeUpper = [](uint8_t effOp, bool isAcc, uint8_t dest, uint8_t fs, uint8_t ft) -> uint32_t {
        uint32_t u = (uint32_t(dest) << 21) | (uint32_t(ft) << 16) | (uint32_t(fs) << 11);
        if (!isAcc) return u | effOp;
        return u | 0x3Cu | (uint32_t(effOp & 3u)) | ((uint32_t(effOp) & 0x7Cu) << 4);
    };
    const std::array<uint8_t, 28> ops{
        0x00, 0x01, 0x02, 0x03, // ADDbc
        0x04, 0x05, 0x06, 0x07, // SUBbc
        0x08, 0x09, 0x0A, 0x0B, // MADDbc
        0x0C, 0x0D, 0x0E, 0x0F, // MSUBbc
        0x18, 0x19, 0x1A, 0x1B, // MULbc
        0x1C, 0x1E, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25
    };
    const std::array<uint8_t, 7> moreOps{0x26, 0x27, 0x28, 0x29, 0x2A, 0x2C, 0x2D};
    const std::array<float, 18> vals{
        0.0f, -0.0f,
        std::bit_cast<float>(0x00000001u), // +subnormal
        std::bit_cast<float>(0x80000001u), // -subnormal
        std::numeric_limits<float>::min(), // FLT_MIN
        -std::numeric_limits<float>::min(),
        std::ldexp(1.0f, -101),
        -std::ldexp(1.0f, -80),
        std::ldexp(1.0f, -78),
        1.0f, -1.0f, 3.25f, -7.5f,
        std::ldexp(1.0f, 64),
        std::ldexp(1.0f, 125),
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::quiet_NaN()
    };

    auto evalExact = [&](uint32_t upper, const VU1State& st, float out[4], uint8_t dest,
                         uint8_t outFlags[4], uint32_t& outSticky) {
        const uint8_t op = uint8_t(upper & 0x3Fu);
        const uint8_t effOp = op < 0x3Cu ? op : uint8_t((upper & 3u) | ((upper >> 4) & 0x7Cu));
        const uint8_t fs = uint8_t((upper >> 11) & 0x1Fu);
        const uint8_t ft = uint8_t((upper >> 16) & 0x1Fu);
        const auto getRight = [&](uint32_t c) -> float {
            if (effOp <= 0x1Bu) return opFloat(st.vf[ft][effOp & 3u]);
            if (effOp == 0x1Cu || effOp == 0x20u || effOp == 0x21u || effOp == 0x24u || effOp == 0x25u)
                return opFloat(st.q);
            if (effOp == 0x1Eu || effOp == 0x22u || effOp == 0x23u || effOp == 0x26u || effOp == 0x27u)
                return opFloat(st.i);
            return opFloat(st.vf[ft][c]);
        };
        outSticky = 0u;
        for (uint32_t c = 0; c < 4u; ++c) {
            outFlags[c] = 0u;
            if ((dest & (0x8u >> c)) == 0u) continue;
            const float a = opFloat(st.vf[fs][c]);
            const float b = getRight(c);
            const float acc = opFloat(st.acc[c]);
            long double exact = 0.0L;
            if (effOp <= 0x03u || effOp == 0x20u || effOp == 0x22u || effOp == 0x28u) {
                out[c] = a + b;
                exact = static_cast<long double>(a) + static_cast<long double>(b);
            } else if (effOp <= 0x07u || effOp == 0x24u || effOp == 0x26u || effOp == 0x2Cu) {
                out[c] = a - b;
                exact = static_cast<long double>(a) - static_cast<long double>(b);
            } else if ((effOp >= 0x18u && effOp <= 0x1Eu) || effOp == 0x2Au) {
                out[c] = a * b;
                exact = static_cast<long double>(a) * static_cast<long double>(b);
            } else if ((effOp >= 0x08u && effOp <= 0x0Bu) || effOp == 0x21u || effOp == 0x23u || effOp == 0x29u) {
                out[c] = acc + a * b;
                exact = static_cast<long double>(acc) + static_cast<long double>(a) * static_cast<long double>(b);
                float p = a * b;
                outSticky |= normExact(p, static_cast<long double>(a) * static_cast<long double>(b)) & 0xFu;
            } else {
                out[c] = acc - a * b;
                exact = static_cast<long double>(acc) - static_cast<long double>(a) * static_cast<long double>(b);
                float p = a * b;
                outSticky |= normExact(p, static_cast<long double>(a) * static_cast<long double>(b)) & 0xFu;
            }
            outFlags[c] = normExact(out[c], exact);
        }
    };

    const auto runOp = [&](uint8_t effOp, bool isAcc) {
        VU1State st{};
        for (size_t i = 0; i < vals.size(); ++i) {
            const float a0 = vals[i];
            const float b0 = vals[(i * 5 + 3) % vals.size()];
            const float acc0 = (i % 3 == 0) ? -(opFloat(a0) * opFloat(b0)) : vals[(i * 7 + 1) % vals.size()];
            const float acc1 = (i % 4 == 0) ? -(opFloat(a0) * opFloat(b0) + std::ldexp(std::fabs(opFloat(a0) * opFloat(b0)), -23)) : -acc0;
            st.vf[1][0] = a0; st.vf[1][1] = -a0; st.vf[1][2] = vals[(i + 6) % vals.size()]; st.vf[1][3] = a0;
            st.vf[2][0] = b0; st.vf[2][1] = vals[(i + 9) % vals.size()]; st.vf[2][2] = -b0; st.vf[2][3] = b0;
            st.acc[0] = acc0; st.acc[1] = acc1; st.acc[2] = acc0; st.acc[3] = 0.0f;
            st.q = b0;
            st.i = -b0;
            const uint8_t dest = static_cast<uint8_t>((i == 0) ? 0u : ((i % 15u) + 1u));
            const uint32_t upper = makeUpper(effOp, isAcc, dest, 1u, 2u);
            float refOut[4]{}, fastOut[4]{};
            uint8_t refFlags[4]{}, fastFlags[4]{};
            uint32_t refSticky = 0u, fastSticky = 0u;
            evalExact(upper, st, refOut, dest, refFlags, refSticky);
            // Populate fastOut with the same raw float result execUpper produces.
            std::memcpy(fastOut, refOut, sizeof(fastOut));
            const uint8_t op = uint8_t(upper & 0x3Fu);
            const uint8_t e = op < 0x3Cu ? op : uint8_t((upper & 3u) | ((upper >> 4) & 0x7Cu));
            for (uint32_t c = 0; c < 4u; ++c) {
                if ((dest & (0x8u >> c)) == 0u) continue;
                const float a = opFloat(st.vf[1][c]);
                const float b = (e <= 0x1Bu) ? opFloat(st.vf[2][e & 3u]) :
                                (e == 0x1Cu || e == 0x20u || e == 0x21u || e == 0x24u || e == 0x25u) ? opFloat(st.q) :
                                (e == 0x1Eu || e == 0x22u || e == 0x23u || e == 0x26u || e == 0x27u) ? opFloat(st.i) :
                                opFloat(st.vf[2][c]);
                const float acc = opFloat(st.acc[c]);
                if (e <= 0x03u || e == 0x20u || e == 0x22u || e == 0x28u) fastOut[c] = a + b;
                else if (e <= 0x07u || e == 0x24u || e == 0x26u || e == 0x2Cu) fastOut[c] = a - b;
                else if ((e >= 0x18u && e <= 0x1Eu) || e == 0x2Au) fastOut[c] = a * b;
                else if ((e >= 0x08u && e <= 0x0Bu) || e == 0x21u || e == 0x23u || e == 0x29u) fastOut[c] = acc + a * b;
                else fastOut[c] = acc - a * b;
            }
            drakengard::evaluateVuFmacFlags(
                upper, st, fastOut, dest, fastFlags, fastSticky,
                [&](uint32_t c) {
                    const float a = opFloat(st.vf[1][c]);
                    const float b = (e <= 0x1Bu) ? opFloat(st.vf[2][e & 3u]) :
                                    (e == 0x1Cu || e == 0x20u || e == 0x21u || e == 0x24u || e == 0x25u) ? opFloat(st.q) :
                                    (e == 0x1Eu || e == 0x22u || e == 0x23u || e == 0x26u || e == 0x27u) ? opFloat(st.i) :
                                    opFloat(st.vf[2][c]);
                    const float acc = opFloat(st.acc[c]);
                    long double exact = 0.0L;
                    if (e <= 0x03u || e == 0x20u || e == 0x22u || e == 0x28u) exact = static_cast<long double>(a) + b;
                    else if (e <= 0x07u || e == 0x24u || e == 0x26u || e == 0x2Cu) exact = static_cast<long double>(a) - b;
                    else if ((e >= 0x18u && e <= 0x1Eu) || e == 0x2Au) exact = static_cast<long double>(a) * b;
                    else if ((e >= 0x08u && e <= 0x0Bu) || e == 0x21u || e == 0x23u || e == 0x29u) exact = static_cast<long double>(acc) + static_cast<long double>(a) * b;
                    else exact = static_cast<long double>(acc) - static_cast<long double>(a) * b;
                    fastFlags[c] = normExact(fastOut[c], exact);
                },
                normExact,
                [&]() { throw std::runtime_error("Unexpected full fallback in FMAC fast-path test"); });
            check(fastSticky == refSticky);
            for (uint32_t c = 0; c < 4u; ++c) {
                check(fastFlags[c] == refFlags[c]);
                if ((dest & (0x8u >> c)) != 0u)
                    check(std::bit_cast<uint32_t>(fastOut[c]) == std::bit_cast<uint32_t>(refOut[c]));
            }
        }
    };
    for (uint8_t effOp : ops) { runOp(effOp, false); runOp(effOp, true); }
    for (uint8_t effOp : moreOps) { runOp(effOp, false); runOp(effOp, true); }
    std::fesetround(prevRound);
}
}
int main() {
  try {
    checkFmacFastPathEquivalence();
    const std::array<float,4> constant{0,0,0,1};
    for(auto unit:{VU1Interpreter::Unit::VU0,VU1Interpreter::Unit::VU1}) {
        using WordLanes = std::array<uint32_t,4>;
        const WordLanes raw{0x80000001u,0x7f800000u,0xff800003u,0x00800000u};
        const auto operands = std::bit_cast<std::array<float,4>>(raw);
        // MAX.xyzw VF1,VF1,VF1 normalizes inputs, NOP leaves their bits intact.
        check(std::bit_cast<WordLanes>(run(0x01e1086bu,unit,operands).vf1) ==
              WordLanes{0x80000000u,0x7f7fffffu,0xff7fffffu,0x00800000u});
        check(std::bit_cast<WordLanes>(run(0x000002ffu,unit,operands).vf1) == raw);
        // ITOF0.xyzw VF1,VF1 reads the original integer lane bits.
        const auto words = std::bit_cast<std::array<float,4>>(WordLanes{1u,0xffffffffu,0x80000000u,0u});
        check(run(0x01e1093cu,unit,words).vf1 == std::array<float,4>{1,-1,-2147483648.0f,0});
        check(run(0x000002ffu,unit).stored==constant); // NOP control.
        auto nonzero=run(0x01e10868u,unit); // ADD VF1,VF1,VF1.
        check(nonzero.stored==constant && nonzero.vf1==std::array<float,4>{4,6,8,10});
        check(run(0x01e10868u,unit,{2,3,4,5},true)==nonzero);
        check(runIntegerDependencies(unit, false) == runIntegerDependencies(unit, true));
        check(runVectorWrites(unit, false) == runVectorWrites(unit, true));
        checkFlagRetirement(unit);
        check(run(0x01e10828u,unit).stored==constant); // Same-pair ADD VF0 + SQ VF0.
        auto flags=run(0x01e10828u,unit,{-2,0,3,0.5f});
        check(flags.stored==constant && flags.mac==0x84u && (flags.status&0xc3u)==0xc3u);
        auto masked=run(0x01810828u,unit,{-2,0,3,0.5f}); // Only X/Y participate.
        check(masked.stored==constant && masked.mac==0x84u);
        auto acc=run(0x01e1083cu,unit); // ADDAX ACC,VF1,VF1x.
        check(acc.stored==constant && acc.acc==std::array<float,4>{4,5,6,7});
    }
    std::cout<<"VU0/VU1 same-pair VF0 store, flags, masks, VF1 and ACC controls passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr<<error.what()<<'\n'; return 1;
  }
}
