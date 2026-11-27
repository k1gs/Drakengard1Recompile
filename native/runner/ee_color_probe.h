#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <immintrin.h>
#include <stdexcept>

namespace drakengard {
class EeColorProbe {
    struct History { std::array<uint32_t,18> values{};uint64_t calls{};unsigned records{};bool seen{}; };
    struct Caller { uint32_t ra{};std::array<std::array<History,3>,4> history{}; };
    struct Pending {
        bool valid{},eligible{},hasCoefficient{};
        uint64_t id{};uint32_t ra{},sp{},s1{},f12{},ui{},vm{},phase{},window{};
        std::array<uint32_t,4> a0{},a1{},coefficient{},player{};
        uint32_t infantryClass{},owner{};bool liveInfantry{};
        History* history{};
    } pending;
    std::array<Caller,128> callers{};
    uint64_t ordinal{};
    static void checkPair(const Pending& p,uint32_t ra,uint32_t sp) {
        if(!p.valid || p.ra!=ra || p.sp!=sp)throw std::runtime_error("Unpaired direct color observation");
    }
public:
    void enter(const uint8_t* ram,uint32_t ra,uint32_t sp,uint32_t s1,uint32_t f12,__m128i a0,__m128i a1,const char* path) {
        if(!path || !*path)return;
        if(pending.valid)throw std::runtime_error("Nested direct color entry in verified leaf");
        const auto range=[](uint32_t a,uint32_t n){return a<=0x2000000u && n<=0x2000000u-a;};
        const auto word=[&](uint32_t a){if(!ram || !range(a,4))throw std::runtime_error("Color observation outside EE RAM");uint32_t v;std::memcpy(&v,ram+a,4);return v;};
        pending=Pending{};pending.valid=true;pending.id=++ordinal;pending.ra=ra;pending.sp=sp;pending.s1=s1;pending.f12=f12;
        pending.ui=word(0x4fbd30);pending.vm=word(0x3b4f44);
        pending.phase=pending.ui!=4?0:((word(0x48a42c)|word(0x48a430)|word(0x48a434))?1:((pending.vm&1)?2:3));
        constexpr uint32_t region=0x3475e0+8*0x2090;
        if(word(0x3b0680)==0x540dc0 && word(0x3b067c)==0x3f800000) {
            std::array<uint32_t,6> xz{word(0x3b0670),word(0x3b0678),word(region+0x2030),word(region+0x2038),word(region+0x2020),word(region+0x2028)};
            bool finite=true;for(auto& bits:xz){if((bits&0x7f800000)==0x7f800000){finite=false;break;}if((bits&0x7fffffff)==0)bits=0;bits=(bits&0x80000000)?~bits:(bits^0x80000000);}
            if(finite && xz[2]<=xz[4] && xz[3]<=xz[5])pending.window=xz[2]<=xz[0] && xz[0]<=xz[4] && xz[3]<=xz[1] && xz[1]<=xz[5]?2:1;
        }
        auto* caller=callers.data();while(caller!=callers.data()+callers.size() && caller->ra && caller->ra!=ra)++caller;
        if(caller==callers.data()+callers.size())return; // Finite static-caller diagnostic storage, no guest effects.
        caller->ra=ra;auto& h=caller->history[pending.phase][pending.window];++h.calls;pending.history=&h;
        if(h.records>=32)return;
        pending.eligible=true;std::memcpy(pending.a0.data(),&a0,16);std::memcpy(pending.a1.data(),&a1,16);
        for(unsigned i=0;i<4;++i)pending.player[i]=word(0x3b0670+i*4);
        if((ra==0x18538c || ra==0x18553c) && s1>=0x10000 && range(s1,0xa20)) {
            pending.infantryClass=word(s1+0x90);pending.owner=word(s1-0x10);
            if(pending.infantryClass==0x540c68 && pending.owner==0x584588) {
                const uint32_t prev=word(s1-0xc),next=word(s1-8),node=s1-0x10;
                pending.liveInfantry=range(prev,12) && range(next,8) && word(prev+8)==node && word(next+4)==node;
            }
        }
    }
    void coefficient(uint32_t ra,uint32_t sp,__m128i value) {
        checkPair(pending,ra,sp);
        if(!pending.eligible)return;
        if(pending.hasCoefficient)throw std::runtime_error("Repeated direct color coefficient boundary");
        std::memcpy(pending.coefficient.data(),&value,16);pending.hasCoefficient=true;
    }
    void leave(uint32_t ra,uint32_t sp,__m128i result,const char* path) {
        if(!path || !*path)return;
        checkPair(pending,ra,sp);pending.valid=false;
        if(!pending.eligible)return;
        if(!pending.hasCoefficient)throw std::runtime_error("Missing direct color coefficient boundary");
        std::array<uint32_t,4> actual{},expected{};std::memcpy(actual.data(),&result,16);
        // Use the ACTUAL post-CVT coefficient register, not host float rounding.
        // PCPYH takes the lower halfword of each 64-bit half independently.
        for(unsigned i=0;i<8;++i){
            const uint32_t bits=pending.coefficient[i<4?0:2]&0xffff;
            const int factor=(bits&0x8000)?static_cast<int>(bits)-65536:static_cast<int>(bits);
            const int a=(pending.a0[i/4]>>(8*(i%4)))&255,b=(pending.a1[i/4]>>(8*(i%4)))&255;
            // ADDIU V0,255 later replaces only low64. PCPYH's upper cap
            // retains this signed coefficient; PPACB takes bytes, not saturation.
            const int cap=i<4?255:factor;
            int value=a+((b-a)*factor>>12);if(value<0)value=0;if(value>cap)value=cap;
            expected[i/4]|=(static_cast<uint32_t>(value)&255u)<<(8*(i%4));
        }
        std::array<uint32_t,18> values{};
        for(unsigned i=0;i<4;++i){values[i]=pending.a0[i];values[i+4]=pending.a1[i];values[i+8]=pending.coefficient[i];values[i+12]=actual[i];}
        values[16]=pending.f12;values[17]=pending.s1;
        auto& h=*pending.history;
        if(h.seen && h.values==values && h.calls%1024)return;
        h.seen=true;h.values=values;
        std::ofstream out(path,std::ios::app);
        out<<"{\"entry_point\":"<<0x283c6cu<<",\"coefficient_point\":"<<0x283c88u<<",\"exit_point\":"<<0x283cc4u<<",\"call_id\":"<<pending.id
           <<",\"caller_ra\":"<<ra<<",\"sp\":"<<sp<<",\"s1\":"<<pending.s1<<",\"entry_f12_bits\":"<<pending.f12
           <<",\"ui\":"<<pending.ui<<",\"vm_flags\":"<<pending.vm<<",\"phase\":"<<pending.phase<<",\"capture_window\":"<<pending.window
           <<",\"calls\":"<<h.calls<<",\"record\":"<<++h.records<<",\"record_limit_per_caller_phase_window\":32"
           <<",\"current_live_infantry\":"<<(pending.liveInfantry?"true":"false")<<",\"entry_vptr\":"<<pending.infantryClass<<",\"entry_owner\":"<<pending.owner
           <<",\"reference_version\":2,\"scalar_reference_matches\":"<<(actual==expected?"true":"false");
        const auto words=[&](const char* key,const std::array<uint32_t,4>& data){out<<",\""<<key<<"\":[";for(unsigned i=0;i<4;++i){if(i)out<<',';out<<data[i];}out<<']';};
        words("entry_a0_words",pending.a0);words("entry_a1_words",pending.a1);words("actual_coefficient_v0_words",pending.coefficient);
        words("actual_return_v0_words",actual);words("scalar_expected_v0_words",expected);words("entry_player_position_bits",pending.player);
        out<<"}\n";out.flush();if(!out)throw std::runtime_error("Cannot write direct color observation");
    }
};
inline EeColorProbe eeColorProbe;
}
