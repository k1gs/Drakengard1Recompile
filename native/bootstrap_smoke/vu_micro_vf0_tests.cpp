#include "runtime/ps2_vu1.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/ps2_memory.h"
#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <iostream>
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
}
int main() {
  try {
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
