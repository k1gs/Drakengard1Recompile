#include "pal_field_hud.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <vector>

using namespace drakengard;
namespace h = drakengard::palHud;

namespace {
void check(bool condition, const char* claim) {
    if (!condition) { std::cerr << claim << '\n'; std::exit(1); }
}
template<class T> void put(uint8_t* at, T value) { std::memcpy(at, &value, sizeof(value)); }
uint64_t xyz(int x, int y, unsigned z) {
    return uint64_t(uint16_t(h::left + x * 16)) | (uint64_t(uint16_t(h::top + y * 16)) << 16) |
        (uint64_t(z) << 32) | (uint64_t(0x72) << 56);
}

// A DMA CNT/DIRECT payload with its own GIFtag. Colour and UV deliberately
// contain values resembling coordinates. Only the two XYZF2 slots may change.
auto sprite(int x0 = 12, int y0 = 9, int x1 = 34, int y1 = 25, unsigned z = 65535) {
    std::array<uint8_t, 80> packet{};
    put(packet.data(), uint32_t(0x10000004));
    put(packet.data() + 12, uint32_t(0x50000004));
    put(packet.data() + 16, (uint64_t(3) << 60) | (uint64_t(1) << 58) | 2u);
    put(packet.data() + 24, uint64_t(0x431));
    for (size_t i = 32; i < packet.size(); i += 8) put(packet.data() + i, xyz(91,92,65535));
    put(packet.data() + 48, xyz(x0, y0, z));
    put(packet.data() + 72, xyz(x1, y1, z));
    return packet;
}
void projections() {
    for (auto widget : {PalHudWidget::Vitality, PalHudWidget::Radar}) {
        auto input = sprite(500,35,620,125);
        auto expected = input;
        const int first = widget == PalHudWidget::Radar ? 535 : 375;
        put(expected.data() + 48, xyz(first,35,65535));
        put(expected.data() + 72, xyz(first + 90,125,65535));
        check(h::correctList(input.data(), input.size(), widget) == 2 && input == expected, "XYZF2 and edge anchors");
    }
    for (auto input : {sprite(0,0,64,480), sprite(0,220,640,260), sprite(5,5,20,20,47)}) {
        const auto before = input;
        check(!h::correctList(input.data(), input.size(), PalHudWidget::Radar) && input == before,
            "background strip, full width and depth");
    }
    auto image = sprite();
    put(image.data() + 16, (uint64_t(2) << 58) | 3u);
    const auto before = image;
    check(!h::correctList(image.data(), image.size(), PalHudWidget::Weapon) && image == before, "IMAGE data");
    const auto prefix = sprite();
    std::vector<uint8_t> nested(prefix.begin(), prefix.end());
    nested.insert(nested.end(), image.begin(), image.end());
    put(nested.data() + prefix.size() + 16, (uint64_t(1) << 60) | 0x7fffu);
    const auto malformed = nested;
    check(!h::correctList(nested.data(), nested.size(), PalHudWidget::Weapon) && nested == malformed,
        "a truncated nested GIF rejects the complete widget");
}

void dialogue() {
    struct Rect { int x, y, endX, endY, wideX4, wideEndX4; };
    for (const Rect rect : {Rect{0,0,160,228,0,480}, Rect{160,0,640,136,480,2560},
                            Rect{0,0,128,104,0,384}, Rect{14,10,78,78,42,234}}) {
        auto packet = sprite(rect.x, rect.y, rect.endX, rect.endY);
        auto expected = packet;
        put(expected.data() + 48, uint16_t(h::left + rect.wideX4 * 4));
        put(expected.data() + 72, uint16_t(h::left + rect.wideEndX4 * 4));
        check(h::correctList(packet.data(), packet.size(), PalHudWidget::Dialogue) == 2 && packet == expected,
            "paper seam, right edge, ornament and portrait preserve all non-X bytes");
    }
    for (auto packet : {sprite(0,0,640,480), sprite(128,16,152,40,0xffffff)}) {
        const auto original = packet;
        check(!h::correctList(packet.data(), packet.size(), PalHudWidget::Dialogue) && packet == original,
            "solid backdrop and letters submitted by the separate deferred pass");
    }
}

void producer() {
    std::vector<uint8_t> ram(h::drawList + 4);
    const auto original = sprite();
    constexpr uint32_t base = 0x1000, sp = 0x800;
    std::copy(original.begin(), original.end(), ram.begin() + base);
    put(ram.data() + h::drawList - 4, base);
    put(ram.data() + h::drawList, base);
    verifiedWideGamePicture = false;
    h::begin(ram.data(), h::hud, sp, 73, PalHudWidget::Vitality);
    verifiedWideGamePicture = true;
    h::begin(ram.data(), h::hud, sp, 73, PalHudWidget::Vitality);
    put(ram.data() + h::drawList, base + uint32_t(original.size()) + 16);
    h::finish(ram.data(), sp + 16, 73);
    check(std::equal(original.begin(), original.end(), ram.begin() + base), "unrelated return");
    h::finish(ram.data(), sp, 73);
    check(h::read<uint16_t>(ram.data() + base + 48) == h::left + 9 * 16, "producer cursor and reserved tag");
    const auto once = ram;
    h::finish(ram.data(), sp, 73);
    check(once == ram, "re-entry");
    // A malformed tail prevents a valid prefix from being changed.
    std::copy(original.begin(), original.end(), ram.begin() + base);
    put(ram.data() + base + original.size(), uint32_t(0x1000ffff));
    put(ram.data() + h::drawList, base);
    h::begin(ram.data(), h::hud, sp, 73, PalHudWidget::Vitality);
    put(ram.data() + h::drawList, base + uint32_t(original.size()) + 32);
    h::finish(ram.data(), sp, 73);
    check(std::equal(original.begin(), original.end(), ram.begin() + base), "malformed tail");
    put(ram.data() + h::drawList, base);
    h::begin(ram.data(), h::hud, sp, 0x19b7ec, PalHudWidget::Dialogue);
    check(!h::pending.memory, "message painter called from another screen");
    put(ram.data() + sp + 8, 0x141958u);
    h::begin(ram.data(), h::hud, sp, 0x19b7ec, PalHudWidget::Dialogue);
    check(h::pending.memory == ram.data(), "field message painter");
    h::begin(ram.data(), h::hud + 4, sp, 0x19b7ec, PalHudWidget::Dialogue);
    check(!h::pending.memory, "foreign message object");
}

void caption() {
    std::array<uint8_t, 0x500> stack{};
    put(stack.data() + 0x48, 0x2a6c7cu); put(stack.data() + 0xb8, 0x2bfd28u);
    put(stack.data() + 0x1b8, 0x2c0278u); put(stack.data() + 0x390, 0x2b8c90u);
    put(stack.data() + 0x430, 0x141820u);
    check(h::glyphOwner(stack.data(), 0) == PalHudWidget::Caption, "field caption owner");
    check(h::glyphVertex(xyz(280,301,77), PalHudWidget::Caption) == xyz(290,301,77), "glyph centre, Z and fog");
    put(stack.data() + 0x390, 0x1234u);
    check(!h::glyphOwner(stack.data(), 0) && !h::glyphOwner(stack.data(), h::memorySize - 8),
        "menu, foreign caller and stack bounds");
    put(stack.data(), 0x484210u); put(stack.data() + 0x48, 0x261090u);
    put(stack.data() + 0x98, 0x260d68u); put(stack.data() + 0xc0, 0x262460u);
    put(stack.data() + 0xf0, 0x25cb74u); put(stack.data() + 0x100, 0x1a1b44u);
    put(stack.data() + 0x110, 0x141370u);
    check(h::glyphOwner(stack.data(), 0) == PalHudWidget::Dialogue, "field message channel and dispatch");
    check(h::glyphVertex(xyz(128,16,0xffffff), PalHudWidget::Dialogue) == xyz(96,16,0xffffff) &&
        h::glyphVertex(xyz(152,40,0xffffff), PalHudWidget::Dialogue) == xyz(114,40,0xffffff),
        "message position, glyph width and depth");
    put(stack.data(), 0x484210u - 0xec);
    check(!h::glyphOwner(stack.data(), 0), "unrelated channel in same text pass");
    put(stack.data(), 0x484210u); put(stack.data() + 0x110, 0u);
    check(!h::glyphOwner(stack.data(), 0), "same message bank outside field");
}
}

int main() {
    projections();
    dialogue();
    producer();
    caption();
}
