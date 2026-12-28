#pragma once

#include "ps2_runtime.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <ostream>
#include <utility>
#include <vector>

namespace drakengard {

// Batched EE timer cycles accumulated on the EE execution thread.
// Flushed every 512 cycles, before any EE timer register read/write, and before device/deadline checks.
inline thread_local uint64_t g_pendingTimerEeCycles = 0u;
inline thread_local uint32_t g_pendingTimerIrqMask = 0u;

// Zero-overhead sampled EE guest PC profiler (samples 1 in 4096 dispatches).
struct EeHotPcSampler {
    static constexpr size_t kSlots = 1024u;
    struct Slot {
        std::atomic<uint32_t> pc{0u};
        std::atomic<uint64_t> count{0u};
    };
    std::array<Slot, kSlots> slots{};
    std::atomic<uint64_t> totalSamples{0u};

    void record(uint32_t pc) noexcept {
        totalSamples.fetch_add(1u, std::memory_order_relaxed);
        uint32_t idx = ((pc >> 2u) ^ (pc >> 12u)) & (kSlots - 1u);
        for (size_t probe = 0; probe < 16u; ++probe) {
            uint32_t cur = slots[idx].pc.load(std::memory_order_relaxed);
            if (cur == pc) {
                slots[idx].count.fetch_add(1u, std::memory_order_relaxed);
                return;
            }
            if (cur == 0u && slots[idx].pc.compare_exchange_strong(cur, pc, std::memory_order_relaxed)) {
                slots[idx].count.fetch_add(1u, std::memory_order_relaxed);
                return;
            }
            idx = (idx + 1u) & (kSlots - 1u);
        }
    }

    void dumpAndReset(std::ostream& out, size_t topN = 12u) {
        const uint64_t total = totalSamples.exchange(0u, std::memory_order_relaxed);
        if (total == 0u) return;
        std::vector<std::pair<uint64_t, uint32_t>> items;
        items.reserve(64u);
        for (auto& s : slots) {
            const uint32_t pc = s.pc.exchange(0u, std::memory_order_relaxed);
            const uint64_t c = s.count.exchange(0u, std::memory_order_relaxed);
            if (pc != 0u && c != 0u) items.emplace_back(c, pc);
        }
        std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        out << "[ee-hot-pcs] samples=" << total;
        const size_t n = std::min(topN, items.size());
        for (size_t i = 0; i < n; ++i) {
            const double pct = 100.0 * double(items[i].first) / double(total);
            out << " 0x" << std::hex << items[i].second << std::dec << "=" << items[i].first
                << "(" << int(pct + 0.5) << "%)";
        }
        out << '\n';
    }
};
inline EeHotPcSampler eeHotPcSampler;

// Verified Europe PAL SLES_523.22 main-loop VBlank busy-wait at 0x27f1b8:
//   jal  0x1215f4  (read T1_COUNT 0x10000800)
//   jalr vtable+0x7c (0x127068 = pure `jr $ra; nop`)
//   jal  0x2800e0  (return *(uint32_t*)(s0 - 0x1140) < 1)
//   bnez v0, 0x27f1b8
// Fail-closed: returns true ONLY when the live vtable entry is literally 0x127068
// and the VBlank completion flag at (s0 - 0x1140) is still 0.
inline bool isDrakengardVBlankSpinWait(const uint8_t* rdram, const R5900Context& ctx) noexcept {
    if (!rdram) return false;
    const uint32_t s0 = getRegU32(&ctx, 16);
    const uint32_t s1 = getRegU32(&ctx, 17);
    const uint32_t s1Phys = s1 & 0x1FFFFFFFu;
    if ((s1Phys & 3u) != 0u || s1Phys > PS2_RAM_SIZE - 0x124u) return false;
    uint32_t vtable = 0u;
    std::memcpy(&vtable, rdram + s1Phys + 0x120u, sizeof(vtable));
    const uint32_t entryPhys = (vtable + 0x7Cu) & 0x1FFFFFFFu;
    if ((entryPhys & 3u) != 0u || entryPhys > PS2_RAM_SIZE - 4u) return false;
    uint32_t callback = 0u;
    std::memcpy(&callback, rdram + entryPhys, sizeof(callback));
    if (callback != 0x127068u) return false;

    const uint32_t flagPhys = (s0 - 0x1140u) & 0x1FFFFFFFu;
    if ((flagPhys & 3u) != 0u || flagPhys > PS2_RAM_SIZE - 4u) return false;
    uint32_t flag = 1u;
    std::memcpy(&flag, rdram + flagPhys, sizeof(flag));
    return flag == 0u;
}

} // namespace drakengard
