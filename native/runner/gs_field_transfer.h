#pragma once

#include "gs_cpu_fastpath.h"

namespace drakengard {

// CT32 display occupies pages 0..79. The field source occupies 80..229.
enum GsFieldPageHit : unsigned { FieldDisplayHit = 1, FieldSourceHit = 2 };

template<GSMem::PixelStorageMode Format, class BlockTable>
inline unsigned gsFieldTransferPart(const GSTransferCommand& command, uint32_t first, uint32_t count,
                                    const BlockTable& table, unsigned blockXor = 0) {
    using Traits = GSMem::PixelStorageTraits<Format>;
    constexpr auto blockSize = Traits::ColumnExtent();
    const auto& dst = command.bitbltbuf;
    const uint32_t bw = std::max<uint32_t>(dst.dbw, 1u);
    const uint32_t rowWidth = command.trxreg.rrw;
    unsigned hits = 0;
    const auto rectangle = [&](uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
        x += command.trxpos.dsax; y += command.trxpos.dsay;
        const uint32_t x1=x+width-1, y1=y+height-1;
        const auto low = Traits::PageId(dst.dbp,bw,x,y);
        const auto high = Traits::PageId(dst.dbp,bw,x1,y1) + (dst.dbp % GSMem::BLOCKS_PER_PAGE != 0);
        if (low >= 230 && high < kGsFastPageCount) return;
        if (high < 80) { hits |= FieldDisplayHit; return; }
        if (low >= 80 && high < 230) { hits |= FieldSourceHit; return; }
        // Each touched 256-byte block stays on one physical page. Account for
        // the swizzle, the low base bits and VRAM wrap, even at the last page.
        for (auto by=y/blockSize.y; by<=y1/blockSize.y; ++by) {
            for (auto bx=x/blockSize.x; bx<=x1/blockSize.x; ++bx) {
                const auto px=bx*blockSize.x, py=by*blockSize.y;
                const auto block = Traits::BlockId(table,px,py) ^ blockXor;
                const auto page = (Traits::PageId(dst.dbp,bw,px,py) +
                    (dst.dbp%GSMem::BLOCKS_PER_PAGE+block)/GSMem::BLOCKS_PER_PAGE) % kGsFastPageCount;
                if (page < 80) hits |= FieldDisplayHit;
                else if (page < 230) hits |= FieldSourceHit;
                if (hits == (FieldDisplayHit|FieldSourceHit)) return;
            }
        }
    };
    // A clipped row-major IMAGE segment is a leading row fragment, a rectangle
    // of complete rows, and a trailing fragment. A whole 8x2 palette is one block.
    uint32_t x=first%rowWidth, y=first/rowWidth;
    if (x) {
        const auto leading=std::min(count,rowWidth-x);
        rectangle(x,y,leading,1); count-=leading; ++y;
    }
    const auto rows=count/rowWidth;
    if (rows) { rectangle(0,y,rowWidth,rows); y+=rows; }
    if (const auto tail=count%rowWidth) rectangle(0,y,tail,1);
    return hits;
}

inline unsigned gsFieldTransferHits(const GSTransferCommand& command, uint32_t first, uint32_t count) {
    const uint32_t total = uint32_t(command.trxreg.rrw)*command.trxreg.rrh;
    if (!count || first>=total || (command.direction!=0 && command.direction!=2)) return 0;
    count=std::min(count,total-first);
    switch (command.bitbltbuf.dpsm) {
    case GS_PSM_CT32: case GS_PSM_CT24: case GS_PSM_T8H: case GS_PSM_T4HL: case GS_PSM_T4HH:
        return gsFieldTransferPart<GSMem::C32>(command,first,count,kGsBlockTableC32);
    case GS_PSM_Z32: case GS_PSM_Z24:
        return gsFieldTransferPart<GSMem::Z32>(command,first,count,kGsBlockTableC32,24);
    case GS_PSM_CT16: return gsFieldTransferPart<GSMem::C16>(command,first,count,kGsBlockTableP4);
    case GS_PSM_CT16S: return gsFieldTransferPart<GSMem::C16S>(command,first,count,kGsBlockTableZ16S,24);
    case GS_PSM_Z16: return gsFieldTransferPart<GSMem::Z16>(command,first,count,kGsBlockTableZ16);
    case GS_PSM_Z16S: return gsFieldTransferPart<GSMem::Z16S>(command,first,count,kGsBlockTableZ16S);
    case GS_PSM_T8: return gsFieldTransferPart<GSMem::P8>(command,first,count,kGsBlockTableP8);
    case GS_PSM_T4: return gsFieldTransferPart<GSMem::P4>(command,first,count,kGsBlockTableP4);
    default: return FieldDisplayHit|FieldSourceHit;
    }
}

} // namespace drakengard
