#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace drakengard {
struct EeGroupHeadState {
    uint32_t point, pc, object, ra, gp, fcr31;
    uint64_t v0;
    uint32_t sp{}, child{}, index{}, selected{}, descriptorEnd{}, a0{}, a1{}, v1{};
    bool stateWrite{};
};
class EeGroupHeadProbe {
    static constexpr std::array<uint32_t, 27> points{0x1693ec,0x16940c,0x169420,0x1694b8,0x1694fc,0x169510,0x169518,
        0x169664,0x16966c,0x1697ec,0x1697f4,0x146b08,0x146b98,
        0x1676b0,0x1676b8,0x167804,0x167b8c,0x167bac,0x167bb4,0x167bdc,0x167cd4,
        0x167fac,0x168014,0x16801c,0x168038,0x168044,0x168058};
    static constexpr uint32_t targetRegion = 0x3475e0u + 8u * 0x2090u;
    template<class Read> static unsigned captureWindow(const Read& word) {
        if (word(0x3b0680) != 0x540dc0 || word(0x3b067c) != 0x3f800000) return 0;
        std::array<uint32_t, 6> xz{word(0x3b0670),word(0x3b0678),
            word(targetRegion+0x2030),word(targetRegion+0x2038),
            word(targetRegion+0x2020),word(targetRegion+0x2028)};
        // Classify/order raw finite XZ encodings without touching host FP flags.
        // PS2 extreme Y encodings are irrelevant to this horizontal region test.
        for (auto& bits : xz) {
            if ((bits & 0x7f800000u) == 0x7f800000u) return 0;
            if ((bits & 0x7fffffffu) == 0) bits = 0;
            bits = (bits & 0x80000000u) ? ~bits : (bits ^ 0x80000000u);
        }
        if (xz[2] > xz[4] || xz[3] > xz[5]) return 0;
        return xz[2] <= xz[0] && xz[0] <= xz[4] && xz[3] <= xz[1] && xz[1] <= xz[5] ? 2 : 1;
    }
    struct History {
        uint64_t calls{};
        std::array<uint32_t, 14> values{};
        unsigned records{};
        bool seen{};
    };
    struct Object {
        uint32_t address{};
        std::array<std::array<std::array<History, 3>, 4>, points.size()> history{};
    };
    std::array<Object, 32> objects{};
public:
    void observeWrite(const uint8_t* ram,uint32_t pc,uint32_t child,uint32_t next,uint32_t sp,uint32_t gp,uint32_t ra,const char* path) {
        if(!path || !*path || !ram) return;
        for(uint32_t i=0;i<10;++i) {
            const uint32_t offset=0x3a0+i*0xa0;
            if(child<offset+0x10000 || child-offset>0x2000000-0xa20) continue;
            const uint32_t parent=child-offset;
            uint32_t vptr,owner,limit;
            std::memcpy(&vptr,ram+parent+0x90,4);std::memcpy(&owner,ram+parent-0x10,4);
            std::memcpy(&limit,ram+parent+0xa18,4);
            if(vptr!=0x540b90 || owner!=0x584588 || limit>10 || i>=limit) continue;
            observe(ram,{pc,pc,parent,ra,gp,0,0,sp,child,i,0,0,0,0,next,true},path);
            return;
        }
    }
    void observe(const uint8_t* ram, const EeGroupHeadState& s, const char* path) {
        if (!path || !*path) return;
        unsigned point=0;
        while (point<points.size() && points[point]!=s.point) ++point;
        if (point==points.size()) throw std::runtime_error("Unknown GroupHead observation point");
        const auto range=[](uint32_t a,uint32_t n) { return a<=0x2000000u && n<=0x2000000u-a; };
        const auto word=[&](uint32_t a) {
            if (!ram || !range(a,4)) throw std::runtime_error("GroupHead observation outside EE RAM");
            uint32_t v; std::memcpy(&v,ram+a,4); return v;
        };
        if (s.object<0x10000 || !range(s.object,0xa20) || word(s.object+0x90)!=0x540b90) return;
        auto* object=&objects[0];
        while (object!=objects.data()+objects.size() && object->address && object->address!=s.object) ++object;
        if (object==objects.data()+objects.size()) {
            // Retired pool slots keep their old vptr. Reuse diagnostic storage,
            // not game storage, so historical addresses cannot starve live actors.
            for (auto& candidate : objects) {
                if (word(candidate.address-0x10)!=0x584588 || word(candidate.address+0x90)!=0x540b90) {
                    candidate=Object{};object=&candidate;break;
                }
            }
            if (object==objects.data()+objects.size()) return; // Still bounded to 32 simultaneously retained actors.
        }
        object->address=s.object;
        const auto ui=word(0x4fbd30),vm=word(0x3b4f44);
        const unsigned phase=ui!=4?0:((word(0x48a42c)|word(0x48a430)|word(0x48a434))?1:((vm&1)?2:3));
        const bool selection=point>=7;
        const bool childPoint=s.stateWrite || s.point==0x169664 || s.point==0x16966c;
        const bool validChild=s.index<10 && s.child==s.object+0x3a0+s.index*0xa0;
        const std::array<uint32_t,14> values{word(s.object+0x38c),word(s.object+0x974),word(s.object+0xa18),word(s.object+0x8cc),
            s.point==0x1694fc?static_cast<uint32_t>(s.v0):0,s.point==0x169510?(s.fcr31&0x800000):0,
            selection?s.index:0,selection?s.selected:0,childPoint && validChild?word(s.child+0x70):0,
            selection?s.v1:0,selection?word(s.object-0x10):0,selection?word(s.object+0x9a4):0,
            selection?s.a1:0,selection?s.sp:0};
        const auto window = captureWindow(word); // unknown / outside / inside have independent finite quotas.
        auto& h=object->history[point][phase][window]; ++h.calls;
        if (h.records>=32 || (h.seen && h.values==values && h.calls%1024)) return;
        h.values=values; h.seen=true;
        std::ofstream out(path,std::ios::app);
        out<<"{\"point\":"<<s.point<<",\"pc\":"<<s.pc<<",\"object\":"<<s.object<<",\"vptr\":5507984,\"ra\":"<<s.ra
           <<",\"slot_owner\":"<<word(s.object-0x10)
           <<",\"ui\":"<<ui<<",\"vm_flags\":"<<vm<<",\"phase\":"<<phase<<",\"capture_window\":"<<window
           <<",\"target_region_index\":8,\"player_inside_target_region\":"<<(window==0?"null":(window==2?"true":"false"))
           <<",\"calls\":"<<h.calls<<",\"record\":"<<++h.records
           <<",\"record_limit_per_point_phase_object_window\":32,\"field_38c\":"<<values[0]<<",\"field_974\":"<<values[1]
           <<",\"field_a18_bits\":"<<values[2]<<",\"field_8cc_bits\":"<<values[3];
        if (s.point==0x1694fc) out<<",\"actual_14702c_return_u64\":"<<s.v0;
        if (s.point==0x169510) out<<",\"actual_cull_condition\":"<<((s.fcr31&0x800000)?"true":"false");
        const uint32_t threshold=s.gp-0x7a5cu;
        if (range(threshold,4)) out<<",\"threshold_address\":"<<threshold<<",\"threshold_bits\":"<<word(threshold);
        const auto words=[&](const char* key,uint32_t a,unsigned n) {
            out<<",\""<<key<<"\":[";
            for(unsigned i=0;i<n;++i) { if(i) out<<','; out<<word(a+4*i); }
            out<<']';
        };
        words("object_position_bits",s.object+0x80,4);
        words("player_position_bits",0x3b0670,4);
        words("target_lower_bits",targetRegion+0x2030,4);
        words("target_upper_bits",targetRegion+0x2020,4);
        if(selection) {
            out<<",\"sp\":"<<s.sp<<",\"child\":"<<s.child<<",\"child_index\":"<<s.index
               <<",\"child_matches_index\":"<<(validChild?"true":"false")
               <<",\"selected_s7\":"<<s.selected<<",\"descriptor_end_s5\":"<<s.descriptorEnd
               <<",\"a0\":"<<s.a0<<",\"a1\":"<<s.a1<<",\"v1\":"<<s.v1
               <<",\"field_9a4\":"<<word(s.object+0x9a4);
            if(!s.stateWrite && range(s.sp,0xe0)) out<<",\"draw_caller\":"<<word(s.sp+0xd8);
            if(s.stateWrite) out<<",\"state_write_pending\":true,\"state_before\":"<<word(s.child+0x70)
                               <<",\"state_intended\":"<<s.v1<<",\"child_lifetime_word74\":"<<word(s.child+0x74);
            const auto limit=word(s.object+0xa18);
            out<<",\"child_limit_valid\":"<<(limit<=10?"true":"false");
            if(limit<=10) {
                out<<",\"child_states\":[";
                for(uint32_t i=0;i<limit;++i) { if(i)out<<',';out<<word(s.object+0x410+i*0xa0); }
                out<<']';
            }
            if(childPoint && validChild) out<<",\"child_state\":"<<word(s.child+0x70);
            if(s.point==0x1697ec || s.point==0x146b08) {
                const uint32_t count=s.a1;
                const uint32_t base=s.point==0x1697ec?s.sp:s.a0;
                const bool valid=count<=9 && range(base,count*16);
                out<<",\"descriptor_base\":"<<base<<",\"selected_count\":"<<count
                   <<",\"descriptors_valid\":"<<(valid?"true":"false");
                if(valid) words("descriptor_words",base,count*4);
            }
            const uint32_t queue=s.gp-0x39f4u;
            if(range(queue,4)) out<<",\"consumer_queue_count\":"<<word(queue);
        }
        out<<"}\n"; out.flush();
        if (!out) throw std::runtime_error("Cannot write GroupHead observation");
    }
};
inline EeGroupHeadProbe eeGroupHeadProbe;
}
