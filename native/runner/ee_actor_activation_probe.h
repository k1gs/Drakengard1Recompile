#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <immintrin.h>
#include <stdexcept>

namespace drakengard {
struct EeActorActivationState {
    uint32_t point,pc,argument,position,ra;
    uint64_t branch;
    __m128 clamped;
};
class EeActorActivationProbe {
    static constexpr std::array<uint32_t,4> points{0x13f6a4,0x130818,0x130860,0x130920};
    struct History { uint64_t calls{},branch{};uint32_t flags{},count{};unsigned records{};bool seen{}; };
    std::array<std::array<std::array<History,49>,4>,4> history{};
public:
    void observe(const uint8_t* ram,const EeActorActivationState& s,const char* path) {
        if(!path || !*path)return;
        unsigned slot=0;while(slot<points.size() && points[slot]!=s.point)++slot;
        if(slot==points.size())throw std::runtime_error("Unknown actor activation observation point");
        const auto range=[](uint32_t a,uint32_t n){return a<=0x2000000u && n<=0x2000000u-a;};
        const auto word=[&](uint32_t a){
            if(!ram || !range(a,4))throw std::runtime_error("Actor activation observation outside EE RAM");
            uint32_t v;std::memcpy(&v,ram+a,4);return v;
        };
        const auto ui=word(0x4fbd30),vmFlags=word(0x3b4f44);
        const unsigned phase=ui!=4?0:((word(0x48a42c)|word(0x48a430)|word(0x48a434))?1:((vmFlags&1)?2:3));
        const bool scheduler=slot==0;
        const bool valid=!scheduler && s.argument>=0x10000 && range(s.argument,0x2040);
        const bool canonical=valid && s.argument>=0x3475e0 && s.argument<0x3475e0+48*0x2090 && (s.argument-0x3475e0)%0x2090==0;
        const unsigned group=canonical?(s.argument-0x3475e0)/0x2090:48;
        const auto flags=scheduler?s.argument:(valid?word(s.argument+0x10):0);
        const auto count=scheduler?s.position:(valid?word(s.argument+0x14):0);
        const auto branch=slot==2?s.branch:0;
        auto& h=history[slot][phase][group];++h.calls;
        if(h.records>=16)return;
        if(h.seen && h.flags==flags && h.count==count && h.branch==branch && h.calls%1024)return;
        h.seen=true;h.flags=flags;h.count=count;h.branch=branch;
        std::ofstream out(path,std::ios::app);
        out<<"{\"point\":"<<s.point<<",\"pc\":"<<s.pc<<",\"ra\":"<<s.ra
           <<",\"phase\":"<<phase<<",\"ui\":"<<ui<<",\"vm_flags\":"<<vmFlags
           <<",\"vm_instruction\":"<<word(0x3b4f40)<<",\"calls\":"<<h.calls
           <<",\"record\":"<<++h.records<<",\"record_limit_per_point_phase_group\":16"
           <<",\"argument\":"<<s.argument<<",\"position_argument\":"<<s.position;
        const auto words=[&](const char* key,uint32_t address,unsigned n){
            out<<",\""<<key<<"\":[";for(unsigned i=0;i<n;++i){if(i)out<<',';out<<word(address+4*i);}out<<']';
        };
        if(scheduler)out<<",\"scheduler_context\":"<<s.argument<<",\"scheduler_mode\":"<<s.position;
        else {
            out<<",\"group_range_valid\":"<<(valid?"true":"false")<<",\"group_index\":";
            if(canonical)out<<group;else out<<"null";
            if(valid){
                out<<",\"group_flags\":"<<flags<<",\"descriptor_count\":"<<count;
                words("upper_bits",s.argument+0x2020,4);words("lower_bits",s.argument+0x2030,4);
            }
            if(s.position>=0x10000 && range(s.position,16))words("query_bits",s.position,4);
            if(slot==2){
                std::array<uint32_t,4> v;_mm_storeu_si128(reinterpret_cast<__m128i*>(v.data()),_mm_castps_si128(s.clamped));
                out<<",\"clamped_bits\":[";for(unsigned i=0;i<4;++i){if(i)out<<',';out<<v[i];}out<<']';
                out<<",\"inverted_compare_u64\":"<<s.branch;
            }
        }
        out<<"}\n";out.flush();if(!out)throw std::runtime_error("Cannot write actor activation observation");
    }
};
inline EeActorActivationProbe eeActorActivationProbe;
}
