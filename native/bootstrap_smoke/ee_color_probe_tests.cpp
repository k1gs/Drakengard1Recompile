#include "ee_color_probe.h"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
void check(bool v,const char* text){if(!v)throw std::runtime_error(text);}
void put(std::vector<uint8_t>& ram,uint32_t a,uint32_t v){std::memcpy(ram.data()+a,&v,4);}
__m128i vector(std::array<uint32_t,4> words){__m128i value;std::memcpy(&value,words.data(),16);return value;}
std::string last(const std::filesystem::path& path){std::ifstream in(path);std::string line,result;while(std::getline(in,line))result=line;return result;}
}
int main(){
    std::filesystem::path dir;const unsigned saved=_mm_getcsr();
    try {
        for(unsigned i=0;i<100;++i){auto p=std::filesystem::temp_directory_path()/("d1-color-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"-"+std::to_string(i));if(std::filesystem::create_directory(p)){dir=p;break;}}
        check(!dir.empty(),"Cannot create color proof directory");
        std::vector<uint8_t> ram(0x2000000);constexpr uint32_t object=0x10000,head=0x584588,tail=head+0x10,region=0x3475e0+8*0x2090;
        put(ram,object+0x90,0x540c68);put(ram,object-0x10,head);put(ram,object-0xc,head);put(ram,object-8,tail);put(ram,head+8,object-0x10);put(ram,tail+4,object-0x10);
        put(ram,0x4fbd30,4);put(ram,0x3b4f44,2);put(ram,0x3b0680,0x540dc0);put(ram,0x3b067c,0x3f800000);
        put(ram,region+0x2030,0xbf800000);put(ram,region+0x2038,0xbf800000);put(ram,region+0x2020,0x3f800000);put(ram,region+0x2028,0x3f800000);put(ram,0x3b0678,0xc0000000);
        auto probe=std::make_unique<drakengard::EeColorProbe>();
        const auto path=dir/"trace.jsonl";const auto name=path.string();
        auto a0=vector({0x00808080,0x10203040,0x12345678,0xabcdef01});
        const auto a1=vector({0x80808080,0x90807060,0xdeadbeef,0x5a5a5a5a});
        const auto coefficient=vector({4096,0xffffffff,2048,0x99999999});
        const auto correct=vector({0x80808080,0x50505050,0,0});
        const auto before=ram;const unsigned sticky=saved|0x1f80|0x21;_mm_setcsr(sticky);
        auto call=[&](unsigned n,__m128i result){
            a0=vector({0x00808080,0x10203040,n,0xabcdef01});
            probe->enter(ram.data(),0x18538c,0x80000,object,0x3f800000,a0,a1,name.c_str());
            probe->coefficient(0x18538c,0x80000,coefficient);probe->leave(0x18538c,0x80000,result,name.c_str());
        };
        call(0,correct);
        check(last(path).find("\"scalar_reference_matches\":true")!=std::string::npos,"Independent signed coefficient reference rejected valid full return");
        check(last(path).find("\"entry_f12_bits\":1065353216")!=std::string::npos,"Entry F12 was not preserved until return");
        check(last(path).find("\"current_live_infantry\":true")!=std::string::npos,"Actual current reciprocal Infantry membership lost");
        call(1,vector({0x00808080,0x50505050,0,0}));
        check(last(path).find("\"scalar_reference_matches\":false")!=std::string::npos,"Zero alpha mismatch was hidden by diagnostic reference");
        const auto upperCase=[&](uint32_t upper,__m128i result){
            probe->enter(ram.data(),0x18538c,0x80000,object,0x3f800000,a0,a1,name.c_str());
            probe->coefficient(0x18538c,0x80000,vector({4096,0,upper,0}));
            probe->leave(0x18538c,0x80000,result,name.c_str());
            check(last(path).find("\"scalar_reference_matches\":true")!=std::string::npos,
                  "Reference lost retained upper-half PMINH cap or PPACB low-byte semantics");
        };
        upperCase(0,vector({0x80808080,0,0,0}));
        upperCase(65535,vector({0x80808080,0xffffffff,0,0}));
        for(unsigned n=2;n<40;++n)call(n,correct);
        put(ram,0x3b0678,0xbf800000);call(40,correct);
        check(last(path).find("\"capture_window\":2")!=std::string::npos && last(path).find("\"record\":1,")!=std::string::npos,"Inside direct-helper quota starved by outside calls");
        put(ram,0x3b0678,0xc0000000);check(ram==before,"Color observer changed guest RAM");
        check((_mm_getcsr()&0x3f)==(sticky&0x3f),"Color observer changed host FP flags");
        auto broken=std::make_unique<drakengard::EeColorProbe>();broken->enter(ram.data(),0x18538c,0x80000,object,0x3f800000,a0,a1,name.c_str());
        bool rejected=false;try{broken->coefficient(0x18538c,0x80010,coefficient);}catch(const std::runtime_error&){rejected=true;}
        check(rejected,"Mismatched entry/coefficient stack paired as one call");
        auto missing=std::make_unique<drakengard::EeColorProbe>();missing->enter(ram.data(),0x18538c,0x80000,object,0x3f800000,a0,a1,name.c_str());
        rejected=false;try{missing->leave(0x18538c,0x80000,correct,name.c_str());}catch(const std::runtime_error&){rejected=true;}
        check(rejected,"Return silently accepted missing actual coefficient boundary");
        probe->enter(nullptr,0,0,0,0,a0,a1,"");probe->leave(0,0,correct,"");
        _mm_setcsr(saved);std::filesystem::remove_all(dir);
        std::cout<<"PASS paired actual color inputs/coefficient/return; mismatch detection; inside quota; current membership; RAM/FP unchanged\n";
    }catch(const std::exception& e){_mm_setcsr(saved);if(!dir.empty())std::filesystem::remove_all(dir);std::cerr<<e.what()<<'\n';return 1;}
}
