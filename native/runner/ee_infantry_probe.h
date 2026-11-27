#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace drakengard {
struct EeInfantryState {
    uint32_t point, object, ra, gp, sp, fcr31, s0, s2, f12bits, f20bits;
    uint64_t v0;
};
class EeInfantryProbe {
    static constexpr std::array<uint32_t,30> points{
        0x185b88,0x185bc0,0x185be0,0x185bf8,0x185c08,
        0x185338,0x185368,0x18538c,0x185394,0x1853a4,0x185434,0x18543c,
        0x185470,0x185484,0x185494,0x185498,0x1854a4,0x1854b4,0x1854dc,
        0x1854f4,0x1854fc,0x185504,0x18554c,0x18555c,0x1855c4,0x185618,
        0x185624,0x18562c,0x18563c,0x185644};
    struct History { std::array<uint32_t,18> values{}; uint64_t calls{}; unsigned records{}; bool seen{}; };
    struct Object { uint32_t address{}; std::array<std::array<std::array<History,3>,4>,points.size()> history{}; };
    std::array<Object,32> objects{};
public:
    void observe(const uint8_t* ram,const EeInfantryState& s,const char* path) {
        if(!path || !*path) return;
        unsigned point=0;while(point<points.size() && points[point]!=s.point)++point;
        if(point==points.size())throw std::runtime_error("Unknown Infantry observation point");
        const auto range=[](uint32_t a,uint32_t n){return a<=0x2000000u && n<=0x2000000u-a;};
        const auto word=[&](uint32_t a){
            if(!ram || !range(a,4))throw std::runtime_error("Infantry observation outside EE RAM");
            uint32_t value;std::memcpy(&value,ram+a,4);return value;
        };
        const auto live=[&](uint32_t a,uint32_t vptr){
            if(a<0x10000 || !range(a,0xa20) || word(a+0x90)!=vptr || word(a-0x10)!=0x584588)return false;
            const uint32_t prev=word(a-0xc),next=word(a-8),node=a-0x10;
            return range(prev,12) && range(next,8) && word(prev+8)==node && word(next+4)==node;
        };
        if(!live(s.object,0x540c68))return;
        auto* object=&objects[0];
        while(object!=objects.data()+objects.size() && object->address && object->address!=s.object)++object;
        if(object==objects.data()+objects.size()) {
            for(auto& candidate:objects)if(!live(candidate.address,0x540c68)){candidate=Object{};object=&candidate;break;}
            if(object==objects.data()+objects.size())return;
        }
        object->address=s.object;
        const uint32_t ui=word(0x4fbd30),vm=word(0x3b4f44);
        const unsigned phase=ui!=4?0:((word(0x48a42c)|word(0x48a430)|word(0x48a434))?1:((vm&1)?2:3));
        constexpr uint32_t region=0x3475e0+8*0x2090;
        unsigned window=0;
        if(word(0x3b0680)==0x540dc0 && word(0x3b067c)==0x3f800000) {
            std::array<uint32_t,6> xz{word(0x3b0670),word(0x3b0678),word(region+0x2030),word(region+0x2038),word(region+0x2020),word(region+0x2028)};
            bool finite=true;
            for(auto& bits:xz){if((bits&0x7f800000)==0x7f800000){finite=false;break;}if((bits&0x7fffffff)==0)bits=0;bits=(bits&0x80000000)?~bits:(bits^0x80000000);}
            if(finite && xz[2]<=xz[4] && xz[3]<=xz[5])window=xz[2]<=xz[0] && xz[0]<=xz[4] && xz[3]<=xz[1] && xz[1]<=xz[5]?2:1;
        }
        const std::array<uint32_t,18> values{word(s.object+0xe4),word(s.object+0x354),word(s.object+0x358),
            word(s.object+0xf0),word(s.object+0x100),word(s.object+0x104),word(s.object+0x2d0),
            word(s.object+0x280),word(s.object+0x3ac),word(s.object+0x3f8),word(s.object+0x3c0),
            s.fcr31&0x800000,static_cast<uint32_t>(s.v0),static_cast<uint32_t>(s.v0>>32),s.s0,s.s2,s.f12bits,s.f20bits};
        auto& history=object->history[point][phase][window];++history.calls;
        if(history.records>=32 || (history.seen && history.values==values && history.calls%1024))return;
        history.seen=true;history.values=values;
        std::ofstream out(path,std::ios::app);
        out<<"{\"point\":"<<s.point<<",\"object\":"<<s.object<<",\"vptr\":5508200,\"slot_owner\":"<<word(s.object-0x10)
           <<",\"reciprocal_links_valid\":true,\"ra\":"<<s.ra<<",\"sp\":"<<s.sp<<",\"phase\":"<<phase<<",\"ui\":"<<ui
           <<",\"vm_flags\":"<<vm<<",\"capture_window\":"<<window<<",\"calls\":"<<history.calls<<",\"record\":"<<++history.records
           <<",\"record_limit\":32,\"v0_u64\":"<<s.v0<<",\"s0\":"<<s.s0<<",\"s2\":"<<s.s2
           <<",\"fcr31_condition\":"<<((s.fcr31&0x800000)?"true":"false")<<",\"f12_bits\":"<<s.f12bits<<",\"f20_bits\":"<<s.f20bits;
        const auto words=[&](const char* key,uint32_t address,unsigned count){out<<",\""<<key<<"\":[";for(unsigned i=0;i<count;++i){if(i)out<<',';out<<word(address+i*4);}out<<']';};
        words("object_position_bits",s.object+0x80,4);words("player_position_bits",0x3b0670,4);
        words("fields_e4_f0",s.object+0xe4,4);words("fields_100",s.object+0x100,2);
        words("fields_350",s.object+0x350,3);words("fields_3a4",s.object+0x3a4,3);
        out<<",\"field_2d0\":"<<word(s.object+0x2d0)<<",\"field_280\":"<<word(s.object+0x280)
           <<",\"field_3c2_u16\":"<<(word(s.object+0x3c0)>>16)<<",\"field_26_u16\":"<<(word(s.object+0x24)>>16);
        const bool update=point<5;
        if(s.point!=(update?0x185b88u:0x185338u) && range(s.sp,update?0x20:0x50))
            out<<",\"method_caller\":"<<word(s.sp+(update?0x18:0x40));
        const uint32_t parent=word(s.object+0x3ac);
        const bool parentLive=live(parent,0x540b90);
        out<<",\"parent\":"<<parent<<",\"parent_current_live\":"<<(parentLive?"true":"false");
        if(parentLive && word(parent+0xa18)<=10){
            out<<",\"parent_child_links\":[";bool first=true;
            for(uint32_t i=0;i<word(parent+0xa18);++i){const uint32_t child=parent+0x3a0+i*0xa0;
                if(word(child+0x8c)!=s.object)continue;
                if(!first)out<<',';first=false;out<<"{\"index\":"<<i<<",\"child\":"<<child<<",\"state\":"<<word(child+0x70)<<'}';}
            out<<']';
        }
        const uint32_t queue=s.gp-0x39f4;
        if(range(queue,4))out<<",\"queue_count\":"<<word(queue);
        if((s.point==0x185624 || s.point==0x18563c || s.point==0x18562c || s.point==0x185644) && range(s.sp,16)) {
            words("stack_descriptor_words",s.sp,4);
            out<<",\"descriptor_before_jal_delay_slot\":"<<((s.point==0x185624 || s.point==0x18563c)?"true":"false");
        }
        out<<"}\n";out.flush();if(!out)throw std::runtime_error("Cannot write Infantry observation");
    }
};
inline EeInfantryProbe eeInfantryProbe;
}
