#include "ee_melee_probe.h"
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
}
int main(){
    std::filesystem::path directory;const unsigned saved=_mm_getcsr();
    try {
        for(unsigned i=0;i<100;++i){auto p=std::filesystem::temp_directory_path()/("d1-melee-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"-"+std::to_string(i));if(std::filesystem::create_directory(p)){directory=p;break;}}
        check(!directory.empty(),"Cannot create isolated melee trace directory");
        std::vector<uint8_t> ram(0x2000000);
        constexpr uint32_t player=0x3b05f0,blade=0x140000,sp=0x80000;
        put(ram,player+0x90,0x540dc0);put(ram,player+0x540,blade);put(ram,0x4fbd30,4);put(ram,0x3b4f44,2);
        put(ram,blade+0x20,2);put(ram,sp-8,0x178510);
        const auto path=directory/"trace.jsonl";const auto name=path.string();drakengard::EeMeleeProbe probe;
        probe.observe(ram.data(),{0x17c784,blade},name.c_str());
        probe.observe(ram.data(),{0x194d78,blade,0,0,0x178510,sp,player+0x4c0},name.c_str());
        probe.observe(ram.data(),{0x194f4c,blade,0,0,0,sp-0x10},name.c_str());
        check(last(path).find("\"geometry_return_paired\":true")!=std::string::npos,"Matching geometry return failed to pair");
        probe.observe(ram.data(),{0x194d78,blade,0,0,0x178510,sp,player+0x4c0},name.c_str());
        const auto before=ram;const unsigned sticky=saved|0x1f80|0x21;_mm_setcsr(sticky);
        probe.observe(ram.data(),{0x194f4c,blade,0,0,0,sp-0x20},name.c_str());
        check(last(path).find("\"geometry_return_paired\":false")!=std::string::npos,"Wrong-stack geometry return was lost to deduplication");
        check(before==ram && (_mm_getcsr()&0x3f)==(sticky&0x3f),"Melee observer changed guest RAM or FP flags");
        drakengard::EeMeleeState gate{0x18c9b8,blade};gate.f12=0x3f800000;
        probe.observe(ram.data(),gate,name.c_str());
        const auto unchanged=std::filesystem::file_size(path);
        probe.observe(ram.data(),gate,name.c_str());
        check(std::filesystem::file_size(path)==unchanged,"Sequence counter disabled observation deduplication");
        gate.f12=0x40000000;probe.observe(ram.data(),gate,name.c_str());
        check(last(path).find("\"f12_bits\":1073741824")!=std::string::npos,
              "Changed broad-phase operand was lost to deduplication");
        for(unsigned i=0;i<70;++i)probe.observe(ram.data(),{0x194d78,blade,0,0,0x178510,sp,player+0x4c0,0,0,i+1},name.c_str());
        check(last(path).find("\"record\":64,")!=std::string::npos,"Geometry history exceeded its fixed quota");
        probe.observe(ram.data(),{0x18c588,blade},name.c_str());
        probe.observe(ram.data(),{0x18c5c0,blade},name.c_str());
        probe.observe(ram.data(),{0x17c784,blade},name.c_str());
        probe.observe(ram.data(),{0x194d78,blade,0,0,0x178510,sp,player+0x4c0},name.c_str());
        const auto next=last(path);
        check(next.find("\"point\":"+std::to_string(0x194d78u)+",")!=std::string::npos && next.find("\"generation\":2,")!=std::string::npos && next.find("\"record\":1,")!=std::string::npos,
              "Exhausted previous attack quota suppressed the next generation geometry");
        for(unsigned i=0;i<130;++i)probe.observe(ram.data(),{0x17c784,blade},name.c_str());
        check(last(path).find("\"generation\":132,")!=std::string::npos,
              "Old attacks exhausted the finite history of the active attack");
        _mm_setcsr(saved);std::filesystem::remove_all(directory);
        std::cout<<"PASS geometry pairing/dedup identity, independent attack-generation quota and readonly RAM/FP\n";
    }catch(const std::exception& error){_mm_setcsr(saved);if(!directory.empty())std::filesystem::remove_all(directory);std::cerr<<error.what()<<'\n';return 1;}
}
