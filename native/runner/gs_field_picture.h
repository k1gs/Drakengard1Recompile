#pragma once

#include "game_picture_aspect.h"
#include "gs_field_transfer.h"
#include "runtime/gs/gs_types.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace drakengard {

// The PAL field draws at page 80 (640x480 CT32), then resolves both fields
// into the display at page 0 (640x256 CT32). Retain the provenance of the
// pixels, independently of when the EE next changes camera or the UI latches.
class GsFieldPicture {
public:
    enum class Event { None, SubmittedWorld, CompletedCopy };
    explicit GsFieldPicture(bool report = false) : diagnostics(report) {}
    bool hasWideScanout() const { return displayWide; }
    unsigned pendingStrip() const { return nextStrip; }

    void clear() { sourceWide = displayWide = sourceWasCopied = false; nextStrip = 0; }
    void reset() { clear(); pendingTransfer = {}; copiedPixels = 0; }

    Event draw(const GSPrimitiveBatch& batch, bool fieldCamera) {
        const auto& ctx = batch.state.context;
        const auto& target = ctx.frame;
        if ((target.fbmsk & 0x00ffffffu) == 0x00ffffffu) return Event::None;
        if (target.fbp == 80 && target.fbw == 10 && target.psm == GS_PSM_CT32) {
            if (sourceWasCopied || clearsWorld(batch)) {
                if (!sourceWasCopied && sourceWide) reportSourceLoss("world framebuffer overwritten",target.fbp);
                sourceWide = false;
            }
            sourceWasCopied = false;
            // The unfinished copy can no longer prove a complete image.
            // The source write itself does not change any displayed pixels.
            if (nextStrip) { reportSourceLoss("source rewritten between strips",target.fbp); nextStrip = 0; }
            if (!sourceWide && fieldCamera && worldTriangle(batch)) {
                sourceWide = true;
                return Event::SubmittedWorld;
            }
        } else if (target.fbp == 0 && target.fbw == 10 && target.psm == GS_PSM_CT32) {
            if (!sourceWide) { displayWide = false; nextStrip = 0; return Event::None; }
            if (const char* why = stripMismatch(batch, nextStrip)) {
                if (diagnostics && !reportedStrip) {
                    reportedStrip = true;
                    std::fprintf(stderr, "[gs-field] display copy rejected expectedStrip=%u reason=%s prim=%u tex1=%llx tbp=%u alpha=%llx\n",
                                 nextStrip,why,unsigned(batch.state.prim.type),static_cast<unsigned long long>(ctx.tex1),
                                 ctx.tex0.tbp0,static_cast<unsigned long long>(ctx.alpha));
                }
                displayWide = false; nextStrip = 0; return Event::None;
            }
            // An accepted strip preserves the aspect of an already-wide
            // display. A PAL or unknown display needs the whole copy first.
            if (++nextStrip == 20) {
                displayWide = true;
                sourceWasCopied = true;
                nextStrip = 0;
                return Event::CompletedCopy;
            }
        } else if (target.fbp < 230) { if (sourceWide) reportSourceLoss("overlapping render target",target.fbp); clear(); }
        return Event::None;
    }

    void transfer(const GSTransferCommand& command, uint32_t firstPixel=0, uint32_t count=UINT32_MAX) {
        if ((!sourceWide && !displayWide && !nextStrip) || !count || (command.direction!=0 && command.direction!=2)) return;
        const auto& dst = command.bitbltbuf;
        const auto& rect = command.trxreg;
        const uint32_t total=uint32_t(rect.rrw)*rect.rrh;
        if (firstPixel>=total) return;
        count=std::min(count,total-firstPixel);
        const auto hits=gsFieldTransferHits(command,firstPixel,count);
        if (diagnostics && !reportedDisjoint && !hits) {
            const auto oldEnd=dst.dbp/32+((uint32_t(command.trxpos.dsay)+rect.rrh-1)/32)*
                std::max<uint32_t>(1,dst.dbw)+(uint32_t(command.trxpos.dsax)+rect.rrw-1)/64+(dst.dbp%32!=0);
            if (oldEnd>=512) {
                reportedDisjoint=true;
                std::fprintf(stderr,"[gs-field] disjoint upload psm=%u dbp=%u dbw=%u rect=%ux%u first=%u pixels=%u oldEndPage=%u\n",
                             unsigned(dst.dpsm),dst.dbp,unsigned(dst.dbw),unsigned(rect.rrw),unsigned(rect.rrh),firstPixel,count,oldEnd);
            }
        }
        if ((hits & FieldSourceHit) && sourceWide) reportSourceLoss("transfer into field source",dst.dbp/32);
        if ((hits & FieldDisplayHit) && (nextStrip || displayWide)) reportSourceLoss("transfer into display",dst.dbp/32);
        if (hits & FieldDisplayHit) { displayWide=false; nextStrip=0; }
        if (hits & FieldSourceHit) { sourceWide=false; nextStrip=0; }
    }

    void beginTransfer(const GSTransferCommand& command) {
        pendingTransfer=command; copiedPixels=0;
        if (command.direction==2) transfer(command);
    }

