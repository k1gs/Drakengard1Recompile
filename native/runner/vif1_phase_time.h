#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <ostream>
#include <string_view>

namespace drakengard {

enum class Vif1Work : std::size_t { Other, Unpack, Direct, UnmaskPath3, MicroControl, VuRun, Count };
inline constexpr std::size_t vif1WorkCount = static_cast<std::size_t>(Vif1Work::Count);

enum class Vif1FifoSite : std::size_t {
    CapacityDraw, CapacityClut, CapacityTexFlush, CapacityBegin, CapacityUpload,
    BeginHostToLocal, BeginLocalToHost, BeginLocalToLocal, BeginDisabled, Upload,
    PublicTransfer, Finish, Signal, Label, Readback, VBlank, Other, Count
};
inline constexpr std::size_t vif1FifoSiteCount = static_cast<std::size_t>(Vif1FifoSite::Count);

struct Vif1FifoWaitBin {
    int64_t ns{};
    uint64_t waits{};
};

struct Vif1WorkBin {
    int64_t workNs{}, fifoWaitNs{};
    uint64_t entries{}, waits{};
};

struct Vif1WorkTotals {
    uint64_t packets{}, inputBytes{}, vuCycles{};
    std::array<Vif1WorkBin, vif1WorkCount> bins{};
    std::array<Vif1FifoWaitBin, vif1FifoSiteCount> directWaits{};
};

// Publish complete outer packets. A UI snapshot cannot split the time or
// counters of one packet. An old packet cannot publish to a rearmed session.
class Vif1WorkCapture {
public:
    static bool requested() noexcept {
        const char* value = std::getenv("DRAKENGARD_VIF1_PHASES");
        return value && std::string_view(value) == "1";
    }

    uint64_t begin() {
        std::lock_guard guard(mutex);
        totals = {};
        if (++serial == 0) ++serial;
        epoch.store(serial, std::memory_order_release);
        return serial;
    }

    void end(uint64_t session) {
        std::lock_guard guard(mutex);
        if (epoch.load(std::memory_order_relaxed) == session)
            epoch.store(0, std::memory_order_release);
    }

    uint64_t active() const noexcept { return epoch.load(std::memory_order_acquire); }

    void publish(uint64_t session, const Vif1WorkTotals& packet) {
        std::lock_guard guard(mutex);
        if (epoch.load(std::memory_order_relaxed) != session) return;
        totals.packets += packet.packets;
        totals.inputBytes += packet.inputBytes;
        totals.vuCycles += packet.vuCycles;
        for (std::size_t i = 0; i < vif1WorkCount; ++i) {
            totals.bins[i].workNs += packet.bins[i].workNs;
            totals.bins[i].fifoWaitNs += packet.bins[i].fifoWaitNs;
            totals.bins[i].entries += packet.bins[i].entries;
            totals.bins[i].waits += packet.bins[i].waits;
        }
        for (std::size_t i = 0; i < vif1FifoSiteCount; ++i) {
            totals.directWaits[i].ns += packet.directWaits[i].ns;
            totals.directWaits[i].waits += packet.directWaits[i].waits;
        }
    }

    Vif1WorkTotals snapshot(uint64_t session) const {
        std::lock_guard guard(mutex);
        return epoch.load(std::memory_order_relaxed) == session ? totals : Vif1WorkTotals{};
    }

private:
    mutable std::mutex mutex;
    std::atomic<uint64_t> epoch{};
    uint64_t serial{};
    Vif1WorkTotals totals{};
};

inline Vif1WorkCapture vif1WorkCapture;

struct Vif1WorkLocation {
    Vif1Work kind = Vif1Work::Other;
    bool fifoWait{};
    Vif1FifoSite site = Vif1FifoSite::Other;
};

struct Vif1PacketClock {
    using Clock = std::chrono::steady_clock;
    uint64_t epoch;
    Clock::time_point since;
    Vif1WorkLocation active{};
    Vif1WorkTotals totals{};

    Vif1PacketClock(uint64_t session, Clock::time_point start) noexcept : epoch(session), since(start) {}

    void enter(Vif1WorkLocation next, Clock::time_point now) noexcept {
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - since).count();
        auto& bin = totals.bins[static_cast<std::size_t>(active.kind)];
        (active.fifoWait ? bin.fifoWaitNs : bin.workNs) += ns;
        if (active.fifoWait && active.kind == Vif1Work::Direct)
            totals.directWaits[static_cast<std::size_t>(active.site)].ns += ns;
        active = next;
        since = now;
    }
};

inline thread_local Vif1PacketClock* vif1CurrentPacket = nullptr;

class Vif1PacketTime {
public:
    explicit Vif1PacketTime(uint32_t bytes) : packet(vif1CurrentPacket) {
        if (packet) {
            previous = packet->active;
            packet->enter({}, Vif1PacketClock::Clock::now());
        } else {
            const auto epoch = vif1WorkCapture.active();
            if (!epoch) return;
            owned.emplace(epoch, Vif1PacketClock::Clock::now());
            packet = vif1CurrentPacket = &*owned;
        }
        ++packet->totals.packets;
        packet->totals.inputBytes += bytes;
        ++packet->totals.bins[static_cast<std::size_t>(Vif1Work::Other)].entries;
    }

