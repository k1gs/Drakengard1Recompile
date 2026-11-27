#include "gs_cpu_fastpath.h"
#include <iostream>
#include <stdexcept>

int main() try {
    using namespace drakengard;
    constexpr unsigned pageSize = GSMem::TexturePageCache::kPageSize;
    std::vector<uint8_t> vram(GSMem::MEMORY_SIZE);
    GSDrawState state{};
    state.prim.tme = state.prim.fst = state.linearFilter = true;
    state.textureWidth = 256;
    state.textureHeight = 128;
    state.context.tex0.psm = GS_PSM_T8;
    state.context.tex0.tbw = 4;
    GsFastClut clut{};
    clut.valid = true;
    for (unsigned index = 0; index < 256; ++index)
        clut.entries[index] = 0xff000000u | (index * 0x010101u);

    const auto address = [](unsigned x, unsigned y) { return fastAddressByteP8(0, 4, x, y); };
    const auto center = [](unsigned x) { return static_cast<uint16_t>(x * 16 + 8); };
    GSMem::TexturePageCache reference, cache;
    GsGouraudUvP8Sampler sampler(cache, vram.data(), state, clut);
    const auto check = [&](auto& actual, uint16_t u, uint16_t v, unsigned expectedIndex) {
        const auto expected = sampleIndexedFastImpl<false>(reference, vram.data(), state, clut, 0, 0, 1, u, v);
        if (expected != clut.entries[expectedIndex] || actual.sample(u, v) != expected)
            throw std::runtime_error("Serial GS sample differs from the expected resident page");
    };

    // The zero-weight right column still visits B. Its return to A reads the new bottom texel.
    const auto upper = address(127, 19), lower = address(127, 20);
    if (upper / pageSize != lower / pageSize || upper / pageSize == address(128, 19) / pageSize ||
        address(128, 19) / pageSize != address(128, 20) / pageSize)
        throw std::runtime_error("Expected ordered page reads A/B/A/B at the horizontal boundary");
    vram[upper] = 12;
    vram[lower] = 32;
    reference.Resolve(vram.data(), upper);
    cache.Resolve(vram.data(), upper);
    vram[upper] = 100;
    vram[lower] = 92;
    check(sampler, center(127), center(19) + 8, 52);
    vram[upper] = 140;
    vram[lower] = 108;
    check(sampler, center(127), center(19) + 8, 124);

    // Zero vertical weight still loads B. A later write to B stays stale until TEXFLUSH.
    const auto top = address(22, 63), bottom = address(22, 64);
    if (top / pageSize != address(23, 63) / pageSize || top / pageSize == bottom / pageSize ||
        bottom / pageSize != address(23, 64) / pageSize)
        throw std::runtime_error("Expected ordered page reads A/A/B/B at the vertical boundary");
    vram[top] = 16;
    vram[bottom] = 42;
    check(sampler, center(22), center(63), 16);
    vram[bottom] = 181;
    check(sampler, center(22), center(64), 42);
    check(sampler, center(22), center(64), 42);
    vram[address(23, 64)] = 100;
    check(sampler, center(22) + 8, center(64), 21);
    reference.Invalidate();
    cache.Invalidate();
    GsGouraudUvP8Sampler nextDraw(cache, vram.data(), state, clut);
    check(nextDraw, center(22), center(64), 181);
    std::cout << "Serial PSMT8 repeated UV, page order, alias writes and TEXFLUSH passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
