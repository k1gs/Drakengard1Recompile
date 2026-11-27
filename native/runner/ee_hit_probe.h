#pragma once
#include "ee_finisher_probe.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace drakengard {
struct EeHitState {
    uint32_t point, object, ra, sp, a1, v0, s1, s3, s4;
    uint32_t v1{}, s0{};
};
class EeHitProbe {
    static constexpr std::array<uint32_t,9> points{
        0x185b88,0x184ec0,0x185264,0x1852a8,0x1868ec,0x186960,0x179a40,0x179ddc,0x186a68};
    struct Object {
        uint32_t address{}, vptr{}, parent{}, childIndex{};
        std::array<unsigned,points.size()> records{};
        std::array<uint32_t,6> last{};
        bool sampled{};
        uint64_t collision{};
        uint32_t collisionSp{}, collisionRa{}, incoming{};
        bool inCollision{};
        uint64_t subtraction{};
        uint32_t subtractionSp{}, hpBefore{}, damage{}, subtractionV1{};
        bool inSubtraction{};
    };
    std::array<Object,64> objects{};
    uint64_t sequence{};
public:
    void observe(const uint8_t* ram,const EeHitState& s,const char* path) {
        if(!path || !*path)return;
        unsigned point=0;while(point<points.size() && points[point]!=s.point)++point;
        if(point==points.size())throw std::runtime_error("Unknown hit observation point");
        const bool lethalPost=s.point==0x186a68;
        // Both lethal paths return from the Infantry handler immediately before
        // storing S0 in their branch delay slot. Other paths also reach this PC.
        if(lethalPost && s.ra!=0x186938 && s.ra!=0x186954)return;
        const auto range=[](uint32_t a,uint32_t n){return a<=0x2000000u && n<=0x2000000u-a;};
        const auto word=[&](uint32_t a){
            if(!ram || !range(a,4))throw std::runtime_error("Hit observation outside EE RAM");
            uint32_t value;std::memcpy(&value,ram+a,4);return value;
        };
        const auto live=[&](uint32_t a,uint32_t vptr){
            if(!a || !range(a,0xa20))return false;
            if(a==0x3b05f0)return vptr==0x540dc0 && word(a+0x90)==vptr;
            if(a<0x10000 || vptr!=0x540c68 || word(a+0x90)!=vptr || word(a-0x10)!=0x584588)return false;
            const uint32_t previous=word(a-0xc),next=word(a-8),node=a-0x10;
            return range(previous,12) && range(next,8) && word(previous+8)==node && word(next+4)==node;
        };
        if(!range(s.object,0xa20))return;
        const uint32_t vptr=word(s.object+0x90);
        if(!live(s.object,vptr))return;
        const bool player=s.object==0x3b05f0;
        if((point==6 || point==7)!=player && point!=0)return;
        Object* object=nullptr;
        for(auto& candidate:objects)if(candidate.address==s.object){object=&candidate;break;}
        if(!object)for(auto& candidate:objects)if(!live(candidate.address,candidate.vptr)){
            candidate=Object{};object=&candidate;break;
        }
        if(!object)return;
        const uint32_t parent=word(s.object+0x3ac),childIndex=word(s.object+0x180);
        if(object->address && (object->vptr!=vptr || object->parent!=parent || object->childIndex!=childIndex))*object=Object{};
        object->address=s.object;object->vptr=vptr;object->parent=parent;object->childIndex=childIndex;
        const std::array<uint32_t,6> values{word(s.object+0x280),word(s.object+0x2d0),word(s.object+0x2d4),
            word(s.object+0x3c8),word(0x3b0870),word(0x3b08c0)};
        if(point==0){
            if(object->sampled && object->last==values)return;
            object->sampled=true;object->last=values;
        }
        if(object->records[point]>=128){
            if(point==4 || point==5 || lethalPost)object->inSubtraction=false;
            return;
        }
        const bool entry=point==1 || point==6;
        const bool leave=point==3 || point==7;
        if(entry){object->collision=++sequence;object->collisionSp=s.sp;object->collisionRa=s.ra;
            object->incoming=s.a1;object->inCollision=true;}
        if (point==1) {
            if (const auto* trace=eeFinisherTracePath())
                eeFinisherProbe.receiver(ram,s.ra,s.a1,s.object,object->collision,trace);
        }
        const uint32_t frame=player?0x60:0x50;
        // Infantry saves RA at SP+0x40; Caim saves it at SP+0x58.
        const bool paired=object->inCollision && s.sp==object->collisionSp-frame &&
            range(s.sp,frame) && word(s.sp+(player?0x58:0x40))==object->collisionRa;
        if(point==4){object->subtraction=++sequence;object->subtractionSp=s.sp;
            object->hpBefore=word(s.object+0x280);object->damage=s.s3;object->subtractionV1=s.v1;object->inSubtraction=true;}
        const bool subPaired=(point==5 || lethalPost) && object->inSubtraction && object->subtractionSp==s.sp;
        if(lethalPost){
            if(!subPaired)return;
            const auto old=object->hpBefore, damage=object->damage;
            if(old!=object->subtractionV1 || old==0 || old>damage || damage>0x7fffffffu ||
               s.s3!=damage || s.s0!=0u-damage || word(s.object+0x280)!=s.s0){
                object->inSubtraction=false;
                return;
            }
        }
        std::ofstream out(path,std::ios::app);
        out<<"{\"point\":"<<s.point<<",\"sequence\":"<<++sequence<<",\"object\":"<<s.object
           <<",\"vptr\":"<<vptr<<",\"persistent_player\":"<<(player?"true":"false")
           <<",\"current_active_infantry\":"<<(player?"false":"true")<<",\"ra\":"<<s.ra<<",\"sp\":"<<s.sp
           <<",\"slot_owner\":"<<(player?0:word(s.object-0x10))
           <<",\"reciprocal_links_valid\":"<<(player?"false":"true")
           <<",\"record\":"<<++object->records[point]<<",\"record_limit\":128,\"v0\":"<<s.v0
           <<",\"s1\":"<<s.s1<<",\"s3\":"<<s.s3<<",\"s4\":"<<s.s4
           <<",\"hp\":"<<word(s.object+0x280)<<",\"player_hp\":"<<word(0x3b0870)
           <<",\"state\":"<<word(s.object+0x2d0)<<",\"next_state\":"<<word(s.object+0x2d4)
           <<",\"pending_damage\":"<<word(s.object+0x3c8)<<",\"parent\":"<<parent<<",\"child_index\":"<<childIndex
           <<",\"field_24_u16\":"<<(word(s.object+0x24)&0xffff)<<",\"field_28_u16\":"<<(word(s.object+0x28)&0xffff)
           <<",\"field_f4\":"<<word(s.object+0xf4)<<",\"last_collision_id\":"<<object->collision
           <<",\"collision_stack_paired\":"<<(paired?"true":"false")<<",\"incoming_entry_pointer\":"<<object->incoming;
        const auto words=[&](const char* key,uint32_t address,unsigned count){
            out<<",\""<<key<<"\":[";for(unsigned i=0;i<count;++i){if(i)out<<',';out<<word(address+i*4);}out<<']';
        };
        words("position_bits",s.object+0x80,4);words("player_position_bits",0x3b0670,4);
        words("last_hit_fields_188",s.object+0x188,3);
        if(entry && s.a1>=0x10000 && range(s.a1,0x160))words("incoming_entry_words",s.a1,0x160/4);
        if(point==4 || subPaired)out<<",\"subtraction_id\":"<<object->subtraction
            <<",\"subtraction_stack_paired\":"<<(subPaired?"true":"false")
            <<",\"hp_before\":"<<object->hpBefore<<",\"damage_operand\":"<<object->damage
            <<",\"subu_result\":"<<uint32_t(object->hpBefore-object->damage)
            <<",\"subtraction_v1\":"<<object->subtractionV1;
        if(lethalPost)out<<",\"lethal_subtraction_post\":true,\"lethal_store_s0\":"<<s.s0;
        if(!player && parent>=0x10000 && range(parent,0xa20) && childIndex<10 &&
            word(parent+0x90)==0x540b90 && word(parent-0x10)==0x584588 && childIndex<word(parent+0xa18)){
            const uint32_t child=parent+0x3a0+childIndex*0xa0;
            out<<",\"child\":"<<child<<",\"child_state\":"<<word(child+0x70)
               <<",\"child_links_actor\":"<<(word(child+0x8c)==s.object?"true":"false");
        }
        out<<"}\n";out.flush();if(!out)throw std::runtime_error("Cannot write hit observation");
        if(leave)object->inCollision=false;
        if(point==5 || lethalPost)object->inSubtraction=false;
    }
};
inline EeHitProbe eeHitProbe;
}
