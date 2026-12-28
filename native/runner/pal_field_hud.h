#pragma once

#include "game_picture_aspect.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>

namespace drakengard {

enum class PalHudWidget { Radar, Vitality, Weapon, Counter, Dialogue, Caption };

namespace palHud {
inline constexpr uint32_t drawList = 0x4f9254;
inline constexpr uint32_t hud = 0x4f9630;
inline constexpr uint32_t memorySize = 0x2000000;
inline constexpr uint32_t maxWidgetBytes = 128 * 1024;
inline constexpr int left = 0x6c00, top = 0x7100, right = left + 640 * 16;

template<class T> inline T read(const uint8_t* data) {
    T value;
    std::memcpy(&value, data, sizeof(value));
    return value;
}

inline uint16_t horizontal(uint16_t x, PalHudWidget widget) {
    const int anchor = widget == PalHudWidget::Caption ? (left + right) / 2 :
        widget == PalHudWidget::Radar || widget == PalHudWidget::Counter ? right : left;
    // Retain the guest's 12.4 resolution, including subpixel and offscreen vertices.
    return static_cast<uint16_t>((3 * int(x) + anchor + 2) / 4);
}

// Only the PAL HUD builders below produce these local VIF DIRECT lists. Decode
// the GIF register descriptors so UV, RGBA, Z, fog, padding and IMAGE stay intact.
inline std::optional<unsigned> gif(uint8_t* data, size_t bytes, PalHudWidget widget, bool apply) {
    unsigned changed = 0;
    for (size_t pos = 0; pos < bytes;) {
        if (bytes - pos < 16) return std::nullopt;
        const uint64_t tag = read<uint64_t>(data + pos);
        const uint64_t regs = read<uint64_t>(data + pos + 8);
        pos += 16;
        const unsigned loops = unsigned(tag & 0x7fff);
        const unsigned nregs = (unsigned(tag >> 60) + 15u) % 16u + 1u;
        const unsigned format = unsigned(tag >> 58) & 3u;
        const unsigned count = loops * nregs;
        const size_t payload = format == 0 ? size_t(count) * 16 :
            format == 1 ? (size_t(count) + 1) / 2 * 16 : size_t(loops) * 16;
        if (payload > bytes - pos) return std::nullopt;
        // The verified builders submit geometry in REGLIST. Packed A+D
        // holds state and transfer setup. IMAGE bytes may come from a DMA CALL.
        if (format == 1 && count) {
            unsigned vertices = 0;
            bool foreground = true;
            int minX = 65535, maxX = 0, minY = 65535, maxY = 0;
            const auto isVertex = [regs,nregs](unsigned i) {
                const unsigned reg = (regs >> ((i % nregs) * 4)) & 15;
                return reg == 4 || reg == 5 || reg == 12 || reg == 13;
            };
            for (unsigned i = 0; i < count; ++i) {
                if (!isVertex(i)) continue;
                const auto* v = data + pos + i * 8;
                const int x = read<uint16_t>(v), y = read<uint16_t>(v + 2);
                // XYZF2/F3 packs Z in bits 32..55 and fog in 56..63.
                const unsigned reg = (regs >> ((i % nregs) * 4)) & 15;
                const uint32_t zMask = reg == 4 || reg == 12 ? 0xffffffu : 0xffffffffu;
                foreground &= (read<uint32_t>(v + 4) & zMask) == 0xffffu;
                minX = std::min(minX, x); maxX = std::max(maxX, x);
                minY = std::min(minY, y); maxY = std::max(maxY, y);
                ++vertices;
            }
            // Screen-covering fills and strips retain the complete viewport.
            if (vertices && foreground && maxX - minX < 640 * 16 && maxY - minY < 480 * 16) {
                // A single paper backdrop consists of two textured sprites. Its
                // left tile carries a second impression of the portrait frame.
                // Compress it with the frame and carry the adjoining fade to
                // the original right screen edge without changing UV or alpha.
                const bool paperTail = widget == PalHudWidget::Dialogue && vertices == 2 &&
                    minX == left + 160 * 16 && maxX == right && minY == top && maxY == top + 136 * 16;
                changed += vertices;
                if (apply)
                    for (unsigned i = 0; i < count; ++i) {
                        if (!isVertex(i)) continue;
                        auto* v = data + pos + i * 8;
                        const uint16_t original = read<uint16_t>(v);
                        const uint16_t x = paperTail && original == right ? original : horizontal(original, widget);
                        std::memcpy(v, &x, sizeof(x));
                    }
            }
        }
        pos += payload;
    }
    return changed;
}

// Walk inline records in their allocation order. REF/CALL point at shared
// texture resources and their targets are never followed. A malformed range
// is rejected in full before any output is changed.
inline std::optional<unsigned> walkList(uint8_t* data, size_t bytes, PalHudWidget widget, bool apply) {
    unsigned changed = 0;
    for (size_t pos = 0; pos < bytes;) {
        if (bytes - pos < 16) return std::nullopt;
        const uint32_t tag = read<uint32_t>(data + pos);
        const uint16_t qwc = static_cast<uint16_t>(tag);
        const unsigned id = (tag >> 28) & 7;
        const uint32_t vif0 = read<uint32_t>(data + pos + 8);
        const uint32_t vif1 = read<uint32_t>(data + pos + 12);
        pos += 16;
        if (id == 0 || id == 3 || id == 4) continue;
        const size_t payload = size_t(qwc) * 16;
        if (payload > bytes - pos) return std::nullopt;
        if (id == 1 && qwc && vif0 == 0 && vif1 == (0x50000000u | qwc)) {
            const auto n = gif(data + pos, payload, widget, apply);
            if (!n) return std::nullopt;
            changed += *n;
        }
        pos += payload;
    }
    return changed;
}

inline unsigned correctList(uint8_t* data, size_t bytes, PalHudWidget widget) {
    const auto vertices = walkList(data, bytes, widget, false).value_or(0);
    if (vertices) walkList(data, bytes, widget, true);
    return vertices;
}

struct Receipt {
    const uint8_t* memory{};
    uint32_t stack{}, start{}, returnPc{}, arena{};
    PalHudWidget widget{};
};
inline thread_local Receipt pending;

inline void radarGeometry(uint8_t* ram) {
    if (pending.memory == ram && pending.widget == PalHudWidget::Radar)
        pending.start = read<uint32_t>(ram + drawList);
}

inline void begin(uint8_t* ram, uint32_t object, uint32_t sp, uint32_t returnPc, PalHudWidget widget) {
    pending = {};
    if (!wideGamePicture() || object != hud) return;
    // The same message painters are used by other screens. The field's
    // dispatcher calls the message manager at 0x141950, which saved its RA at sp+8.
    if (widget == PalHudWidget::Dialogue && ((sp & 7) || sp > memorySize - 16 ||
        read<uint32_t>(ram + sp + 8) != 0x141958)) return;
    // The radar routine first submits separately projected world markers.
    // Its actual screen-space allocation is identified after those calls.
    pending = {ram, sp, widget == PalHudWidget::Radar ? 0u : read<uint32_t>(ram + drawList),
        returnPc, read<uint32_t>(ram + drawList - 4), widget};
}

inline void finish(uint8_t* ram, uint32_t sp, uint32_t returnPc) {
    const auto receipt = pending;
    if (receipt.memory != ram || receipt.stack != sp || receipt.returnPc != returnPc) return;
    pending = {};
    const uint32_t end = read<uint32_t>(ram + drawList);
    if (!wideGamePicture() || ((receipt.start | end) & 15) || !receipt.arena || receipt.start < receipt.arena ||
        read<uint32_t>(ram + drawList - 4) != receipt.arena ||
        end > memorySize || end <= receipt.start || end - receipt.start > maxWidgetBytes) return;
    // The owner reserves the last DMA tag for the next list. Its outgoing
    // reference is written by that future owner, after this return.
    const auto bytes = end - receipt.start - 16;
    auto* packet = ram + receipt.start;
    if (const unsigned vertices = correctList(packet, bytes, receipt.widget)) {
        static std::atomic_flag reported[5]{};
        const auto index = static_cast<unsigned>(receipt.widget);
        if (!reported[index].test_and_set(std::memory_order_relaxed)) {
            constexpr const char* names[]{"radar","vitality","weapon","counter","dialogue"};
            std::fprintf(stderr, "[pal-hud] %s vertices=%u packet=%x..%x return=%x\n",
                names[index], vertices, receipt.start, end, returnPc);
        }
    }
}

// The letter renderer is shared by menus. Identify the guest producer at its
// two original vertex stores so glyph advances and line wrapping stay in PAL units.
inline std::optional<PalHudWidget> glyphOwner(const uint8_t* ram, uint32_t sp) {
    if (!wideGamePicture() || sp > memorySize - 0x50 || (sp & 7)) return {};
    const auto word = [=](uint32_t offset) { return read<uint32_t>(ram + sp + offset); };
    if (word(0x48) == 0x261090) {
        // The panel sets channel 5 on the field's message bank. Its letters
        // are drawn in a later pass from bank + 4 + 5 * 0xec, held in saved s0.
        if (sp <= memorySize - 0x118 && word(0) == 0x483d70 + 4 + 5 * 0xec &&
            word(0x98) == 0x260d68 && word(0xc0) == 0x262460 && word(0xf0) == 0x25cb74 &&
            word(0x100) == 0x1a1b44 && word(0x110) == 0x141370) {
            static std::atomic_flag reported{};
            if (!reported.test_and_set(std::memory_order_relaxed))
                std::fputs("[pal-hud] dialogue glyph channel=5 return=261090\n", stderr);
            return PalHudWidget::Dialogue;
        }
        return {};
    }
    if (sp > memorySize - 0x438 || word(0x48) != 0x2a6c7c ||
        (word(0xb8) != 0x2bfd28 && word(0xb8) != 0x2bfd70) ||
        word(0x1b8) != 0x2c0278 || word(0x430) != 0x141820) return {};
    switch (word(0x390)) {
    case 0x2b8c90: case 0x2b8cd8: case 0x2b8d18: case 0x2b8d60: case 0x2b8da4:
    case 0x2b8de8: case 0x2b8e30: case 0x2b8e74: case 0x2b8ebc: case 0x2b8f00:
        return PalHudWidget::Caption;
    default:
        return {};
    }
}

inline uint64_t glyphVertex(uint64_t xyz, PalHudWidget owner) {
    return (xyz & ~uint64_t(0xffff)) | horizontal(static_cast<uint16_t>(xyz), owner);
}
} // namespace palHud
} // namespace drakengard
