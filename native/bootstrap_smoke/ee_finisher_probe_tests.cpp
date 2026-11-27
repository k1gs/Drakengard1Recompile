#include "ee_finisher_probe.h"
#include <chrono>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

int main() try {
    constexpr uint32_t caim=0x3b05f0, pool=0x3fc100, node=pool+0x60, head=pool+0x28, tail=pool+0x38;
    constexpr uint32_t left=node+0x1b0, right=left+0x1b0;
    constexpr uint32_t sp=0x20000, target=0x17000, code=2, type=0x23d;
    std::vector<uint8_t> ram(0x2000000);
    const auto put=[&](uint32_t a,uint32_t v){std::memcpy(ram.data()+a,&v,sizeof(v));};
    put(caim+0x90,0x540dc0); put(0x4fbd30,4); put(0x3b4f44,2);
    put(caim+0x110,0x100); put(caim+0x2dc,4); put(caim+0x2ec,2); put(caim+0x2f8,2); put(caim+0x6d8,code);
    put(sp-0x28,0x17ce88);
    for (auto p : {node,left,right}) {
        put(p,head); put(p+0x20,2); put(p+0x24,type); put(p+0x90,0x5414d8); put(p+0xa0,pool);
    }
    auto connect=[&](uint32_t previous,uint32_t next){put(previous+8,next);put(next+4,previous);};
    auto list=[&](std::initializer_list<uint32_t> order){
        put(head+4,0); put(tail+8,0);
        uint32_t previous=head;
        for (auto p : order) { connect(previous,p); previous=p; }
        connect(previous,tail);
        put(pool+0x4c,static_cast<uint32_t>(order.size()));
    };
    list({node});
    const auto f=std::filesystem::temp_directory_path()/("ee-finisher-"+std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count())+".jsonl");
    const auto path=f.string();
    struct Cleanup { std::filesystem::path f; ~Cleanup(){std::error_code ec;std::filesystem::remove(f,ec);} } cleanup{f};
    drakengard::EeFinisherProbe probe;
    auto begin=[&]{probe.begin(ram.data(),0x17ce88,sp,caim+0x30,code,0,path.c_str());};
    auto registered=[&]{probe.registered(ram.data(),0x1713f8,sp-0x1f0,node,path.c_str());};
    auto end=[&]{probe.end(ram.data(),sp-0x1b0,path.c_str());};
    auto recv=[&](uint64_t collision){probe.receiver(ram.data(),0x18c5c8,node,target,collision,path.c_str());};
    begin(); registered(); end(); recv(1); // No ordinary primary swing.
    probe.primary(ram.data(),caim);
    probe.begin(ram.data(),0x1713f8,sp,caim+0x30,code,0,path.c_str());
    registered(); end(); recv(2);
    begin(); registered(); end(); recv(3);
    probe.release(node); recv(4);
    begin(); registered(); end();
    put(tail+4,0); recv(5); put(tail+4,node);
    probe.registered(ram.data(),0,sp-0x1f0,node,path.c_str()); recv(6);
    begin(); registered(); end(); probe.resetPool(pool);recv(7);
    begin(); registered(); end(); probe.primary(ram.data(),caim);recv(8);
    begin(); put(sp-0x28,0);registered();put(sp-0x28,0x17ce88);end();recv(9);
    begin(); probe.registered(ram.data(),0x171594,sp-0x1f0,node,path.c_str());end();recv(10);
    auto attempt=[&](uint64_t id) { begin(); registered(); end(); recv(id); };
    list({node,right});      attempt(11);
    list({left,node,right}); attempt(12);
    list({left,node});       attempt(13);
    // Make the wrong sentinel reciprocal too, to exercise the direction check.
    list({node,right}); connect(tail,node); attempt(14);
    list({left,node});  connect(node,head); attempt(15);
    list({left,node,right}); put(left+8,right); attempt(16);
    list({left,node,right}); put(right+4,left); attempt(17);
    list({node});
    begin(); registered(); end();
    for (uint64_t id=20; id<30; ++id) recv(id);
    probe.receiver(ram.data(),0x18c5c8,node,target+0x100,30,path.c_str());
    std::ifstream stream(f);
    const std::string log{std::istreambuf_iterator<char>(stream),std::istreambuf_iterator<char>()};
    stream.close();
    auto count=[&](std::string_view needle) {
        std::size_t result{}, at{};
        while((at=log.find(needle,at))!=std::string::npos) {++result;at+=needle.size();}
        return result;
    };
    if(count("\"event\":\"receiver\"")!=16 || count("\"event\":\"no_allocation\"")!=5 ||
       count("\"event\":\"allocated\"")!=9)
        throw std::runtime_error("Finisher source identity, lifetime or receiver evidence changed");
    for (auto id : {3,10,11,12,13})
        if (count("\"collision\":"+std::to_string(id)+"}")!=1)
            throw std::runtime_error("Lost a live finisher at a valid position in the active list");
    for (unsigned id=20; id<=30; ++id) {
        const auto recipient=id==30 ? target+0x100 : target;
        if (count("\"target\":"+std::to_string(recipient)+",\"collision\":"+std::to_string(id)+"}")!=1)
            throw std::runtime_error("Lost a later collision from the same registered finisher");
    }

    const auto quotaStart=std::filesystem::file_size(f);
    drakengard::EeFinisherProbe limited;
    limited.primary(ram.data(),caim);
    limited.begin(ram.data(),0x17ce88,sp,caim+0x30,code,0,path.c_str());
    limited.registered(ram.data(),0x1713f8,sp-0x1f0,node,path.c_str());
    limited.end(ram.data(),sp-0x1b0,path.c_str());
    for (uint64_t id=1000; id<1300; ++id)
        limited.receiver(ram.data(),0x18c5c8,node,target,id,path.c_str());
    std::ifstream quota(f,std::ios::binary);
    quota.seekg(static_cast<std::streamoff>(quotaStart));
    unsigned records=0;
    std::string line,last;
    while (std::getline(quota,line)) {++records;last=line;}
    // Dispatch and allocation occupy two records before the first collision.
    if (records!=256 || last.find("\"collision\":1253}")==std::string::npos)
        throw std::runtime_error("The shared 256-event limit changed");
    std::cout<<"Finisher list positions, lifetime, all collision passes and shared quota passed\n";
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
