#include "ee_caim_receiver.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {
struct FixtureDirectory {
    std::filesystem::path dir=std::filesystem::temp_directory_path()/
        ("drakengard-caim-receiver-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::string base=(dir/"receiver").string();
    FixtureDirectory() {
        if(!std::filesystem::create_directory(dir))throw std::runtime_error("Cannot create receiver fixture directory");
    }
    ~FixtureDirectory() {
        std::error_code e;
        for(auto suffix:{".jsonl",".1.open",".1.close",".2.open",".2.queued"})std::filesystem::remove(base+suffix,e);
        std::filesystem::remove(dir,e);
    }
};
}

int main() {
    FixtureDirectory fixture;
    const auto& base=fixture.base;
    constexpr uint32_t caim=0x3b05f0, ra=0x18c5c8, sp=0x1f00000, src=0x100000;
    std::vector<uint8_t> ram(0x2000000);
    auto put=[&](uint32_t addr,uint32_t v){std::memcpy(ram.data()+addr,&v,4);};
    auto mark=[&](const std::string& last){std::ofstream f(base+last);};
    auto req=[](bool ok,const char* message){if(!ok)throw std::runtime_error(message);};
    auto read=[&]{
        std::ifstream f(base+".jsonl");
        return std::string(std::istreambuf_iterator<char>(f),{});
    };
    auto lines=[](const std::string& bytes){unsigned n=0;for(char c:bytes)n+=c=='\n';return n;};
    drakengard::EeCaimReceiver receiver;
    put(caim+0x90,0x540dc0);put(0x4fbd30,4);put(0x3b4f44,2);
    put(caim+0x280,68);put(caim+0x2d0,2);put(caim+0x2dc,2);
    put(caim+0x66c,0x80);put(0x346860,0xfeff7900);put(sp-8,ra);
    auto enter=[&]{receiver.entry(ram.data(),base.c_str(),caim,ra,sp,src);};
    auto body=[&](uint32_t pc,uint32_t v=0){receiver.body(ram.data(),pc,sp-0x60,src,v);};
    auto leave=[&](uint32_t result){body(0x179de0);receiver.leave(ram.data(),base.c_str(),sp-0x60,ra,result);};
    for(int i=0;i<256;++i){enter();leave(0);}
    req(read().empty(),"background contacts wrote into the attempt");
    mark(".1.open");
    for(int i=0;i<70;++i){enter();leave(0);}
    enter();leave(1);
    enter();body(0x179dc0,2);leave(2); // An unrelated result 2 must stay separate.
    enter();body(0x179da8);body(0x179dc0,2);leave(2);
    auto old=read();
    req(lines(old)==68 && old.find("\"bucket\":0")!=std::string::npos,"rejection quota starved or exceeded");
    req(old.find("\"result\":2,\"angle_taken\":true,\"guard_handler\":true")!=std::string::npos,"taken guard missing");
    req(old.find("\"result\":2,\"angle_taken\":false,\"guard_handler\":false")!=std::string::npos,"other result 2 marked guarded");
    enter();body(0x179de0);receiver.leave(ram.data(),base.c_str(),sp-0x60,ra+4,1);
    enter();receiver.body(ram.data(),0x179de0,sp-0x60,src+4,0);leave(1);
    enter();put(sp-8,ra+4);leave(1);put(sp-8,ra);
    enter();receiver.leave(ram.data(),base.c_str(),sp-0x60,ra,1); // No common S1 epilogue.
    req(read()==old,"mismatched stack, source, return register or missing body paired");
    enter();mark(".1.close");leave(1);
    req(read()==old,"return crossed the closed attempt");
    mark(".2.open");
    enter();mark(".2.queued");leave(1);
    enter();leave(1);
    auto two=read().substr(old.size());
    req(lines(two)==2 && two.find("\"attempt\":2,\"id\":1")!=std::string::npos,"second attempt never opened");
    req(two.find("\"entry_phase\":0,\"return_phase\":2")!=std::string::npos &&
        two.find("\"entry_phase\":2,\"return_phase\":2")!=std::string::npos,"crossing queue conflated");
    auto before=read();
    enter();body(0x179de0);
    receiver.leave(ram.data(),base.c_str(),sp-0x60,ra,1,std::chrono::steady_clock::now()+std::chrono::seconds(91));
    req(read()==before,"expired pair logged");
    std::cout<<"PASS bounded exact incoming pairs, guard branch, cutoff and independent quotas\n";
}
