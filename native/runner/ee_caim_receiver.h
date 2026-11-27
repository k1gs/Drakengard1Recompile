#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

namespace drakengard {

inline const char* eeCaimReceiverPath() {
    static const char* path = std::getenv("DRAKENGARD_EE_CAIM_RECEIVER");
    return path && *path ? path : nullptr;
}

// The ordinary pad owner creates immutable per-attempt markers. Only the guest
// EE thread enters this observer. It never changes EE RAM or the main hit log.
class EeCaimReceiver {
    static constexpr uint32_t caim = 0x3b05f0, vtable = 0x540dc0;
    using Clock = std::chrono::steady_clock;
    enum Bucket : unsigned { rejected, accepted, guarded, other };
    static constexpr std::array<unsigned,4> limits{64,32,16,16};
    struct Player { uint32_t hp{},state{},next{},handler{},flags{},held{},raw{}; };
    struct Call {
        uint32_t id{}, sp{}, ra{}, source{}, phase{};
        Player entry{};
        bool angle{}, handler{}, body{};
    };
    std::array<Call,8> stack{};
    std::array<unsigned,4> counts{};
    unsigned attempt{1}, depth{}, overflow{}, serial{};
    bool active{};
    Clock::time_point expiry{};
    std::string prefix;

    static uint32_t word(const uint8_t* ram,uint32_t addr) {
        uint32_t value;
        std::memcpy(&value,ram+addr,sizeof(value));
        return value;
    }
    static bool range(uint32_t addr,uint32_t bytes) {
        return addr>=0x10000 && addr<=0x2000000 && bytes<=0x2000000-addr;
    }
    static bool field(const uint8_t* ram) {
        return ram && word(ram,caim+0x90)==vtable && word(ram,0x4fbd30)==4 &&
               word(ram,0x3b4f34)==0 && word(ram,0x3b4f44)==2 &&
               !(word(ram,0x48a42c)|word(ram,0x48a430)|word(ram,0x48a434));
    }
    static Player player(const uint8_t* ram) {
        return {word(ram,caim+0x280),word(ram,caim+0x2d0),word(ram,caim+0x2d4),
                word(ram,caim+0x2dc),word(ram,caim+0x6f4),word(ram,caim+0x66c),word(ram,0x346860)>>16};
    }
    bool marked(const char* type) const {
        std::error_code error;
        return std::filesystem::is_regular_file(prefix+type,error);
    }
    unsigned phase() const {
        if(marked(".queued")) return 2;
        return marked(".opening") ? 1 : 0;
    }
    bool current(const char* base,Clock::time_point now) {
        while (attempt<=18) {
            if(prefix.empty()) prefix=std::string(base)+"."+std::to_string(attempt);
            if(marked(".close")) {
                ++attempt; active=false; prefix.clear(); depth=overflow=serial=0; counts={};
                continue;
            }
            if(!active) {
                if(!marked(".open")) return false;
                active=true; expiry=now+std::chrono::seconds(90);
            }
            return now<expiry;
        }
        return false;
    }
    static void writePlayer(std::ostream& out,const Player& p) {
        out<<"{\"hp\":"<<p.hp<<",\"state\":"<<p.state<<",\"next\":"<<p.next
           <<",\"handler\":"<<p.handler<<",\"flags\":"<<p.flags<<",\"held\":"<<p.held<<",\"raw\":"<<p.raw<<"}";
    }
public:
    void entry(const uint8_t* ram,const char* base,uint32_t obj,uint32_t ra,uint32_t sp,uint32_t src,
               Clock::time_point now=Clock::now()) {
        if(!current(base,now)) return;
        if(depth==stack.size()) { ++overflow; return; }
        auto& c=stack[depth++]; c={};
        if(obj!=caim || !field(ram) || !range(src,0x160) || sp<0x60 || !range(sp-0x60,0x60)) return;
        c={++serial,sp,ra,src,phase(),player(ram)};
    }
    void body(const uint8_t* ram,uint32_t pc,uint32_t sp,uint32_t src,uint32_t value) {
        if(!depth || overflow) return;
        auto& c=stack[depth-1];
        if(!c.id || c.sp-0x60!=sp || c.source!=src || word(ram,sp+0x58)!=c.ra) { c.id=0; return; }
        if(pc==0x179da8) c.angle=true;  // Executed exclusively inside the taken BC1TL.
        if(pc==0x179dc0) c.handler=c.angle && value==2; // S3 is copied to A1 in its delay slot.
        if(pc==0x179de0) c.body=true;   // S1 still holds the original source on every epilogue.
    }
    void leave(const uint8_t* ram,const char* base,uint32_t sp,uint32_t ra,uint32_t result,
               Clock::time_point now=Clock::now()) {
        if(overflow) { --overflow; return; }
        if(!depth) return;
        const auto c=stack[--depth];
        if(!c.id || !c.body || !field(ram) || sp!=c.sp-0x60 || ra!=c.ra ||
           word(ram,sp+0x58)!=ra || now>=expiry || marked(".close")) return;
        const auto bucket=result==0?rejected:result==1?accepted:result==2 && c.handler?guarded:other;
        auto& seen=counts[bucket];
        if(seen>limits[bucket]) return;
        std::ofstream f(std::string(base)+".jsonl",std::ios::app);
        if(seen++==limits[bucket]) {
            f<<"{\"event\":\"limit\",\"attempt\":"<<attempt<<",\"bucket\":"<<bucket<<"}\n";
        } else {
            f<<"{\"event\":\"pair\",\"attempt\":"<<attempt<<",\"id\":"<<c.id<<",\"caim\":"<<caim
             <<",\"vptr\":"<<vtable<<",\"source\":"<<c.source<<",\"entry_sp\":"<<c.sp
             <<",\"return_sp\":"<<sp<<",\"entry_ra\":"<<c.ra<<",\"return_ra\":"<<ra<<",\"saved_ra\":"<<word(ram,sp+0x58)
             <<",\"point\":"<<0x179df4<<",\"result\":"<<result<<",\"angle_taken\":"<<(c.angle?"true":"false")
             <<",\"guard_handler\":"<<(c.handler?"true":"false")<<",\"entry_phase\":"<<c.phase
             <<",\"return_phase\":"<<phase()<<",\"entry\":";
            writePlayer(f,c.entry); f<<",\"return\":"; writePlayer(f,player(ram)); f<<"}\n";
        }
        f.flush(); if(!f) throw std::runtime_error("Cannot write Caim receiver window");
    }
};
inline EeCaimReceiver eeCaimReceiver;
}
