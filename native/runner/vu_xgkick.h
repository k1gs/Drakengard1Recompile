#pragma once
#include <cstdint>
#include <cstring>
#include <limits>

namespace drakengard {
// Bytes are written at transfer time and submitted only up to the final
// parsed EOP. Reset the transfer state while retaining its output storage.
template<class Pipeline>
inline void resetVuKickProgress(Pipeline& kick) noexcept {
    kick.sourceAddress = 0;
    kick.totalBytes = 0;
    kick.copiedBytes = 0;
    kick.currentTagEnd = 0;
    kick.cycleCredit = 0;
    kick.issueCycle = 0;
    kick.active = false;
    kick.currentTagEop = false;
}

// The source bank is nonempty and distinct from the private packet buffer.
// One call corresponds to one due qword, after that cycle's LSU writeback.
inline void copyVuKickQword(uint8_t* packet, const uint8_t* bank, uint32_t size, uint32_t address) noexcept {
    if (size >= 16 && address <= std::numeric_limits<uint32_t>::max() - 15u) {
        const uint32_t start = address < size ? address : address % size;
        const uint32_t tail = size - start;
        if (tail >= 16) {
            std::memcpy(packet, bank + start, 16);
        } else {
            std::memcpy(packet, bank + start, tail);
            std::memcpy(packet + tail, bank, 16u - tail);
        }
        return;
    }
    // A smaller replacement view on resume may wrap multiple times. At the
    // end of the 32-bit address space the addition wraps before the modulo.
    for (uint32_t i = 0; i < 16; ++i)
        packet[i] = bank[(address + i) % size];
}
}
