#include "vif1_phase_time.h"

#include <chrono>
#include <iostream>
#include <stdexcept>

namespace {
using namespace drakengard;
using namespace std::chrono_literals;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

const Vif1WorkBin& bin(const Vif1WorkTotals& totals, Vif1Work phase) {
    return totals.bins[static_cast<std::size_t>(phase)];
}

void exclusiveWaitTime() {
    const Vif1PacketClock::Clock::time_point start{};
    Vif1PacketClock packet(1, start);
    packet.enter({Vif1Work::Direct, false}, start + 5ns);
    packet.enter({Vif1Work::Direct, true, Vif1FifoSite::CapacityBegin}, start + 15ns);
    packet.enter({Vif1Work::Direct, true, Vif1FifoSite::Finish}, start + 35ns);
    packet.enter({Vif1Work::Direct, false}, start + 45ns);
    packet.enter({Vif1Work::VuRun, false}, start + 60ns);
    packet.enter({Vif1Work::VuRun, true, Vif1FifoSite::CapacityDraw}, start + 80ns);
    packet.enter({}, start + 90ns);

    const auto& direct = bin(packet.totals, Vif1Work::Direct);
    const auto& vu = bin(packet.totals, Vif1Work::VuRun);
    require(bin(packet.totals, Vif1Work::Other).workNs == 5, "Lost packet entry time");
    require(direct.workNs == 25 && direct.fifoWaitNs == 30, "DIRECT work overlaps its FIFO wait");
    require(vu.workNs == 20 && vu.fifoWaitNs == 10, "VU wait attributed to the wrong operation");
    const auto& sites = packet.totals.directWaits;
    require(sites[static_cast<std::size_t>(Vif1FifoSite::CapacityBegin)].ns == 20, "Wrong DIRECT capacity time");
    require(sites[static_cast<std::size_t>(Vif1FifoSite::Finish)].ns == 10, "Wrong DIRECT FINISH time");
    require(sites[static_cast<std::size_t>(Vif1FifoSite::CapacityDraw)].ns == 0, "VU wait counted in DIRECT");
}

void captureBoundaries() {
    Vif1PacketTime disabled(4);
    require(!disabled.current(), "Disabled capture collected a packet");
    const auto first = vif1WorkCapture.begin();
    uint64_t second{};
    {
        Vif1PacketTime oldPacket(100);
        Vif1WorkTime command(oldPacket, Vif1Work::Direct);
        {
            Vif1PacketTime nested(8);
            require(nested.current() == oldPacket.current(), "Nested packet started a second clock");
        }
        require(oldPacket.current()->active.kind == Vif1Work::Direct, "Nested packet lost its parent");
        vif1WorkCapture.end(first);
        second = vif1WorkCapture.begin();
    }
    require(vif1WorkCapture.snapshot(second).packets == 0, "Previous capture published into a new session");
    {
        Vif1PacketTime current(16);
        {
            Vif1WorkTime command(current, Vif1Work::Direct);
            const auto waiting = Vif1WorkTime::fifoWait(Vif1FifoSite::Upload);
        }
        uint64_t cycles = UINT64_MAX - 1;
        const auto vu = Vif1WorkTime::vuRun(true, cycles);
        cycles += 4;
    }
    const auto captured = vif1WorkCapture.snapshot(second);
    require(captured.packets == 1 && captured.inputBytes == 16, "Current packet counted incorrectly");
    require(captured.vuCycles == 4 && bin(captured, Vif1Work::VuRun).entries == 1, "Incorrect guest cycle delta");
    const auto& upload = captured.directWaits[static_cast<std::size_t>(Vif1FifoSite::Upload)];
    require(upload.waits == 1 && upload.ns == bin(captured, Vif1Work::Direct).fifoWaitNs, "DIRECT wait lost on publication");
    vif1WorkCapture.end(second);
}
}

int main() {
    try {
        exclusiveWaitTime();
        captureBoundaries();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
