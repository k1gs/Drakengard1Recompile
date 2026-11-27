#include "ee_grouphead_probe.h"
#include <chrono>
#include <filesystem>
#include <immintrin.h>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
constexpr uint32_t object=0x10000,region=0x3475e0+8*0x2090;
void check(bool value,const char* message) { if(!value)throw std::runtime_error(message); }
void put(std::vector<uint8_t>& ram,uint32_t a,uint32_t bits) { std::memcpy(ram.data()+a,&bits,4); }
void scalar(std::vector<uint8_t>& ram,uint32_t a,float value) { std::memcpy(ram.data()+a,&value,4); }
std::string lastRecord(const std::filesystem::path& path) {
    std::ifstream in(path);std::string line,last;
    while(std::getline(in,line))last=line;
    return last;
}
struct FpState { unsigned saved{_mm_getcsr()};~FpState(){_mm_setcsr(saved);} };
}
int main() {
    std::filesystem::path directory;
    try {
        for(unsigned i=0;i<100;++i) {
            auto candidate=std::filesystem::temp_directory_path()/("d1-group-window-"+
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"-"+std::to_string(i));
            if(std::filesystem::create_directory(candidate)) {directory=candidate;break;}
        }
        check(!directory.empty(),"Cannot create isolated trace directory");
        std::vector<uint8_t> ram(0x2000000);
        put(ram,object+0x90,0x540b90);put(ram,object+0x974,1);put(ram,object+0xa18,3);
        put(ram,0x4fbd30,4);put(ram,0x3b4f44,2);put(ram,0x3b0680,0x540dc0);scalar(ram,0x3b067c,1);
        scalar(ram,region+0x2030,-10);scalar(ram,region+0x2038,-10);
        scalar(ram,region+0x2020,10);scalar(ram,region+0x2028,10);
        put(ram,region+0x2034,0xffffffff); // PS2 extreme Y must not invalidate horizontal bounds.
        scalar(ram,0x3b0678,-11);
        const drakengard::EeGroupHeadState state{0x1694b8,0x1694b8,object,0,0,0,0};
        auto probe=std::make_unique<drakengard::EeGroupHeadProbe>();
        const auto path=directory/"quota.jsonl";const auto filename=path.string();
        for(unsigned call=0;call<40;++call) {
            put(ram,object+0x38c,call);probe->observe(ram.data(),state,filename.c_str());
        }
        scalar(ram,0x3b0678,-10); // Exact inclusive lower Z edge; no observed object state changed.
        const auto before=ram;
        FpState fp;const auto sticky=(_mm_getcsr()|0x1f80u|0x21u);_mm_setcsr(sticky);
        probe->observe(ram.data(),state,filename.c_str());
        check((_mm_getcsr()&0x3fu)==(sticky&0x3fu),"Observation altered host floating-point flags");
        check(ram==before,"Observation mutated guest RAM");
        auto record=lastRecord(path);
        check(record.find("\"player_inside_target_region\":true")!=std::string::npos,
              "Lost first inside-region Draw after outside quota exhaustion");
        check(record.find("\"capture_window\":2")!=std::string::npos && record.find("\"record\":1,")!=std::string::npos,
              "Inside-region observation did not get an independent finite quota");
        uint32_t z;std::memcpy(&z,ram.data()+0x3b0678,4);
        check(record.find("\"player_position_bits\":[0,0,"+std::to_string(z)+",1065353216]")!=std::string::npos,
              "Recorded position did not come from the actual inside-region state");
        auto inspect=[&](const char* name,const char* expected) {
            const auto output=directory/name;const auto text=output.string();
            auto fresh=std::make_unique<drakengard::EeGroupHeadProbe>();const auto frozen=ram;
            _mm_setcsr(sticky);fresh->observe(ram.data(),state,text.c_str());
            check((_mm_getcsr()&0x3fu)==(sticky&0x3fu),"Window classification altered host FP flags");
            check(ram==frozen,"Window classification mutated guest RAM");
            check(lastRecord(output).find(expected)!=std::string::npos,"Incorrect horizontal region classification");
        };
        scalar(ram,0x3b0678,0);scalar(ram,region+0x2030,0);scalar(ram,region+0x2020,0);
        put(ram,0x3b0670,0x80000000);inspect("zero.jsonl","\"player_inside_target_region\":true");
        put(ram,0x3b0670,0x7f800001);inspect("unknown.jsonl","\"player_inside_target_region\":null");
        scalar(ram,0x3b0670,0);scalar(ram,region+0x2030,1);scalar(ram,region+0x2020,-1);
        inspect("reversed.jsonl","\"player_inside_target_region\":null");
        scalar(ram,region+0x2030,-10);scalar(ram,region+0x2020,10);
        auto recycling=std::make_unique<drakengard::EeGroupHeadProbe>();
        const auto recyclePath=directory/"recycle.jsonl";const auto recycleName=recyclePath.string();
        for(unsigned i=0;i<32;++i) {
            auto s=state;s.object=0x20000+i*0x1000;
            put(ram,s.object+0x90,0x540b90);put(ram,s.object-0x10,0x584588);
            recycling->observe(ram.data(),s,recycleName.c_str());
        }
        for(unsigned i=0;i<32;++i)put(ram,0x20000+i*0x1000-0x10,0x584560);
        auto current=state;current.object=0x50000;
        put(ram,current.object+0x90,0x540b90);put(ram,current.object-0x10,0x584588);
        const auto retiredBefore=ram;_mm_setcsr(sticky);
        recycling->observe(ram.data(),current,recycleName.c_str());
        check((_mm_getcsr()&0x3fu)==(sticky&0x3fu) && ram==retiredBefore,
              "Retired diagnostic slot reuse changed RAM or host FP flags");
        const auto recycled=lastRecord(recyclePath);
        check(recycled.find("\"object\":327680,")!=std::string::npos,
              "Lost current active actor after historical cache entries retired");
        check(recycled.find("\"slot_owner\":5784968,")!=std::string::npos,
              "Live pool ownership missing from actual method observation");
        // Selection captures must read the array base, never the advanced S5 end.
        auto selection=state;selection.point=selection.pc=0x1697ec;
        selection.sp=0x80000;selection.a1=2;selection.selected=2;selection.descriptorEnd=selection.sp+32;
        selection.child=object+0x3a0;selection.index=0;
        for(unsigned i=0;i<12;++i)put(ram,selection.sp+i*4,0xabc000+i);
        put(ram,object+0x410,4);put(ram,object+0x4b0,3);
        const auto selectedPath=directory/"selection.jsonl";const auto selectedName=selectedPath.string();
        const auto selectionBefore=ram;
        probe->observe(ram.data(),selection,selectedName.c_str());
        const auto selectedRecord=lastRecord(selectedPath);
        check(selectedRecord.find("\"descriptor_words\":[11255808,11255809,11255810,11255811,11255812,11255813,11255814,11255815]")!=std::string::npos,
              "Selected descriptors were not captured from SP base with exact count");
        selection.point=selection.pc=0x16966c;
        probe->observe(ram.data(),selection,selectedName.c_str());
        check(lastRecord(selectedPath).find("\"child_state\":4")!=std::string::npos,
              "Child rejection observation lost the actual state");
        selection.point=selection.pc=0x1697ec;selection.a1=0xffffffff;selection.sp=0x1fffff0;
        probe->observe(ram.data(),selection,selectedName.c_str());
        const auto invalidRecord=lastRecord(selectedPath);
        check(invalidRecord.find("\"descriptors_valid\":false")!=std::string::npos &&
              invalidRecord.find("\"descriptor_words\"")==std::string::npos,
              "Invalid selected count read unbounded descriptor memory");
        check(ram==selectionBefore,"Selection observation changed guest RAM");
        put(ram,object-0x10,0x584588);
        const auto writerBefore=ram;
        const auto writerPath=directory/"writer.jsonl";const auto writerName=writerPath.string();
        probe->observeWrite(ram.data(),0x168038,object+0x3a0,4,0x90000,0,0x168954,writerName.c_str());
        const auto writerRecord=lastRecord(writerPath);
        check(writerRecord.find("\"state_before\":4,\"state_intended\":4")!=std::string::npos &&
              writerRecord.find("\"child_index\":0")!=std::string::npos,
              "Actual child-state writer lost parent/index/value correlation");
        check(writerRecord.find("\"draw_caller\"")==std::string::npos,"Writer stack mislabeled as Draw frame");
        check(ram==writerBefore,"Writer observation performed the pending store");
        std::filesystem::remove_all(directory);
        std::cout<<"PASS: first inside Draw retained after outside quota; inclusive edge/signed zero/unknown bounds; RAM and host FP flags preserved\n";
    } catch(const std::exception& error) {
        if(!directory.empty())std::filesystem::remove_all(directory);
        std::cerr<<error.what()<<'\n';return 1;
    }
}
