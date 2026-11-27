#include "ee_hit_probe.h"
#include <chrono>
#include <filesystem>
#include <immintrin.h>
#include <iostream>
#include <string>
#include <vector>

namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void put(std::vector<uint8_t>& ram,uint32_t address,uint32_t value){std::memcpy(ram.data()+address,&value,4);}
std::string last(const std::filesystem::path& path){std::ifstream in(path);std::string row,result;while(std::getline(in,row))result=row;return result;}

void lethalStores(std::vector<uint8_t>& ram,uint32_t actor,uint32_t sp,const std::filesystem::path& path){
    constexpr uint32_t parent=0x20000,index=2,child=parent+0x3a0+index*0xa0;
    put(ram,actor+0x3ac,parent);put(ram,actor+0x180,index);
    put(ram,parent-0x10,0x584588);put(ram,parent+0x90,0x540b90);put(ram,parent+0xa18,index+1);
    put(ram,child+0x70,4);put(ram,child+0x8c,actor);
    drakengard::EeHitProbe probe;
    const auto name=path.string();
    const auto before=[&](uint32_t hp,uint32_t damage,uint32_t v1){
        put(ram,actor+0x280,hp);put(ram,actor+0x3c8,damage);
        probe.observe(ram.data(),{0x1868ec,actor,0x1868e8,sp,0,0,0,damage,1,v1,0}, name.c_str());
    };
    const auto post=[&](uint32_t ra,uint32_t currentSp,uint32_t damage,uint32_t s0,uint32_t hp){
        put(ram,actor+0x280,hp);
        probe.observe(ram.data(),{0x186a68,actor,ra,currentSp,0,0,0,damage,1,0,s0}, name.c_str());
    };
    const auto size=[&]{return std::filesystem::file_size(path);};
    before(3,3,3);
    const auto paired=size();
    // A shared join is not a lethal post without its actual returning handler.
    for(unsigned i=0;i<160;i++)post(0x1868e8,sp,3,0u-3,0u-3);
    post(0x186938,sp-16,3,0u-3,0u-3);
    check(size()==paired,"Unrelated join or mismatched subtraction stack emitted lethal proof");
    put(ram,actor+0x2d4,6);
    post(0x186938,sp,3,0u-3,0u-3);
    const auto exact=last(path);
    check(exact.find("\"lethal_subtraction_post\":true")!=std::string::npos &&
          exact.find("\"subtraction_stack_paired\":true")!=std::string::npos &&
          exact.find("\"subtraction_v1\":3,")!=std::string::npos &&
          exact.find("\"lethal_store_s0\":4294967293,")!=std::string::npos &&
          exact.find("\"subu_result\":0,")!=std::string::npos &&
          exact.find("\"child_state\":4,")!=std::string::npos,
          "Exact lethal damage did not record the real negative HP sentinel for the attached child");
    const auto consumed=size();post(0x186938,sp,3,0u-3,0u-3);
    check(size()==consumed,"A consumed lethal subtraction was reused");

    before(2,7,2);post(0x186954,sp,7,0u-7,0u-7);
    check(last(path).find("\"subu_result\":4294967291,")!=std::string::npos &&
          last(path).find("\"lethal_store_s0\":4294967289,")!=std::string::npos,
          "Overkill from the alternate handler return lost its two distinct signed results");
    const auto rejected=[&](uint32_t hp,uint32_t damage,uint32_t v1,uint32_t s3,uint32_t s0,uint32_t stored){
        before(hp,damage,v1);const auto n=size();post(0x186938,sp,s3,s0,stored);
        check(size()==n,"Contradictory or previously dead HP produced a lethal record");
    };
    rejected(4,3,4,3,0u-3,0u-3); rejected(0,3,0,3,0u-3,0u-3);
    rejected(2,3,1,3,0u-3,0u-3); rejected(2,3,2,1,0u-3,0u-3);
    rejected(2,3,2,3,0,0u-3); rejected(2,3,2,3,0u-3,0);
    before(6,2,6);put(ram,actor+0x280,4);
    probe.observe(ram.data(),{0x186960,actor,0x1868e8,sp,0,1,0,2,1},name.c_str());
    check(last(path).find("\"subtraction_stack_paired\":true")!=std::string::npos &&
          last(path).find("lethal_subtraction_post")==std::string::npos,"Positive HP store lost its existing post boundary");
}
}
int main(){
    std::filesystem::path directory;const unsigned saved=_mm_getcsr();
    try {
        for(unsigned i=0;i<100;++i){auto path=std::filesystem::temp_directory_path()/("d1-hit-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"-"+std::to_string(i));if(std::filesystem::create_directory(path)){directory=path;break;}}
        check(!directory.empty(),"Cannot create isolated hit trace directory");
        std::vector<uint8_t> ram(0x2000000);
        constexpr uint32_t actor=0x10000,owner=0x584588,sp=0x80000,caller=0x123400;
        put(ram,actor+0x90,0x540c68);put(ram,actor-0x10,owner);put(ram,actor-0xc,owner);put(ram,actor-8,owner+0x10);
        put(ram,owner+8,actor-0x10);put(ram,owner+0x14,actor-0x10);put(ram,actor+0x280,20);
        const auto path=directory/"trace.jsonl";const auto name=path.string();
        drakengard::EeHitProbe probe;
        drakengard::EeHitState update{0x185b88,actor,caller,sp,0,0,0,0,0};
        probe.observe(ram.data(),update,name.c_str());
        const auto first=last(path);
        probe.observe(ram.data(),update,name.c_str());
        check(last(path)==first,"Unchanged update was not deduplicated");
        put(ram,actor+0x280,13);
        probe.observe(ram.data(),{0x186960,actor,caller,sp,0,0,0,0,0},name.c_str());
        const auto before=ram;const unsigned sticky=saved|0x1f80|0x21;_mm_setcsr(sticky);
        probe.observe(ram.data(),update,name.c_str());
        check(last(path).find("\"point\":"+std::to_string(update.point)+",")!=std::string::npos && last(path).find("\"hp\":13,")!=std::string::npos,
              "A different boundary suppressed the first update after a health transition");
        check(ram==before && (_mm_getcsr()&0x3f)==(sticky&0x3f),"Hit observation modified guest RAM or host FP flags");
        probe.observe(ram.data(),{0x184ec0,actor,caller,sp,0,0,0,0,0},name.c_str());
        put(ram,sp-0x50+0x40,caller);
        probe.observe(ram.data(),{0x1852a8,actor,caller,sp-0x60,0,1,0,0,0},name.c_str());
        check(last(path).find("\"collision_stack_paired\":false")!=std::string::npos,"Mismatched receiver stack was accepted as a paired return");
        lethalStores(ram,actor,sp,directory/"lethal.jsonl");
        put(ram,actor-0x10,0x584560);put(ram,actor+0x280,12);
        const auto retired=last(path);
        probe.observe(ram.data(),update,name.c_str());
        check(last(path)==retired,"Retired slot with stale Infantry vptr emitted a health transition");
        _mm_setcsr(saved);std::filesystem::remove_all(directory);
        std::cout<<"PASS independent update-transition history, readonly RAM/FP, receiver-stack mismatch and retired-slot rejection\n";
    }catch(const std::exception& error){_mm_setcsr(saved);if(!directory.empty())std::filesystem::remove_all(directory);std::cerr<<error.what()<<'\n';return 1;}
}
