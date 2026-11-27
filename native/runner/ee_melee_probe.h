#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace drakengard {
struct EeMeleeState {
    uint32_t point, hitbox, target, shape, ra, sp, input, a2, t0, v0, v1, fcr31, f0, f20;
    uint32_t f12{};
};
class EeMeleeProbe {
    using ObservationValues = std::array<uint32_t,20>;
    struct Entry { uint32_t ra{},sp{},input{},flags{},owner{};bool valid{}; };
    struct History {
        uint32_t point{},blade{},target{};unsigned records{};
        ObservationValues values{};bool seen{};
    };
    std::array<Entry,2> entries{};
    std::array<History,128> histories{};
    unsigned emittedRecords{};
    uint32_t generation{};
    uint32_t phase_id{};      // bumped on every collision/dispatch phase record
    uint32_t sequence{};      // per-record identity inside the phase
    unsigned last_blade{};    // blade owning the blade-level boundaries
public:
    void observe(const uint8_t* ram,const EeMeleeState& s,const char* path){
        if(!path || !*path || emittedRecords >= histories.size()*64)return;
        const auto range=[](uint32_t a,uint32_t n){return a<=0x2000000u && n<=0x2000000u-a;};
        const auto word=[&](uint32_t a){
            if(!ram || !range(a,4))throw std::runtime_error("Melee observation outside EE RAM");
            uint32_t value;std::memcpy(&value,ram+a,4);return value;
        };
        constexpr uint32_t player=0x3b05f0;
        if(word(player+0x90)!=0x540dc0 || word(0x4fbd30)!=4 || word(0x3b4f34)!=0 || word(0x3b4f44)!=2 ||
            (word(0x48a42c)|word(0x48a430)|word(0x48a434)))return;
        const bool init=s.point==0x17c784,enter=s.point==0x194d78,leave=s.point==0x194f4c;
        const bool state=s.point==0x17c5f4 || s.point==0x17d480 || s.point==0x1776f4 || s.point==0x178374 || s.point==0x179468;
        const bool gate=s.point==0x18c9a4 || s.point==0x18c9b8 || s.point==0x18cad8 || s.point==0x18caf8 || s.point==0x18cb00;
        // Narrow phase boundaries around the actual receiver dispatch and the
        // two target selectors. They prove which collision gates ran and whether
        // the candidate list was empty, not that anything was hit.
        const bool dispatch=s.point==0x18c588 || s.point==0x18c5c0;
        const bool selector=s.point==0x18c804 || s.point==0x18ca3c;
        if(!init && !enter && !leave && !state && !gate && !dispatch && !selector)
            throw std::runtime_error("Unknown melee observation boundary");
        if(dispatch || s.point==0x18caf8)sequence=++phase_id;
        else ++sequence;
        const uint32_t first=word(player+0x540),second=word(player+0x544);
        // Blade boundaries carry the hitbox register; a phase record may carry
        // the caller's own hitbox or nothing, so it is not rejected by it.
        if(!s.hitbox || !range(s.hitbox,0x2e0) || (!dispatch && !selector && s.hitbox!=first && s.hitbox!=second))return;
        const unsigned blade=!dispatch && !selector ? (s.hitbox==first?0u:1u) : last_blade;
        if(init && blade==0){
            ++generation;
            entries={};
            // History keys only describe this attack. Keep the whole-run record
            // limit while reclaiming slots occupied by earlier swings.
            histories={};
        }
        if(state && !dispatch && !selector && word(player+0x6b4)!=1)return;
        if(!init && !state && !gate && !dispatch && !selector && !(word(s.hitbox+0x20)&2) && !(word(s.hitbox+0xb4)>>16))return;
        if(s.target){
            if(s.target<0x10000 || !range(s.target,0xa20) || word(s.target+0x90)!=0x540c68 || word(s.target-0x10)!=0x584588)return;
            const uint32_t previous=word(s.target-0xc),next=word(s.target-8);
            if(!range(previous,12) || !range(next,8) || word(previous+8)!=s.target-0x10 || word(next+4)!=s.target-0x10)return;
        }else if(!init && !enter && !leave && !state){}
        if(enter){entries[blade]={s.ra,s.sp,s.input,s.a2,s.t0,true};last_blade=blade;}
        const auto& entry=entries[blade];
        const bool paired=leave && entry.valid && range(s.sp,0x10) && s.sp==entry.sp-0x10 && entry.ra==word(s.sp+8);
        const ObservationValues values{word(s.hitbox+0x20),word(s.hitbox+0xa8),word(s.hitbox+0xb4),word(s.hitbox+0xb8),
            word(s.hitbox+0x80),word(s.hitbox+0x84),word(s.hitbox+0x88),s.v0,s.v1,s.fcr31&0x800000,s.f0,s.f20,
            s.sp,s.ra,leave?entry.input:s.input,paired?1u:0u,word(player+0x2f8),word(player+0x110),word(player+0x114),s.f12};
        History* history=nullptr;
        for(auto& candidate:histories){
            if(!candidate.seen || (candidate.point==s.point && candidate.blade==blade && candidate.target==s.target)){
                history=&candidate;break;
            }
        }
        if(!history)return;
        if(history->records>=64 || (history->seen && history->values==values)){if(leave)entries[blade].valid=false;return;}
        history->point=s.point;history->blade=blade;history->target=s.target;
        history->seen=true;history->values=values;
        std::ofstream out(path,std::ios::app);
        out<<"{\"point\":"<<s.point<<",\"generation\":"<<generation<<",\"phase\":"<<phase_id<<",\"sequence\":"<<sequence<<",\"blade\":"<<blade<<",\"hitbox\":"<<s.hitbox
           <<",\"target\":"<<s.target<<",\"ra\":"<<s.ra<<",\"sp\":"<<s.sp<<",\"record\":"<<++history->records<<",\"record_limit\":64"
           <<",\"v0\":"<<s.v0<<",\"v1\":"<<s.v1<<",\"fcr_condition\":"<<((s.fcr31&0x800000)?"true":"false")
           <<",\"f0_bits\":"<<s.f0<<",\"f20_bits\":"<<s.f20<<",\"f12_bits\":"<<s.f12<<",\"player_hp\":"<<word(player+0x280)
           <<",\"player_category\":"<<(word(player+0x28)&0xffff)<<",\"player_collision_category\":"<<word(player+0xa4)
           <<",\"player_state\":"<<word(player+0x2d0)<<",\"melee_state_6b4\":"<<word(player+0x6b4)
           <<",\"state_frame_2f8\":"<<word(player+0x2f8)<<",\"animation_110\":"<<word(player+0x110)
           <<",\"animation_114\":"<<word(player+0x114)<<",\"model_4a0\":"<<word(player+0x4a0)
           <<",\"bone_6b0\":"<<word(player+0x6b0)<<",\"a1_current\":"<<s.input
           <<",\"hitbox_flags\":"<<(word(s.hitbox+0x20)&0xffff)<<",\"target_mask\":"<<word(s.hitbox+0xa8)
           <<",\"kind_e0\":"<<word(s.hitbox+0xe0)<<",\"history_b6\":"<<(word(s.hitbox+0xb4)>>16)
           <<",\"radius_b8_bits\":"<<word(s.hitbox+0xb8)<<",\"field_158\":"<<word(s.hitbox+0x158)
           <<",\"geometry_return_paired\":"<<(paired?"true":"false");
        const auto words=[&](const char* name,uint32_t a,unsigned count){out<<",\""<<name<<"\":[";for(unsigned i=0;i<count;++i){if(i)out<<',';out<<word(a+4*i);}out<<']';};
        words("player_position_bits",player+0x80,4);words("hitbox_position_bits",s.hitbox+0x80,4);
        words("logical_pad_words",0x346880,6);words("raw_pad_words",0x346860,2);words("player_input_660",player+0x660,12);
        if(enter && range(s.input,64))words("geometry_entry_words",s.input,16);
        if(leave && entry.valid)out<<",\"geometry_entry_ra\":"<<entry.ra<<",\"geometry_entry_input\":"<<entry.input
            <<",\"geometry_entry_flags\":"<<entry.flags<<",\"geometry_entry_owner_t0\":"<<entry.owner;
        if(s.target){out<<",\"target_vptr\":"<<word(s.target+0x90)<<",\"target_owner\":"<<word(s.target-0x10)
            <<",\"target_collision_category\":"<<word(s.target+0xa4)<<",\"target_hp\":"<<word(s.target+0x280)
            <<",\"target_parent\":"<<word(s.target+0x3ac)<<",\"target_child_index\":"<<word(s.target+0x180);
            words("target_position_bits",s.target+0x80,4);}
        if(s.shape && range(s.shape,32))words("actual_shape_words",s.shape,8);
        // Phase records: which geometry branch ran and the actual arguments.
        if(gate || dispatch || selector){
            out<<",\"phase_args\":[";const uint32_t args[7]={s.input,s.a2,s.t0,s.v0,s.v1,s.f0,s.f20};
            for(unsigned i=0;i<7;++i){if(i)out<<',';out<<args[i];}out<<']';
            if(s.shape && range(s.shape,0x2c))words("shape_actual_words",s.shape,11);
            if(dispatch){
                const uint32_t interface=s.hitbox+0xa0;
                if(range(interface,0x28)){words("interface_words",interface,10);
                    if(range(s.t0,0x40))words("hit_descriptor_words",s.t0,16);}
            }
            if(selector){
                const uint32_t base=s.input;               // descriptor base (stack/board)
                if(range(base,0x60)){out<<",\"select_total\":"<<word(base+0x24);
                    words("select_descriptors",base,24);}
                if(range(s.a2,0x120))words("select_shape_words",s.a2,16);
            }
        }
        out<<"}\n";out.flush();if(!out)throw std::runtime_error("Cannot write melee observation");
        ++emittedRecords;
        if(leave)entries[blade].valid=false;
    }
};
inline EeMeleeProbe eeMeleeProbe;
}
