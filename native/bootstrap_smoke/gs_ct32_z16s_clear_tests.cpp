#include "gs_ct32_z16s_clear.h"
#include <iostream>
#include <vector>

int main() {
    GSMem::InitLookupTables();
    GSPrimitiveBatch batch{};
    batch.vertexCount = 2;
    batch.state.prim.type = GS_PRIM_SPRITE;
    auto& ctx = batch.state.context;
    ctx.frame = {40, 2, GS_PSM_CT32, 0};
    ctx.zbuf = {60, GS_PSM_Z16S, false};
    ctx.test = 3u << 16;
    ctx.scissor = {0, 127, 64, 159};
    constexpr uint32_t color = 0xc9157b23, depth = 0x914f8c62;
    // Both sentinels and untouched half-pages retain their initial contents.
    std::vector<uint8_t> result(GSMem::MEMORY_SIZE + 2);
    for (size_t i = 0; i < result.size(); ++i) result[i] = uint8_t(i * 37 + (i >> 8));
    auto expected = result;
    auto draw = [&] { return drakengard::drawGsCt32Z16sClear(batch, 0, 64, 127, 159,
                                                            color, depth, result.data() + 1); };
    for (unsigned y = 64; y <= 159; ++y) {
        for (unsigned x = 0; x <= 127; ++x) {
            GSMem::WriteCT32(expected.data() + 1, ctx.frame.fbp * 32, ctx.frame.fbw, x, y, color);
            GSMem::WriteZ16S(expected.data() + 1, ctx.zbuf.zbp * 32, ctx.frame.fbw, x, y, depth);
        }
    }
    if (!draw() || result != expected) {
        std::cerr << "Full pages or the trailing Z16S half-page differ from scalar GS writes\n";
        return 1;
    }
    // Depth pages 44..47 would overlap color pages 44..49 for these bounds.
    ctx.zbuf.zbp = 42;
    if (draw()) return 1;
    ctx.zbuf.zbp = 509;
    if (draw()) return 1;
    ctx.zbuf.zbp = 60;
    ctx.test |= 1u << 14;
    if (draw() || result != expected) {
        std::cerr << "An unsupported clear admitted work or modified VRAM\n";
        return 1;
    }
    return 0;
}
