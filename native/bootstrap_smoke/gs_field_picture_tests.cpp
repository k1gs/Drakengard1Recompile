#include "gs_field_picture.h"
#include <stdexcept>

namespace {
void check(bool value) { if (!value) throw std::runtime_error("Incorrect GS field-picture provenance"); }

GSPrimitiveBatch world() {
    GSPrimitiveBatch b{};
    auto& c = b.state.context;
    b.vertexCount = 3; c.frame = {80,10,GS_PSM_CT32,0}; c.scissor = {0,639,0,479};
    c.test = 0x50000; b.state.prim.type = GS_PRIM_TRIANGLE; b.state.prim.tme = true;
    b.vertices[0].x=20; b.vertices[0].y=10; b.vertices[0].q=0.5f; b.vertices[0].z=64;
    b.vertices[1].x=80; b.vertices[1].y=25; b.vertices[1].q=0.25f; b.vertices[1].z=32;
    b.vertices[2].x=10; b.vertices[2].y=50; b.vertices[2].q=0.125f; b.vertices[2].z=16;
    return b;
}

GSPrimitiveBatch strip(unsigned index) {
    GSPrimitiveBatch b{}; auto& c=b.state.context; auto& p=b.state.prim;
    b.vertexCount=2; c.frame={0,10,GS_PSM_CT32,0}; c.scissor={0,639,0,255};
    c.tex0.tbp0=80*32; c.tex0.tbw=10; c.tex0.tw=10; c.tex0.th=10; c.tex0.tfx=1; c.tex1=0x60; c.test=0x30000;
    p.type=GS_PRIM_SPRITE; p.tme=true; p.fst=true; p.abe=index>=10;
    c.alpha=p.abe ? 0x4000000064ull : 0x44ull;
    const int x=64*(index%10);
    auto& a=b.vertices[0]; auto& z=b.vertices[1];
    a.x=float(x); z.x=float(x+64); a.y=p.abe?0.5f:0.0f; z.y=a.y+256;
    a.u=uint16_t(x*16+8); z.u=uint16_t((x+64)*16+8); a.v=8; z.v=7688;
    return b;
}

void resolve(drakengard::GsFieldPicture& picture) {
    for (unsigned i=0;i<20;++i) picture.draw(strip(i),false);
}

void aspectBetweenStrips() {
    drakengard::GsFieldPicture picture;
    picture.draw(world(),true);
    for (unsigned i=0;i<20;++i) {
        picture.draw(strip(i),false);
        check(picture.hasWideScanout() == (i==19));
    }
    picture.draw(world(),true);
    for (unsigned i=0;i<20;++i) {
        picture.draw(strip(i),false);
        check(picture.hasWideScanout()); // A VBlank can occur after any strip.
    }

    picture.draw(world(),true);
    picture.draw(strip(0),false);
    auto replacedSource=world();
    replacedSource.vertexCount=2;
    replacedSource.state.prim.type=GS_PRIM_SPRITE;
    replacedSource.vertices[0].x=0; replacedSource.vertices[0].y=0;
    replacedSource.vertices[1].x=640; replacedSource.vertices[1].y=480;
    picture.draw(replacedSource,false);
    check(picture.hasWideScanout());
    picture.draw(strip(1),false); // The source now belongs to a different picture.
    check(!picture.hasWideScanout());

    picture.draw(world(),true); resolve(picture);
    picture.draw(world(),true); picture.draw(strip(0),false);
    auto other=strip(1);
    other.state.context.tex0.tbp0=400*32;
    picture.draw(other,false);
    check(!picture.hasWideScanout());
}

void resolvedFieldScanout() {
    GSPresentationRequest request{};
    request.smode2=3;
    GSFrameReg display{0,10,GS_PSM_CT32,0};
    auto keep=[&](uint32_t x=0, uint32_t y=0, uint32_t w=640, uint32_t h=511, bool single=true, bool wide=true) {
        return drakengard::keepResolvedPalField(request,display,x,y,w,h,single,wide);
    };
    check(keep());
    check(!keep(1) && !keep(0,1) && !keep(0,0,639) && !keep(0,0,640,512));
    check(!keep(0,0,640,511,false) && !keep(0,0,640,511,true,false));
    request.hasPreferredSource=true; check(!keep()); request.hasPreferredSource=false;
    request.smode2=1; check(!keep()); request.smode2=3;
    display.fbp=80; check(!keep()); display.fbp=0;
    display.fbw=9; check(!keep()); display.fbw=10;
    display.psm=GS_PSM_CT24; check(!keep());
}

void transferGeometry() {
    using namespace drakengard;
    GSTransferCommand c{}; c.direction=0; c.bitbltbuf.dpsm=GS_PSM_T8;
    c.bitbltbuf.dbp=12288; c.bitbltbuf.dbw=16; c.trxreg={1024,320};
    check(gsFieldTransferHits(c,0,1024*320)==0); // PAL packet: pages 384..423.
    GsFieldPicture picture;
    picture.draw(world(),true);
    for (unsigned i=0;i<7;++i) picture.draw(strip(i),false);
    picture.beginTransfer(c); picture.upload(1024*320);
    for (const unsigned base : {16375u,16376u}) {
        c.bitbltbuf.dpsm=GS_PSM_CT32; c.bitbltbuf.dbp=base; c.bitbltbuf.dbw=1; c.trxreg={8,2};
        check(gsFieldTransferHits(c,0,16)==0); // A single block of page 511.
        picture.beginTransfer(c); picture.upload(64);
    }
    for (unsigned i=7;i<20;++i) picture.draw(strip(i),false);
    check(picture.hasWideScanout());

    // One nonaligned base in page 511; the first 8 texels stay there, then
    // the adjacent swizzled block wraps into the displayed page 0.
    c.bitbltbuf.dbp=16383; c.trxreg={16,1};
    check(gsFieldTransferHits(c,0,8)==0 && gsFieldTransferHits(c,8,8)==FieldDisplayHit);
    picture.beginTransfer(c); picture.upload(32); check(picture.hasWideScanout());
    picture.upload(32); check(!picture.hasWideScanout());
    c.direction=2; c.bitbltbuf.dbp=79*32+31; picture.draw(world(),true);
    check(gsFieldTransferHits(c,0,16)==(FieldDisplayHit|FieldSourceHit));
    picture.beginTransfer(c); resolve(picture); check(!picture.hasWideScanout());

    // Use the original GS read swizzles as a byte-address oracle, including
    // all indexed high lanes and the alternate depth and halfword layouts.
    GSMem::InitLookupTables();
    std::vector<uint8_t> vram(GSMem::MEMORY_SIZE,0x33);
    std::fill_n(vram.begin(),80*GSMem::GS_PAGE_SIZE,0x11);
    std::fill_n(vram.begin()+80*GSMem::GS_PAGE_SIZE,150*GSMem::GS_PAGE_SIZE,0x22);
    using Read = decltype(&GSMem::ReadCT32);
    struct Format { uint8_t psm; Read read; };
    const Format formats[]={{GS_PSM_CT32,GSMem::ReadCT32},{GS_PSM_CT24,GSMem::ReadCT24},
        {GS_PSM_CT16,GSMem::ReadCT16},{GS_PSM_CT16S,GSMem::ReadCT16S},{GS_PSM_Z32,GSMem::ReadZ32},
        {GS_PSM_Z24,GSMem::ReadZ24},{GS_PSM_Z16,GSMem::ReadZ16},{GS_PSM_Z16S,GSMem::ReadZ16S},
        {GS_PSM_T8,GSMem::ReadP8},{GS_PSM_T4,GSMem::ReadP4},{GS_PSM_T8H,GSMem::ReadP8H},
        {GS_PSM_T4HL,GSMem::ReadP4HL},{GS_PSM_T4HH,GSMem::ReadP4HH}};
    c.direction=0; c.trxreg={263,131};
    for (const auto& [psm,read] : formats) {
        c.bitbltbuf.dpsm=psm;
        for (const unsigned base : {79*32+17u,229*32+31u,511*32+23u}) {
            c.bitbltbuf.dbp=base;
            for (const unsigned bw : {1u,3u,16u}) {
                c.bitbltbuf.dbw=uint8_t(bw);
                for (uint32_t first=0;first<263*131;first+=241) {
                    unsigned expected=0;
                    const uint32_t count=std::min(109u,263*131-first);
                    for (uint32_t i=first;i<first+count;++i) {
                        const auto marker=read(vram.data(),base,bw,i%263,i/263)&15u;
                        check(marker>=1 && marker<=3);
                        if (marker!=3) expected|=marker;
                    }
                    check(gsFieldTransferHits(c,first,count)==expected);
                }
            }
        }
    }
}
}