    void upload(uint32_t bytes) {
        if (!bytes || pendingTransfer.direction!=0) return;
        const auto& rect=pendingTransfer.trxreg;
        const auto total=uint32_t(rect.rrw)*rect.rrh;
        const auto format=static_cast<GSMem::PixelStorageMode>(pendingTransfer.bitbltbuf.dpsm);
        const auto pixels=uint32_t(std::min<uint64_t>(total-copiedPixels,uint64_t(bytes)*8/GSMem::BitsPerPixel(format)));
        transfer(pendingTransfer,copiedPixels,pixels);
        copiedPixels+=pixels;
        if (copiedPixels==total) pendingTransfer.direction=3;
    }

private:
    bool sourceWide{}, displayWide{}, sourceWasCopied{};
    unsigned nextStrip{};
    GSTransferCommand pendingTransfer{};
    uint32_t copiedPixels{};
    bool diagnostics{}, reportedDisjoint{}, reportedLoss{}, reportedStrip{};

    void reportSourceLoss(const char* reason, uint32_t basePage) {
        if (!diagnostics || reportedLoss) return;
        reportedLoss=true;
        std::fprintf(stderr,"[gs-field] field provenance invalidated reason=%s basePage=%u nextStrip=%u sourceWide=%d displayWide=%d\n",
                     reason,basePage,nextStrip,int(sourceWide),int(displayWide));
    }

    static bool clearsWorld(const GSPrimitiveBatch& b) {
        const auto& ctx = b.state.context;
        if (b.vertexCount != 2 || b.state.prim.type != GS_PRIM_SPRITE || b.state.prim.abe) return false;
        const auto& a = b.vertices[0]; const auto& z = b.vertices[1];
        const float ox = float(ctx.xyoffset.ofx >> 4), oy = float(ctx.xyoffset.ofy >> 4);
        return a.x <= ox && a.y <= oy && z.x >= ox + 640 && z.y >= oy + 480 &&
               !ctx.scissor.x0 && !ctx.scissor.y0 && ctx.scissor.x1 >= 639 && ctx.scissor.y1 >= 479;
    }

    static bool worldTriangle(const GSPrimitiveBatch& b) {
        const auto& p = b.state.prim;
        const auto& c = b.state.context;
        if (b.vertexCount != 3 || p.type < GS_PRIM_TRIANGLE || p.type > GS_PRIM_TRIFAN || !p.tme || p.fst ||
            !(c.test & (1u << 16)) || ((c.test >> 17) & 3u) < 2u) return false;
        const bool alphaNever = (c.test & 15u) == 1u;
        const unsigned alphaFail = unsigned((c.test >> 12) & 3u);
        if (alphaNever && (alphaFail == 0 || alphaFail == 2)) return false;
        const auto& a = b.vertices[0]; const auto& m = b.vertices[1]; const auto& z = b.vertices[2];
        if ((a.q == m.q && a.q == z.q) || (a.z == m.z && a.z == z.z) ||
            (m.x-a.x)*(z.y-a.y) == (z.x-a.x)*(m.y-a.y)) return false;
        bool intersects = false;
        for (const auto& v : b.vertices) {
            if (!(v.q > 0) || !std::isfinite(v.q) || !std::isfinite(v.z) ||
                !std::isfinite(v.x) || !std::isfinite(v.y)) return false;
            const float x = v.x - (c.xyoffset.ofx >> 4), y = v.y - (c.xyoffset.ofy >> 4);
            intersects |= x >= c.scissor.x0 && x <= c.scissor.x1 && y >= c.scissor.y0 && y <= c.scissor.y1;
        }
        return intersects;
    }

    static const char* stripMismatch(const GSPrimitiveBatch& b, unsigned index) {
        const auto& p = b.state.prim; const auto& c = b.state.context;
        const auto& t = c.tex0; const auto& sc = c.scissor;
        const bool blend = index >= 10;
        if (b.vertexCount != 2 || p.type != GS_PRIM_SPRITE || !p.tme || !p.fst || p.fge || p.abe != blend) return "primitive";
        if (t.tbp0 != 80*32 || t.tbw != 10 || t.psm != GS_PSM_CT32 || t.tcc || t.tfx != 1 ||
            t.tw != 10 || t.th != 10 || c.clamp != 0 || c.tex1 != 0x60) return "texture";
        if (c.frame.fbmsk || c.test != 0x30000 || b.state.scanmsk ||
            c.alpha != (blend ? 0x4000000064ull : 0x44ull)) return "color/test/blend";
        if (sc.x0 || sc.y0 || sc.x1 != 639 || sc.y1 != 255) return "scissor";
        const auto& a = b.vertices[0]; const auto& z = b.vertices[1];
        const int x = 64 * int(index % 10);
        const float ox = float(c.xyoffset.ofx >> 4), oy = float(c.xyoffset.ofy >> 4);
        const float y = blend ? 0.5f : 0.0f;
        if (a.x != ox+x || z.x != ox+x+64 || a.y != oy+y || z.y != oy+y+256) return "position/order";
        if (a.u != x*16+8 || z.u != (x+64)*16+8 || (a.v != 8 && a.v != 24) || z.v != a.v+480*16) return "UV";
        return nullptr;
    }
};

