#include "gs_p8_page_sprite.h"
#include <iostream>
#include <stdexcept>

using namespace drakengard;

static void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

static GSPrimitiveBatch sprite() {
    GSPrimitiveBatch batch{};
    batch.vertexCount = 2;
    auto& s = batch.state;
    s.prim.type = GS_PRIM_SPRITE;
    s.prim.tme = s.prim.fst = s.prim.abe = s.linearFilter = true;
    s.textureWidth = s.textureHeight = 64;
    auto& c = s.context;
    c.tex0.psm = GS_PSM_T8; c.tex0.tbw = 2; c.tex0.tbp0 = 2048; c.tex0.tcc = 1;
    c.frame = {4, 4, GS_PSM_CT32, 0}; c.alpha = 0x41;
    c.zbuf = {0, GS_PSM_Z16S, true};
    c.scissor = {0, 255, 0, 255}; c.test = 3u << 16;
    batch.vertices[1].x = batch.vertices[1].y = 256;
    return batch;
}

static uint16_t referenceUv(GsSpriteSpan span, int point, uint16_t u0, uint16_t u1) {
    const float t = (float(point - span.origin) + 0.5f) / float(span.length);
    const float texel = float(u0 >> 4) + (float(u1 >> 4) - float(u0 >> 4)) * t;
    return uint16_t(std::clamp(int(texel * 16.0f + 0.5f), 0, 65535));
}

int main() try {
    uint32_t seed = 12345;
    const auto random = [&] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    std::vector<uint8_t> memory(GSMem::MEMORY_SIZE);
    for (auto& b : memory) b = uint8_t(random());
    GsFastClut lut{}; lut.valid = true;
    for (auto& entry : lut.entries) entry = random();
    auto batch = sprite();
    GSMem::TexturePageCache cached, ref;
    size_t samples = 0;
    const GsSpriteSpan full{0,256,0,255};
    const uint32_t pageBase = batch.state.context.tex0.tbp0 * 256;
    auto compare = [&](GsSpriteSpan columns, GsSpriteSpan rows) {
        int expectedX=columns.first, expectedY=rows.first;
        const bool used = drawGsP8PageSprite(batch, columns, rows, lut, memory.data(), cached,
            [&](int x, int y, uint32_t rgba) {
                require(x == expectedX && y == expectedY, "Raster order changed");
                const auto& a = batch.vertices[0]; const auto& b = batch.vertices[1];
                const auto u = referenceUv(columns, x, a.u, b.u), v = referenceUv(rows, y, a.v, b.v);
                const auto expected = sampleIndexedFast(ref, memory.data(), batch.state, lut, 0, 0, 1, u, v);
                require(expected == rgba, "Indexed texture sample differs");
                if (++expectedX > columns.last) { expectedX=columns.first; ++expectedY; }
                ++samples;
            });
        require(used && expectedY == rows.last+1, "Expected a complete page sprite");
        require(std::memcmp(cached.Resolve(memory.data(),pageBase), ref.Resolve(memory.data(),pageBase),
                            GSMem::TexturePageCache::kPageSize) == 0, "Cached page bytes differ");
    };
    for(const auto uv : {std::array<uint16_t,4>{554,445,1578,1469}, {43,798,2091,2846}, {780,308,4876,4404},
                         {16383,65535,0,0}, {0,0,7,7}, {65534,65533,65535,65535}}) {
        batch.vertices[0].u=uv[0]; batch.vertices[0].v=uv[1]; batch.vertices[1].u=uv[2]; batch.vertices[1].v=uv[3];
        compare(full,full);
        // The source changes while the GS page is stale. Both paths must keep its old bytes.
        for(unsigned i=0; i<GSMem::TexturePageCache::kPageSize; ++i) memory[pageBase+i] ^= 0xa5;
        compare({-23,301,5,161},{-10,277,33,122});
        cached.Invalidate(); ref.Invalidate();
        compare({0,256,96,255},{0,256,0,180});
        for(auto& v : lut.entries) v ^= 0x7715ac01u;
    }
    const auto rejects = [&](const GSPrimitiveBatch& b) {
        require(!drawGsP8PageSprite(b, full, full, lut, memory.data(), cached,
                                    [](int,int,uint32_t){throw std::runtime_error("Ineligible sprite wrote pixels");}),
                "Unexpected eligible state");
    };
    for (unsigned mode : {1u,2u,3u,12u}) { auto b=batch; b.state.context.clamp=mode; rejects(b); }
    { auto b=batch; b.state.context.frame.fbp=b.state.context.tex0.tbp0 / 32; rejects(b); }
    { auto b=batch; b.state.context.zbuf={64,GS_PSM_Z16S,false}; rejects(b); }
    { auto b=batch; b.state.context.frame.psm=GS_PSM_Z16S; rejects(b); }
    { auto b=batch; b.state.context.test|=1; rejects(b); }
    { auto b=batch; b.state.context.frame.fbmsk=0xff; rejects(b); }
    { auto b=batch; b.state.context.fba=1; rejects(b); }
    { auto b=batch; b.state.context.alpha=0x44; rejects(b); }
    { auto b=batch; b.state.pabe=1; rejects(b); }
    { auto b=batch; b.state.prim.fge=1; rejects(b); }
    { auto b=batch; b.state.scanmsk=2; rejects(b); }
    { auto b=batch; ++b.state.context.tex0.tbp0; rejects(b); }
    { auto b=batch; b.state.textureWidth=128; rejects(b); }
    { auto b=batch; b.state.prim.fst=0; rejects(b); }
    { auto b=batch; b.state.linearFilter=false; rejects(b); }
    { auto b=batch; b.state.context.tex0.psm=GS_PSM_T4; rejects(b); }
    std::cout << "Colored exact samples=" << samples << " region, wrap, alias and cache guards passed\n";
} catch(const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