    ~Vif1PacketTime() {
        if (!packet) return;
        packet->enter(previous, Vif1PacketClock::Clock::now());
        if (owned) {
            vif1CurrentPacket = nullptr;
            vif1WorkCapture.publish(packet->epoch, packet->totals);
        }
    }

    Vif1PacketTime(const Vif1PacketTime&) = delete;
    Vif1PacketTime& operator=(const Vif1PacketTime&) = delete;
    Vif1PacketClock* current() const noexcept { return packet; }

private:
    std::optional<Vif1PacketClock> owned;
    Vif1PacketClock* packet;
    Vif1WorkLocation previous{};
};

class Vif1WorkTime {
public:
    Vif1WorkTime(const Vif1PacketTime& data, Vif1Work work) noexcept
        : Vif1WorkTime(data.current(), {work, false}, nullptr) {}

    static Vif1WorkTime vuRun(bool vu1, const uint64_t& cycles) noexcept {
        return Vif1WorkTime(vu1 ? vif1CurrentPacket : nullptr, {Vif1Work::VuRun, false}, &cycles);
    }

    static Vif1WorkTime fifoWait(Vif1FifoSite site = Vif1FifoSite::Other) noexcept {
        auto* packet = vif1CurrentPacket;
        return Vif1WorkTime(packet, {packet ? packet->active.kind : Vif1Work::Other, true, site}, nullptr);
    }

    ~Vif1WorkTime() {
        if (!packet) return;
        packet->enter(previous, Vif1PacketClock::Clock::now());
        if (cycles) packet->totals.vuCycles += *cycles - firstCycle;
    }

    Vif1WorkTime(const Vif1WorkTime&) = delete;
    Vif1WorkTime& operator=(const Vif1WorkTime&) = delete;

private:
    Vif1WorkTime(Vif1PacketClock* data, Vif1WorkLocation next, const uint64_t* guestCycles) noexcept
        : packet(data), cycles(guestCycles) {
        if (!packet) return;
        previous = packet->active;
        packet->enter(next, Vif1PacketClock::Clock::now());
        auto& bin = packet->totals.bins[static_cast<std::size_t>(next.kind)];
        if (next.fifoWait) {
            ++bin.waits;
            if (next.kind == Vif1Work::Direct)
                ++packet->totals.directWaits[static_cast<std::size_t>(next.site)].waits;
        } else ++bin.entries;
        if (cycles) firstCycle = *cycles;
    }

    Vif1PacketClock* packet;
    const uint64_t* cycles;
    Vif1WorkLocation previous{};
    uint64_t firstCycle{};
};

inline void writeVif1Work(std::ostream& out, const Vif1WorkTotals& first, const Vif1WorkTotals& last) {
    constexpr std::array names{"other", "unpack", "direct", "unmaskPath3", "microControl", "vuRun"};
    static_assert(names.size() == vif1WorkCount);
    out << "[vif1-phases] packets=" << last.packets - first.packets
        << " inputBytes=" << last.inputBytes - first.inputBytes << " vuCycles=" << last.vuCycles - first.vuCycles;
    int64_t total = 0, outsideVu = 0;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& a = first.bins[i];
        const auto& b = last.bins[i];
        const int64_t work = b.workNs - a.workNs, wait = b.fifoWaitNs - a.fifoWaitNs;
        out << ' ' << names[i] << "Ms=" << work / 1e6 << ' ' << names[i] << "WaitMs=" << wait / 1e6
            << ' ' << names[i] << "Calls=" << b.entries - a.entries << ' ' << names[i] << "Waits=" << b.waits - a.waits;
        total += work + wait;
        if (i != static_cast<std::size_t>(Vif1Work::VuRun)) outsideVu += work + wait;
    }
    out << " closedPacketMs=" << total / 1e6 << " outsideVuMs=" << outsideVu / 1e6 << '\n';
    constexpr std::array sites{"capacityDraw", "capacityClut", "capacityTexFlush", "capacityBegin", "capacityUpload",
        "beginHostToLocal", "beginLocalToHost", "beginLocalToLocal", "beginDisabled", "upload",
        "publicTransfer", "finish", "signal", "label", "readback", "vblank", "other"};
    static_assert(sites.size() == vif1FifoSiteCount);
    out << "[vif1-direct-fifo]";
    for (std::size_t i = 0; i < sites.size(); ++i) {
        out << ' ' << sites[i] << "Ms=" << (last.directWaits[i].ns - first.directWaits[i].ns) / 1e6
            << ' ' << sites[i] << "Waits=" << last.directWaits[i].waits - first.directWaits[i].waits;
    }
    out << '\n';
}

} // namespace drakengard