// Accessed only for the PAL runner's registered GS, under its existing frontend
// state mutex. Its selected value travels with each immutable VBlank image.
inline GsFieldPicture gsFieldPicture{true};
inline void observeGsFieldDraw(const GSPrimitiveBatch& batch) {
    static bool reportedWorld = false, reportedCopy = false;
    const auto event = gsFieldPicture.draw(batch, correctedFieldCameraBound);
    if (event == GsFieldPicture::Event::SubmittedWorld && !reportedWorld) {
        reportedWorld = true;
        std::fprintf(stderr, "[gs-field] corrected world submitted fbp=%u prim=%u\n",
                     batch.state.context.frame.fbp, unsigned(batch.state.prim.type));
    } else if (event == GsFieldPicture::Event::CompletedCopy && !reportedCopy) {
        reportedCopy = true;
        std::fprintf(stderr, "[gs-field] completed field copy sourceFbp=80 displayFbp=%u strips=20\n",
                     batch.state.context.frame.fbp);
    }
}
inline thread_local bool gsPictureAtVBlank{};
inline thread_local bool gsPictureSourceWide{};
inline thread_local GamePictureAspect gsLatchedPictureAspect = GamePictureAspect::Pal4x3;
inline thread_local std::unique_lock<std::recursive_mutex>* gsPictureSnapshotLock = nullptr;

// A completed field copy owns these display pixels, including an all-black
// transition. A preferred texture or a composite CRT still uses its usual path.
inline bool keepResolvedPalField(const GSPresentationRequest& request, const GSFrameReg& display,
                                 uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                                 bool singleCrt, bool wideCopy) {
    return wideCopy && singleCrt && !request.hasPreferredSource && display.fbp == 0 &&
           display.fbw == 10 && display.psm == GS_PSM_CT32 && !x && !y &&
           width == 640 && height == 511 && (request.smode2 & 3u) == 3u;
}

// The UI fills this receipt from the same request and CPU selection as the
// image. Only a changed aspect emits it. The replay archive has no strip cursor.
struct GsPictureSelection {
    const char* path = "no-frame";
    bool hasRequest{}, immutable{}, sourceWide{}, usedPreferred{}, blackDisplay{};
    int nextStrip = -1;
    uint64_t tick{};
    int referenceFbp = -1;
    GSFrameReg display{}, selected{};
    uint32_t x{}, y{}, width{}, height{}, readRows{};

    void begin(const GSPresentationRequest& request, bool fromVBlank) {
        hasRequest = true; tick = request.vsyncTick; immutable = fromVBlank;
        sourceWide = gsPictureSourceWide;
        referenceFbp = request.hasPreferredSource ? int(request.preferredSource.fbp) : -1;
        if (immutable) nextStrip = -1;
    }
    void write(GamePictureAspect aspect) const {
        std::fprintf(stderr,"[gs-display-selection] tick=%llu aspect=%s path=%s immutable=%d sourceWide=%d nextStrip=%d usedPreferred=%d blackDisplay=%d displayFbp=%u sourceFbp=%u referenceFbp=%d displayFbw=%u sourceFbw=%u displayPsm=%u sourcePsm=%u origin=%u,%u size=%ux%u readRows=%u\n",
                     static_cast<unsigned long long>(tick),gamePictureAspectName(aspect),path,int(immutable),
                     int(sourceWide),nextStrip,int(usedPreferred),int(blackDisplay),display.fbp,selected.fbp,
                     referenceFbp,display.fbw,selected.fbw,unsigned(display.psm),unsigned(selected.psm),x,y,width,height,readRows);
    }
};
inline thread_local GsPictureSelection gsLastPictureSelection{};
inline thread_local GsPictureSelection* gsSelectingPicture{};

struct GsPictureReadScope {
    std::unique_lock<std::recursive_mutex> lock;
    explicit GsPictureReadScope(std::recursive_mutex& mutex, bool ownsGs) : lock(mutex, std::defer_lock) {
        if (ownsGs) lock.lock();
        gsPictureSnapshotLock = &lock;
        gsPictureSourceWide = ownsGs && gsFieldPicture.hasWideScanout();
        gsLatchedPictureAspect = GamePictureAspect::Pal4x3;
        static const bool trace = std::getenv("DRAKENGARD_GS_EXPECT_WIDE_DUMP") != nullptr;
        gsLastPictureSelection.hasRequest = false;
        if (ownsGs && trace) {
            gsLastPictureSelection = {};
            gsLastPictureSelection.nextStrip = int(gsFieldPicture.pendingStrip());
            gsSelectingPicture = &gsLastPictureSelection;
        }
    }
    ~GsPictureReadScope() { gsSelectingPicture = nullptr; gsPictureSnapshotLock = nullptr; gsPictureSourceWide = false; }
};

inline void unlockGsPictureSnapshot() {
    if (gsPictureSnapshotLock && gsPictureSnapshotLock->owns_lock()) gsPictureSnapshotLock->unlock();
}

} // namespace drakengard