int main() {
    using drakengard::GsFieldPicture;
    resolvedFieldScanout();
    aspectBetweenStrips();
    transferGeometry();
    GsFieldPicture picture;
    picture.draw(world(),false); resolve(picture); check(!picture.hasWideScanout());
    auto flat=world(); for (auto& v:flat.vertices) v.q=1;
    picture.draw(flat,true); resolve(picture); check(!picture.hasWideScanout());
    auto offscreen=world(); for (auto& v:offscreen.vertices) v.x+=640;
    picture.draw(offscreen,true); resolve(picture); check(!picture.hasWideScanout());
    for (const auto test : {0x50001u, 0x52001u}) {
        auto invisible=world(); invisible.state.context.test=test;
        picture.draw(invisible,true); resolve(picture); check(!picture.hasWideScanout());
    }

    for (unsigned invalid=0;invalid<3;++invalid) {
        picture.draw(world(),true);
        for (unsigned i=0;i<20;++i) {
            auto b=strip(i);
            if (i==2) {
                auto& c=b.state.context;
                if (invalid==0) { c.tex0.tw=0; c.tex0.th=0; }
                if (invalid==1) c.clamp=10; // REGION_CLAMP to a single texel.
                if (invalid==2) c.tex1=0xa0; // Mip selection can change the source.
            }
            picture.draw(b,false);
        }
        check(!picture.hasWideScanout());
    }

    picture.draw(world(),true);
    for (unsigned i=0;i<19;++i) picture.draw(strip(i),false);
    check(!picture.hasWideScanout()); picture.draw(strip(19),false); check(picture.hasWideScanout());
    const auto buffered=picture;
    // A new world pass can already replace page 80 while page 0 still shows
    // the last completed field, even if its next camera is not corrected.
    picture.draw(world(),false); check(picture.hasWideScanout());
    resolve(picture); check(!picture.hasWideScanout()); check(buffered.hasWideScanout());

    picture.draw(world(),true);
    for (unsigned i=0;i<20;++i) if (i!=5) picture.draw(strip(i),false);
    check(!picture.hasWideScanout());
    picture.draw(world(),true); resolve(picture); check(picture.hasWideScanout());
    GSTransferCommand transfer{}; transfer.direction=0; transfer.trxreg={8,2};
    transfer.bitbltbuf.dbp=448*32; transfer.bitbltbuf.dbw=1;
    picture.transfer(transfer); check(picture.hasWideScanout());
    transfer.bitbltbuf.dbp=0; picture.transfer(transfer); check(!picture.hasWideScanout());
    picture.draw(world(),true); resolve(picture); check(picture.hasWideScanout());
    picture.clear(); check(!picture.hasWideScanout());
}
