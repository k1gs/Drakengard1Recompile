#include "gs_p4_fog_rows.h"
#include <iostream>
#include <stdexcept>

namespace {
void require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

GSDrawState texture(unsigned page) {
    GSDrawState state{};
    state.prim.tme = state.prim.fge = state.prim.abe = state.linearFilter = true;
    state.textureWidth = state.textureHeight = 256;
    state.context.test = 0x53001;
    state.context.tex0.psm = GS_PSM_T4;
    state.context.tex0.tbw = 4;
    state.context.tex0.tbp0 = page * GSMem::BLOCKS_PER_PAGE;
    return state;
}

void pagesAndEviction(unsigned first) {
    const auto state = texture(first);
    std::vector<uint8_t> vram(GSMem::MEMORY_SIZE);
    const auto& tex = state.context.tex0;
    for (unsigned y = 0; y < state.textureHeight; ++y) {
        for (unsigned x = 0; x < state.textureWidth; ++x) {
            const auto nibble = GSPSMT4::addrPSMT4(tex.tbp0, tex.tbw, x, y);
            uint32_t address{}, shift{};
            drakengard::fastAddressByteP4(tex.tbp0, tex.tbw, x, y, address, shift);
            require(address == (nibble / 2) % GSMem::MEMORY_SIZE && shift == (nibble % 2) * 4,
                    "Texture reader differs from the original PSMT4 physical byte or nibble");
            GSMem::WriteP4(vram.data(), tex.tbp0, tex.tbw, x, y, 15);
        }
    }
    constexpr auto pages = drakengard::kGsFastPageCount;
    constexpr auto size = GSMem::TexturePageCache::kPageSize;
    for (unsigned page = 0; page < pages; ++page) {
        const bool covered = (page + pages - first) % pages < 4;
        const uint8_t expected = covered ? 0xff : 0;
        const auto start = vram.begin() + page * size;
        require(std::all_of(start, start + size, [=](uint8_t byte) { return byte == expected; }),
                "The original PSMT4 swizzle must cover exactly the four tested pages");
    }

    for (unsigned i = 0; i < 5; ++i) {
        GSMem::TexturePageCache reader;
        const auto address = ((first + i) % pages) * size + size - 1;
        const auto old = vram[address];
        require(*reader.Resolve(vram.data(), uint32_t(address)) == old, "Could not prime the serial reader");
        require(drakengard::gsP4FogPagesMatch(state, reader, vram.data()), "Unchanged page was rejected");
        vram[address] ^= 0x80;
        require(drakengard::gsP4FogPagesMatch(state, reader, vram.data()) == (i == 4),
                "A stale byte must block direct rows only inside this texture");
        require(*reader.Resolve(vram.data(), uint32_t(address)) == old, "Validation evicted the original resident page");
        reader.Invalidate();
        require(drakengard::gsP4FogPagesMatch(state, reader, vram.data()), "Cache invalidation did not expose backing");
        require(*reader.Resolve(vram.data(), uint32_t(address)) == vram[address], "Serial read after invalidation differs");
    }
}

void unsupportedStates() {
    const auto original = texture(9);
    std::vector<uint8_t> vram(GSMem::MEMORY_SIZE);
    GSMem::TexturePageCache reader;
    const auto rejects = [&](auto change) {
        auto state = original;
        change(state);
        require(!drakengard::gsP4FogPagesMatch(state, reader, vram.data()), "A different sampling state was accepted");
    };
    rejects([](auto& s) { s.prim.tme = false; });
    rejects([](auto& s) { s.prim.fst = true; });
    rejects([](auto& s) { s.linearFilter = false; });
    rejects([](auto& s) { s.context.tex0.psm = GS_PSM_T8; });
    rejects([](auto& s) { s.context.test = 0x53000; });
    rejects([](auto& s) { s.context.clamp = 4; });
    rejects([](auto& s) { s.textureWidth = 128; });
    rejects([](auto& s) { s.textureHeight = 128; });
    rejects([](auto& s) { s.context.tex0.tbw = 5; });
    rejects([](auto& s) { ++s.context.tex0.tbp0; });
}
}

int main() try {
    GSMem::InitLookupTables();
    pagesAndEviction(9);
    pagesAndEviction(drakengard::kGsFastPageCount - 1);
    unsupportedStates();
    std::cout << "PSMT4 fog row cache gates, page wrap and serial visibility passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
