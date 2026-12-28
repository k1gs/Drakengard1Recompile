#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace drakengard::gsIndexedSnapshot {

enum class Bits : uint8_t { Four = 4, Eight = 8 };
constexpr std::size_t maxPixels = 1024u * 1024u;

// A complete immutable image carries its own RGBA palette. The draw supplies
// dimensions and encoding. Fixing the palette width lets the producer allocate
// exactly one output and validate a block's length before reading its indices.
inline std::size_t packedBytes(std::size_t pixels, Bits bits) noexcept {
    if (!pixels || pixels > maxPixels) return 0;
    if (bits == Bits::Four) return 16 * 4 + (pixels + 1) / 2;
    if (bits == Bits::Eight) return 256 * 4 + pixels;
    return 0;
}

// The sampler has the guest index before it resolves the CLUT. Only read the
// palette color on the first use of each guest index. First-use color order
// makes equivalent images canonical even if the guest reorders its palette or
// changes an unused entry. All four color bytes participate, including alpha.
template<class ReadIndex, class Lookup>
std::optional<std::vector<uint8_t>> capture(std::size_t pixels, Bits bits, ReadIndex readIndex, Lookup lookup) {
    const auto size = packedBytes(pixels, bits);
    if (!size || size >= pixels * 4) return {};
    const unsigned entries = bits == Bits::Four ? 16 : 256;
    std::array<uint16_t, 256> canonical{};
    std::array<uint32_t, 256> palette;
    unsigned used = 0;
    // Open-addressed hash table for O(1) color dedup on 8-bit palettes while
    // preserving exact canonical first-use order.
    std::array<uint16_t, 512> colorSlot{}; // 0 = empty, slot + 1 otherwise
    std::vector<uint8_t> result(size);
    auto* indices = result.data() + entries * 4;
    for (std::size_t i = 0; i < pixels; ++i) {
        const unsigned index = readIndex(i);
        if (index >= entries) return {};
        if (!canonical[index]) {
            const uint32_t color = lookup(uint8_t(index));
            unsigned slot = used;
            if (bits == Bits::Eight) {
                uint32_t h = (color * 2654435761u) >> 23u;
                while (true) {
                    const uint16_t entry = colorSlot[h];
                    if (!entry) {
                        slot = used++;
                        palette[slot] = color;
                        std::memcpy(result.data() + slot * 4, &color, sizeof(color));
                        colorSlot[h] = uint16_t(slot + 1);
                        break;
                    }
                    if (palette[entry - 1] == color) {
                        slot = entry - 1;
                        break;
                    }
                    h = (h + 1u) & 511u;
                }
            } else {
                slot = 0;
                while (slot < used && palette[slot] != color) ++slot;
                if (slot == used) {
                    palette[used++] = color;
                    std::memcpy(result.data() + slot * 4, &color, sizeof(color));
                }
            }
            canonical[index] = uint16_t(slot + 1);
        }
        const unsigned slot = canonical[index] - 1;
        if (bits == Bits::Eight) indices[i] = uint8_t(slot);
        else if (i & 1) indices[i / 2] |= uint8_t(slot << 4);
        else indices[i / 2] = uint8_t(slot);
    }
    return result;
}

inline bool unpack(std::span<const uint8_t> packed, Bits bits, std::span<uint8_t> rgba) noexcept {
    if (rgba.size() % 4) return false;
    const auto count = rgba.size() / 4;
    const auto required = packedBytes(count, bits);
    if (!required || packed.size() != required) return false;
    const bool four = bits == Bits::Four;
    const auto* indices = packed.data() + (four ? 16 : 256) * 4;
    if (four && (count & 1) && (indices[count / 2] & 0xf0)) return false;
    for (std::size_t i = 0; i < count; ++i) {
        const unsigned index = four ? (indices[i / 2] >> ((i & 1) * 4)) & 15 : indices[i];
        std::memcpy(rgba.data() + i * 4, packed.data() + index * 4, 4);
    }
    return true;
}

} // namespace drakengard::gsIndexedSnapshot
