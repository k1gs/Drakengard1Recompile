#include "ee_infantry_probe.h"
#include <chrono>
#include <filesystem>
#include <immintrin.h>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void put(std::vector<uint8_t>& ram,uint32_t a,uint32_t bits){std::memcpy(ram.data()+a,&bits,4);}
std::string last(const std::filesystem::path& path){std::ifstream in(path);std::string line,result;while(std::getline(in,line))result=line;return result;}
}
int main(){
    std::filesystem::path directory;
    const unsigned saved=_mm_getcsr();
    try {
        for(unsigned i=0;i<100;++i){auto p=std::filesystem::temp_directory_path()/("d1-infantry-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"-"+std::to_string(i));if(std::filesystem::create_directory(p)){directory=p;break;}}
        check(!directory.empty(),"No isolated Infantry trace directory");
        std::vector<uint8_t> ram(0x2000000);
        constexpr uint32_t object=0x10000,parent=0x20000,head=0x584588,tail=head+0x10,region=0x3475e0+8*0x2090;
        put(ram,head+8,object-0x10);put(ram,object-0x10,head);put(ram,object-0xc,head);put(ram,object-8,parent-0x10);
        put(ram,parent-0x10,head);put(ram,parent-0xc,object-0x10);put(ram,parent-8,tail);put(ram,tail+4,parent-0x10);
        put(ram,object+0x90,0x540c68);put(ram,parent+0x90,0x540b90);put(ram,parent+0xa18,1);
        put(ram,object+0x3ac,parent);put(ram,parent+0x42c,object);put(ram,parent+0x410,4);
        put(ram,0x4fbd30,4);put(ram,0x3b4f44,2);put(ram,0x3b0680,0x540dc0);put(ram,0x3b067c,0x3f800000);
        put(ram,region+0x2030,0xbf800000);put(ram,region+0x2038,0xbf800000);
        put(ram,region+0x2020,0x3f800000);put(ram,region+0x2028,0x3f800000);put(ram,region+0x2034,0xffffffff);
        put(ram,0x3b0678,0xc0000000);
        drakengard::EeInfantryState state{0x185394,object,0x18538c,0,0x80000,0x800000,0,0,0,0,0x100000002ull};
        auto probe=std::make_unique<drakengard::EeInfantryProbe>();
        const auto path=directory/"trace.jsonl";const auto name=path.string();
        for(unsigned i=0;i<40;++i){state.f20bits=i;probe->observe(ram.data(),state,name.c_str());}
        put(ram,0x3b0678,0xbf800000); // Inclusive region edge, independent from exhausted outside quota.
        const auto before=ram;const unsigned sticky=saved|0x1f80|0x21;_mm_setcsr(sticky);
        probe->observe(ram.data(),state,name.c_str());
        check(ram==before,"Infantry observer changed guest RAM");check((_mm_getcsr()&0x3f)==(sticky&0x3f),"Infantry observer changed host FP flags");
        const auto record=last(path);
        check(record.find("\"capture_window\":2")!=std::string::npos && record.find("\"record\":1,")!=std::string::npos,"Lost first inside Infantry after outside quota exhaustion");
        check(record.find("\"v0_u64\":4294967298")!=std::string::npos,"Truncated actual guest return value");
        check(record.find("\"parent_current_live\":true,\"parent_child_links\":[{\"index\":0,\"child\":132000,\"state\":4}]")!=std::string::npos,"Lost current reciprocal parent-child identity");
        put(ram,parent+0x90,0x5410f8);state.f20bits=50;probe->observe(ram.data(),state,name.c_str());
        check(last(path).find("\"parent_current_live\":false")!=std::string::npos,"Reused parent vptr was treated as live GroupHead");
        put(ram,object-0xc,0x1ffffff);const auto rejected=directory/"rejected.jsonl";const auto rejectedName=rejected.string();
        probe->observe(ram.data(),state,rejectedName.c_str());check(!std::filesystem::exists(rejected),"Bad reciprocal slot accepted as live Infantry");
        state.object=0x1fffff0;probe->observe(ram.data(),state,rejectedName.c_str());check(!std::filesystem::exists(rejected),"Out-of-range object accepted");
        state.point=0;probe->observe(nullptr,state,"");
        std::filesystem::remove_all(directory);_mm_setcsr(saved);
        std::cout<<"PASS Infantry actual return/parent lifetime/reciprocal membership/window quota/RAM and FP preservation\n";
    } catch(const std::exception& e){if(!directory.empty())std::filesystem::remove_all(directory);_mm_setcsr(saved);std::cerr<<e.what()<<'\n';return 1;}
}
