#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace drakengard {
struct EeActorFactoryState {
    uint32_t point,pc,a0,a1,a2,a3,v0,s0,t4,sp,ra;
};
class EeActorFactoryProbe {
    static constexpr std::array<uint32_t,4> points{0x18c340,0x18c43c,0x18c444,0x18c4e4};
    std::array<std::array<unsigned,3>,4> records{};
public:
    void observe(const uint8_t* ram,const EeActorFactoryState& s,const char* path) {
        if(!path || !*path)return;
        unsigned slot=0;while(slot<points.size() && points[slot]!=s.point)++slot;
        if(slot==points.size())throw std::runtime_error("Unknown actor factory observation point");
        const auto range=[](uint32_t a,uint32_t n) { return a<=0x2000000u && n<=0x2000000u-a; };
        const auto word=[&](uint32_t a) {
            if(!ram || !range(a,4))throw std::runtime_error("Actor factory observation outside EE RAM");
            uint32_t v;std::memcpy(&v,ram+a,4);return v;
        };
        const auto ui=word(0x4fbd30);
        const unsigned phase=ui!=4?0:((word(0x48a42c)|word(0x48a430)|word(0x48a434))?1:2);
        auto& count=records[slot][phase];
        if(count>=256)return;
        const bool entry=slot==0;
        if(entry?(s.sp<64 || !range(s.sp-64,64)):!range(s.sp,64))
            throw std::runtime_error("Actor factory stack outside EE RAM");
        const uint32_t frame=entry?s.sp-64:s.sp;
        const uint32_t caller=entry?s.ra:word(s.sp+0x30);
        const uint32_t object=entry?0:(slot==1?s.s0:s.v0);
        const bool valid=object>=0x10000 && range(object,0x100);
        std::ofstream out(path,std::ios::app);
        out<<"{\"point\":"<<s.point<<",\"pc\":"<<s.pc<<",\"phase\":"<<phase
           <<",\"record\":"<<++count<<",\"record_limit_per_point_phase\":256,\"ui\":"<<ui
           <<",\"frame_sp\":"<<frame<<",\"caller_ra\":"<<caller<<",\"ra\":"<<s.ra
           <<",\"a0\":"<<s.a0<<",\"a1\":"<<s.a1<<",\"a2\":"<<s.a2<<",\"a3\":"<<s.a3
           <<",\"v0\":"<<s.v0<<",\"s0\":"<<s.s0<<",\"t4\":"<<s.t4;
        out<<",\"requested_type\":";
        if(entry)out<<s.a1;else if(slot==1)out<<s.t4;else out<<"null";
        out<<",\"constructor_target\":";if(slot==1)out<<s.v0;else out<<"null";
        out<<",\"object\":"<<object<<",\"object_range_valid\":"<<(valid?"true":"false");
        const auto words=[&](const char* key,uint32_t address,unsigned n) {
            out<<",\""<<key<<"\":[";
            for(unsigned i=0;i<n;++i) { if(i)out<<',';out<<word(address+i*4); }
            out<<']';
        };
        // Original factory removes a slot from this pool before calling the constructor.
        words("pool_words",0x584560,24);
        words("fader",0x48a42c,3);
        if(valid) {
            out<<",\"vptr\":"<<word(object+0x90);
            words("position_bits",object+0x80,4);
            const auto node=object-0x10,prev=word(node+4),next=word(node+8);
            words("slot_words",node,4);
            out<<",\"prev_next\":";
            if(prev>=0x10000 && range(prev,12))out<<word(prev+8);else out<<"null";
            out<<",\"next_prev\":";
            if(next>=0x10000 && range(next,8))out<<word(next+4);else out<<"null";
        }
        out<<"}\n";out.flush();
        if(!out)throw std::runtime_error("Cannot write actor factory observation");
    }
};
inline EeActorFactoryProbe eeActorFactoryProbe;
}
