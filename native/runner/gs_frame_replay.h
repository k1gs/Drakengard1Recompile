#pragma once

#include "gs_cpu_fastpath.h"
#include "gs_draw_overlap.h"
#include "gs_replay_clip.h"
#include "gs_texture_snapshot.h"
#include "runtime/gs/ps2_gs_memory.h"
#include "runtime/gs/ps2_gs_psmt4.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <bitset>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include "gs_cpu_draw_fifo.h"
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace drakengard {

class GsVBlankVram {
public:
    explicit GsVBlankVram(std::span<const uint8_t> source)
        : size(source.size()), storage(std::make_unique_for_overwrite<uint8_t[]>(size)) {
        std::copy(source.begin(), source.end(), storage.get());
    }

    std::span<const uint8_t> bytes() const noexcept { return {storage.get(), size}; }

    // The pinned CPU backend also uses Initialize for writable guest memory.
    // Its private scanout backend only reads this storage during Present.
    template<class CpuBackend>
    void bindForScanout(CpuBackend& backend) const {
        backend.Initialize(storage.get(), static_cast<uint32_t>(size));
    }

private:
    std::size_t size;
    std::unique_ptr<uint8_t[]> storage;
};

struct GsReplayScanout {
    enum class Kind { None, Direct, PreferredTexture, AlternateFrame, Composite };
    Kind kind = Kind::None;
    GSFrameReg source{};
    uint32_t originX{}, originY{}, width{}, readHeight{}, displayHeight{};
    uint64_t smode2{};
};

struct GsCaptureBudgetFailure {
    enum class Source : unsigned { Draw, Texture, Upload };
    Source source{};
    uint64_t tick{}, required{}, remaining{}, drawBytes{}, textureBytes{}, uploadBytes{};
    std::size_t draws{}, textures{}, uploads{};
    // Payload charge by the format which first retained it under this key.
    std::array<uint64_t, 4> bytesByPsm{}; // CT32, T8, T4, other
    uint64_t compactBytes{}, uniqueTextureCapacity{};
    int requestedPsm = -1;
    uint32_t requestedTbp{}, requestedWidth{}, requestedHeight{};
};

struct GsReplayFrame {
    struct ColorUpload {
        std::size_t beforeDraw;
        GSTransferCommand transfer;
        uint32_t firstPixel;
        std::vector<uint8_t> pixels;
        unsigned channels() const { return transfer.bitbltbuf.dpsm == GS_PSM_CT24 ? 3u : 4u; }
    };
    enum class Status { Complete, VramWrite, BudgetExceeded, Discontinuous };
    Status status = Status::Complete;
    std::optional<GsCaptureBudgetFailure> budgetFailure;
    uint64_t startTick{}, endTick{};
    bool cpuDrawsSkipped = false;
    std::chrono::nanoseconds captureTime{}, cpuDrawTime{};
    GsDrawOverlap drawOverlap;
    std::vector<uint8_t> initialVram;
    std::vector<GsTextureSnapshot> draws;
    GsReplayScanout scanout;
    std::vector<uint8_t> cpuPixels;
    uint32_t cpuWidth{}, cpuHeight{}, cpuStride{};
    bool pairCpuPixels = true;
    static constexpr std::size_t PageCount = GSMem::MEMORY_SIZE / GSMem::GS_PAGE_SIZE;
    std::bitset<PageCount> uploadedPages;
    std::optional<GSTransferCommand> firstOtherUpload;
    std::vector<ColorUpload> colorUploads;
    std::shared_ptr<const GsVBlankVram> sharedInitialVram;
    std::span<const uint8_t> initialVramBytes() const noexcept {
        return sharedInitialVram ? sharedInitialVram->bytes() : std::span<const uint8_t>(initialVram);
    }
};

struct GsReplaySeed {
    uint32_t width{}, height{};
    std::vector<uint8_t> color;
    std::vector<uint8_t> depth; // Z16 in R/G, least significant byte first.
};

inline bool gsReplayWritesDepth(const GSContext& context) {
    return (context.test & (1u << 16)) && !context.zbuf.zmask;
}

inline unsigned gsReplayDepthTest(const GSContext& context) {
    return context.test & (1u << 16) ? unsigned((context.test >> 17) & 3) : 1u;
}

inline bool gsReplayUsesDepth(const GSContext& context) {
    const auto test = gsReplayDepthTest(context);
    return test >= 2 || (test == 1 && gsReplayWritesDepth(context));
}

struct GsReplaySurface {
    GSFrameReg frame;
    uint32_t height{};
    std::optional<GSZbufReg> depth;
    bool sampledFromCpu{};
    std::size_t firstDepthDraw{};
    uint32_t width() const { return frame.fbw * 64u; }
    uint32_t colorEnd() const { return frame.fbp + frame.fbw * ((height + 31) / 32); }
    uint32_t depthPageHeight() const {
        constexpr auto packedRows = GSMem::PixelStorageTraits<GSMem::Z24>::PageExtent().y;
        constexpr auto shortRows = GSMem::PixelStorageTraits<GSMem::Z16>::PageExtent().y;
        return depth->psm == GS_PSM_Z24 ? packedRows : shortRows;
    }
    uint32_t depthEnd() const {
        const auto rows = depthPageHeight();
        return depth->zbp + frame.fbw * ((height + rows - 1) / rows);
    }
};

struct GsReplayPass {
    std::size_t target;
    std::optional<std::size_t> textureSurface;
    int left{}, top{}, right{}, bottom{};
    bool clipped{};
};

struct GsReplayDepthSurfaceError : std::invalid_argument {
    GsReplayDepthSurfaceError(std::size_t index, const GSPrimitiveBatch& batch, const GsReplayPass& bounds,
                              std::optional<GSZbufReg> previous)
        : std::invalid_argument("GS replay draw addresses an unsupported depth surface"), draw(index),
          fbp(batch.state.context.frame.fbp), primitive(batch.state.prim.type), test(batch.state.context.test),
          requested(batch.state.context.zbuf), prior(previous), raster(bounds) {}

    std::size_t draw;
    uint32_t fbp, primitive;
    uint64_t test;
    GSZbufReg requested;
    std::optional<GSZbufReg> prior;
    GsReplayPass raster;
};

struct GsReplayPlan {
    std::vector<GsReplaySurface> surfaces;
    std::vector<GsReplayPass> passes;
    std::vector<std::optional<std::size_t>> uploadTargets;
};

inline std::vector<unsigned> gsReplayTexturePageAxis(const GSPrimitiveBatch& batch, unsigned axis, unsigned pageSize,
                                                     unsigned extent, int scale, int textureScale) {
    const auto& state = batch.state;
    const unsigned size = axis ? state.textureHeight : state.textureWidth;
    int low = 0, high = int(size) - 1;
    if (state.prim.type == GS_PRIM_SPRITE && state.prim.fst && batch.vertexCount == 2) {
        const auto& ctx = state.context;
        const auto& a = batch.vertices[0];
        const auto& b = batch.vertices[1];
        const float offset = (axis ? ctx.xyoffset.ofy : ctx.xyoffset.ofx) >> 4;
        const float first = (axis ? a.y : a.x) - offset;
        const float last = (axis ? b.y : b.x) - offset;
        const auto firstScissor = axis ? ctx.scissor.y0 : ctx.scissor.x0;
        const auto lastScissor = axis ? ctx.scissor.y1 : ctx.scissor.x1;
        const auto pixel = [scale](float position) { return int(std::ceil(position * scale - 0.5f)); };
        const int start = std::max(int(firstScissor) * scale, pixel(std::min(first, last)));
        const int end = std::min(int(std::min<unsigned>(lastScissor + 1, extent)) * scale,
                                 pixel(std::max(first, last)));
        if (start >= end || first == last) return {};
        const float aUv = (axis ? a.v : a.u) / 16.0f;
        const float bUv = (axis ? b.v : b.u) / 16.0f;
        const auto uv = [&](int x) {
            const float t = ((x + 0.5f) / scale - first) / (last - first);
            return aUv * (1.0f - t) + bUv * t;
        };
        const auto [uMin, uMax] = std::minmax({uv(start), uv(end - 1)});
        const auto tap = [&](float coordinate, bool lastTap) {
            const auto texel = std::floor(coordinate * textureScale - (state.linearFilter ? 0.5f : 0.0f));
            return int(std::floor((texel + (state.linearFilter && lastTap ? 1 : 0)) / textureScale));
        };
        low = tap(uMin, false);
        high = tap(uMax, true);
    }
    const auto clamp = state.context.clamp;
    const unsigned mode = (clamp >> (axis * 2)) & 3u;
    const int regionLow = (clamp >> (4 + axis * 20)) & 1023u;
    const int regionHigh = (clamp >> (14 + axis * 20)) & 1023u;
    std::vector<unsigned> pages;
    if (!size || mode == 3 || (mode == 2 && (regionLow > regionHigh || regionHigh >= int(size)))) return pages;
    if (low > high) return pages;
    // Clamp maps a contiguous interval to a contiguous interval. Repeat does
    // the same for the full unwrapped extent of a power-of-two texture.
    if (mode != 0 || (low == 0 && high == int(size) - 1 && std::has_single_bit(size))) {
        const int firstTexel = mode == 2 ? regionLow : 0;
        const int lastTexel = mode == 2 ? regionHigh : int(size) - 1;
        const unsigned firstPage = unsigned(std::clamp(low, firstTexel, lastTexel)) / pageSize;
        const unsigned lastPage = unsigned(std::clamp(high, firstTexel, lastTexel)) / pageSize;
        pages.resize(lastPage - firstPage + 1);
        std::iota(pages.begin(), pages.end(), firstPage);
        return pages;
    }
    std::vector<bool> seen((size + pageSize - 1) / pageSize);
    for (int coordinate = low; coordinate <= high; ++coordinate) {
        const unsigned mapped = mode == 0 ? unsigned(coordinate) & (size - 1) :
                                mode == 1 ? std::clamp(coordinate, 0, int(size) - 1) :
                                            std::clamp(coordinate, regionLow, regionHigh);
        const unsigned page = mapped / pageSize;
        if (seen[page]) continue;
        seen[page] = true;
        pages.push_back(page);
    }
    return pages;
}

inline GsReplayPlan planGsReplay(const GsReplayFrame& frame, int scale = 2) {
    const auto& scanout = frame.scanout;
    const auto initialVram = frame.initialVramBytes();
    const auto& source = scanout.source;
    if (scale < 1 || scale > 4 || frame.status != GsReplayFrame::Status::Complete || frame.draws.empty() ||
        initialVram.size() != GSMem::MEMORY_SIZE || scanout.kind != GsReplayScanout::Kind::Direct ||
        scanout.originX || scanout.originY || (scanout.smode2 & 3u) == 1u || source.psm != GS_PSM_CT32 ||
        !source.fbw || source.fbw > 63 || !scanout.width || scanout.width > source.fbw * 64u || !scanout.readHeight)
        throw std::invalid_argument("GS replay requires one direct CT32 scanout and complete input");

    constexpr uint32_t pages = GSMem::MEMORY_SIZE / GSMem::GS_PAGE_SIZE;
    GsReplayPlan plan;
    plan.surfaces.push_back({source, scanout.readHeight, {}});
    plan.passes.reserve(frame.draws.size());
    for (const auto& draw : frame.draws) {
        const bool markedOutside = draw.status == GsTextureSnapshot::Status::OutsideScissor;
        const bool oldAaLine = gsReplayAaLine(draw.batch) && !draw.batch.state.prim.tme &&
                               draw.status == GsTextureSnapshot::Status::Untextured && !draw.rgba && !draw.matchesVram;
        if (markedOutside || oldAaLine) {
            const bool outside = gsReplayOutsideScissor(draw.batch);
            if (markedOutside && (!outside || draw.rgba || draw.matchesVram))
                throw std::invalid_argument("Incorrect outside-scissor GS snapshot");
            if (outside) {
                // Older complete archives contain the ordinary snapshot for
                // this draw. Preserve its ordinal for interleaved uploads.
                plan.passes.push_back({0, {}, 0, 0, 0, 0, true});
                continue;
            }
        }
        const auto& ctx = draw.batch.state.context;
        if (ctx.frame.fbp >= pages || !ctx.frame.fbw || ctx.frame.fbw > 63 || ctx.frame.psm != GS_PSM_CT32 ||
            ctx.scissor.x0 > ctx.scissor.x1 || ctx.scissor.y0 > ctx.scissor.y1 ||
            !draw.batch.vertexCount || draw.batch.vertexCount > draw.batch.vertices.size())
            throw std::invalid_argument("Unsupported GS replay color layout or primitive bounds");
        const auto found = std::find_if(plan.surfaces.begin(), plan.surfaces.end(), [&](const auto& s) {
            return s.frame.fbp == ctx.frame.fbp;
        });
        const auto index = std::size_t(found - plan.surfaces.begin());
        if (found == plan.surfaces.end()) plan.surfaces.push_back({ctx.frame, 1, {}});
        auto& surface = plan.surfaces[index];
        if (surface.frame.fbw != ctx.frame.fbw) {
            if (index != 0 && surface.frame.fbw < 8 && ctx.frame.fbw < 8) {
                surface.sampledFromCpu = true;
                surface.frame.fbw = std::max(surface.frame.fbw, ctx.frame.fbw);
            } else {
                throw std::invalid_argument(
                    "GS replay changes stride of a live color surface (fbp=" + std::to_string(ctx.frame.fbp) +
                    ", oldFbw=" + std::to_string(surface.frame.fbw) +
                    ", newFbw=" + std::to_string(ctx.frame.fbw) + ")");
            }
        }
        float maxX = 0, maxY = 0, minX = 4096, minY = 4096;
        for (const auto& vertex : std::span(draw.batch.vertices).first(draw.batch.vertexCount)) {
            if (!(vertex.x >= 0 && vertex.x < 4096 && vertex.y >= 0 && vertex.y < 4096))
                throw std::invalid_argument("Invalid GS replay coordinates");
            maxX = std::max(maxX, vertex.x);
            maxY = std::max(maxY, vertex.y);
            minX = std::min(minX, vertex.x);
            minY = std::min(minY, vertex.y);
        }
        const bool sprite = draw.batch.state.prim.type == GS_PRIM_SPRITE;
        const auto end = [sprite](float low, float high, unsigned offset) {
            // Cover both CPU integer sprite endpoints and the scaled raster.
            const int rasterEnd = int(std::ceil(high));
            return (sprite ? std::max(int(low) + 1, rasterEnd) : rasterEnd + 1) - int(offset >> 4);
        };
        const int right = std::min(int(ctx.scissor.x1) + 1, end(minX, maxX, ctx.xyoffset.ofx));
        const int bottom = std::min(int(ctx.scissor.y1) + 1, end(minY, maxY, ctx.xyoffset.ofy));
        if (right > int(surface.width())) throw std::invalid_argument("GS replay raster crosses color stride");
        surface.height = std::max(surface.height, uint32_t(std::max(bottom, 0)));
        const int left = std::max(int(ctx.scissor.x0), int(std::floor(minX)) - int(ctx.xyoffset.ofx >> 4));
        const int top = std::max(int(ctx.scissor.y0), int(std::floor(minY)) - int(ctx.xyoffset.ofy >> 4));
        plan.passes.push_back({index, {}, left, top, right, bottom});
        if (!gsReplayUsesDepth(ctx)) continue;
        const bool auxiliaryZ24 = index != 0 && ctx.zbuf.psm == GS_PSM_Z24;
        if ((!auxiliaryZ24 && ctx.zbuf.psm != GS_PSM_Z16 && ctx.zbuf.psm != GS_PSM_Z16S) ||
            (surface.depth && (ctx.zbuf.zbp != surface.depth->zbp || ctx.zbuf.psm != surface.depth->psm)))
            throw GsReplayDepthSurfaceError(plan.passes.size() - 1, draw.batch, plan.passes.back(), surface.depth);
        if (!surface.depth) surface.firstDepthDraw = plan.passes.size() - 1;
        surface.depth = ctx.zbuf;
    }
    const auto overlaps = [](uint32_t first, uint32_t end, uint32_t other, uint32_t otherEnd) {
        return first < otherEnd && other < end;
    };
    for (auto& surface : plan.surfaces) {
        surface.height = (surface.height + 31) & ~31u;
        if (surface.colorEnd() > pages || (surface.depth && (surface.depth->zbp >= pages || surface.depthEnd() > pages)))
            throw std::invalid_argument("GS replay surface wraps VRAM");
    }
    const auto checkUploadOverlap = [&](unsigned base, unsigned stride, unsigned pageHeight,
                                        int left, int top, int right, int bottom, const char* usage,
                                        bool auxiliary = false) {
        if (left >= right || top >= bottom) return false;
        for (unsigned row = unsigned(top) / pageHeight; row <= unsigned(bottom - 1) / pageHeight; ++row) {
            for (unsigned column = unsigned(left) / 64; column <= unsigned(right - 1) / 64; ++column) {
                const unsigned page = base + row * stride + column;
                if (!frame.uploadedPages.test(page)) continue;
                if (auxiliary) return true;
                std::string detail;
                if (const auto& upload = frame.firstOtherUpload) {
                    const auto& dst = upload->bitbltbuf;
                    detail = " (first other upload: PSM=" + std::to_string(dst.dpsm) +
                             ", DBP=" + std::to_string(dst.dbp) + ", DBW=" + std::to_string(dst.dbw) + ")";
                }
                throw std::invalid_argument(std::string("GS image upload overlaps ") + usage + " page " +
                                            std::to_string(page) + " (base=" + std::to_string(base) + ")" + detail);
            }
        }
        return false;
    };
    checkUploadOverlap(source.fbp, source.fbw, 32, 0, 0, scanout.width, scanout.readHeight, "scanout");
    for (std::size_t i = 0; i < plan.passes.size(); ++i) {
        const auto& pass = plan.passes[i];
        if (pass.clipped) continue;
        auto& surface = plan.surfaces[pass.target];
        const auto& ctx = frame.draws[i].batch.state.context;
        if (!gsReplayDepthTest(ctx)) continue;
        surface.sampledFromCpu |= checkUploadOverlap(surface.frame.fbp, surface.frame.fbw, 32, pass.left, pass.top,
                                                    pass.right, pass.bottom, "color raster", pass.target != 0);
        if (gsReplayUsesDepth(ctx))
            surface.sampledFromCpu |= checkUploadOverlap(surface.depth->zbp, surface.frame.fbw, surface.depthPageHeight(),
                                                        pass.left, pass.top, pass.right, pass.bottom, "depth raster", pass.target != 0);
    }
    for (const auto& surface : plan.surfaces) {
        if (surface.depth && surface.depth->psm == GS_PSM_Z24 && !surface.sampledFromCpu) {
            const auto at = surface.firstDepthDraw;
            throw GsReplayDepthSurfaceError(at, frame.draws[at].batch, plan.passes[at], {});
        }
    }
    for (std::size_t i = 0; i < plan.surfaces.size(); ++i) {
        auto& a = plan.surfaces[i];
        for (std::size_t j = 0; j < plan.surfaces.size(); ++j) {
            auto& b = plan.surfaces[j];
            // Neither auxiliary target exists in GL. The CPU has executed every
            // write in GS order, and its decoded texture snapshots retain the
            // exact values at each later draw that samples these pages.
            if (i != j && a.sampledFromCpu && b.sampledFromCpu) continue;
            if ((i < j && overlaps(a.frame.fbp, a.colorEnd(), b.frame.fbp, b.colorEnd())) ||
                (b.depth && overlaps(a.frame.fbp, a.colorEnd(), b.depth->zbp, b.depthEnd())) ||
                (i < j && a.depth && b.depth && overlaps(a.depth->zbp, a.depthEnd(), b.depth->zbp, b.depthEnd()))) {
                if (i != 0 && j != 0 && a.frame.fbw < 8 && b.frame.fbw < 8) {
                    a.sampledFromCpu = true;
                    b.sampledFromCpu = true;
                    continue;
                }
                throw std::invalid_argument(
                    "GS replay surfaces overlap in VRAM (a=" + std::to_string(i) +
                    " fbp=" + std::to_string(a.frame.fbp) + ".." + std::to_string(a.colorEnd()) +
                    " fbw=" + std::to_string(a.frame.fbw) + " cpu=" + std::to_string(a.sampledFromCpu) +
                    " vs b=" + std::to_string(j) +
                    " fbp=" + std::to_string(b.frame.fbp) + ".." + std::to_string(b.colorEnd()) +
                    " fbw=" + std::to_string(b.frame.fbw) + " cpu=" + std::to_string(b.sampledFromCpu) + ")");
            }
        }
    }
    std::size_t previousUploadDraw = 0;
    for (const auto& upload : frame.colorUploads) {
        const auto& transfer = upload.transfer;
        const auto& dst = transfer.bitbltbuf;
        const unsigned stride = std::max<unsigned>(dst.dbw, 1);
        const unsigned rowWidth = transfer.trxreg.rrw;
        const auto count = upload.pixels.size() / upload.channels();
        if (!rowWidth || !count || upload.pixels.size() % upload.channels() || upload.beforeDraw > frame.draws.size() ||
            upload.beforeDraw < previousUploadDraw ||
            (dst.dpsm != GS_PSM_CT32 && dst.dpsm != GS_PSM_CT24) ||
            upload.firstPixel + count > uint64_t(rowWidth) * transfer.trxreg.rrh)
            throw std::invalid_argument("Invalid GS color upload payload");
        previousUploadDraw = upload.beforeDraw;
        std::optional<std::size_t> target;
        for (std::size_t j = 0; j < plan.surfaces.size(); ++j) {
            auto& surface = plan.surfaces[j];
            if (surface.sampledFromCpu) continue;
            bool fallbackAux = false;
            std::optional<std::size_t> matched;
            for (std::size_t pixel = upload.firstPixel, end = pixel + count; pixel < end && !fallbackAux;) {
                const unsigned x = transfer.trxpos.dsax + unsigned(pixel % rowWidth);
                const unsigned y = transfer.trxpos.dsay + unsigned(pixel / rowWidth);
                const auto length = std::min<std::size_t>(end - pixel, rowWidth - pixel % rowWidth);
                const unsigned first = dst.dbp / GSMem::BLOCKS_PER_PAGE + y / 32 * stride + x / 64;
                const unsigned last = first + (x % 64 + unsigned(length) - 1) / 64;
                for (unsigned p = first; p <= last + (dst.dbp % GSMem::BLOCKS_PER_PAGE != 0); ++p) {
                    const unsigned page = p % pages;
                    const bool canFallbackAux = j != 0 && (surface.frame.fbw < 8u || !frame.cpuDrawsSkipped);
                    if (surface.depth && page >= surface.depth->zbp && page < surface.depthEnd()) {
                        if (canFallbackAux) { fallbackAux = true; break; }
                        throw std::invalid_argument("GS color upload overlaps depth page " + std::to_string(page));
                    }
                    if (page < surface.frame.fbp || page >= surface.colorEnd()) continue;
                    if (dst.dbp != surface.frame.fbp * GSMem::BLOCKS_PER_PAGE || stride != surface.frame.fbw ||
                        x + length > surface.width() || y >= surface.height || (target && *target != j)) {
                        if (canFallbackAux) { fallbackAux = true; break; }
                        throw std::invalid_argument("GS color upload uses an incompatible layout at page " + std::to_string(page) +
                            " (DBP=" + std::to_string(dst.dbp) + ", DBW=" + std::to_string(stride) + ")");
                    }
                    matched = j;
                }
                pixel += length;
            }
            if (fallbackAux) {
                surface.sampledFromCpu = true;
                continue;
            }
            if (matched) target = *matched;
        }
        if (target) {
            const auto& surface = plan.surfaces[*target];
            if (transfer.trxpos.dsax + rowWidth > surface.width() ||
                transfer.trxpos.dsay + (upload.firstPixel + count - 1) / rowWidth >= surface.height)
                throw std::invalid_argument("GS color upload extends outside its replay surface");
        }
        plan.uploadTargets.push_back(target);
    }
    std::vector<bool> written(plan.surfaces.size());
    std::array<int, pages> depthWriter;
    depthWriter.fill(-1);
    GSMem::TexturePageCache initialDepthCache;
    for (std::size_t i = 0; i < plan.passes.size(); ++i) {
        auto& pass = plan.passes[i];
        if (pass.clipped) continue;
        if (plan.surfaces[pass.target].sampledFromCpu) continue;
        const auto& snapshot = frame.draws[i];
        const auto& state = snapshot.batch.state;
        const auto& tex = state.context.tex0;
        if (state.prim.tme && snapshot.status == GsTextureSnapshot::Status::Decoded && gsReplayDepthTest(state.context)) {
            const bool direct = tex.psm == GS_PSM_CT32 || tex.psm == GS_PSM_CT24;
            const unsigned pageWidth = direct ? 64 : 128;
            const unsigned pageHeight = direct ? 32 : tex.psm == GS_PSM_T8 ? 64 : 128;
            const auto& target = plan.surfaces[pass.target];
            const auto visit = [&](int textureScale, const auto& inspect) {
                const auto rows = gsReplayTexturePageAxis(snapshot.batch, 1, pageHeight, target.height, scale, textureScale);
                const auto columns = gsReplayTexturePageAxis(snapshot.batch, 0, pageWidth, target.width(), scale, textureScale);
                for (unsigned row : rows)
                    for (unsigned column : columns)
                        inspect((tex.tbp0 / GSMem::BLOCKS_PER_PAGE + row * (tex.tbw * 64 / pageWidth) + column) % pages);
            };
            const auto resolveColor = [&](unsigned page) {
                if (frame.uploadedPages.test(page)) return;
                for (std::size_t j = 0; j < plan.surfaces.size(); ++j) {
                    if (!written[j]) continue;
                    const auto& surface = plan.surfaces[j];
                    if (page < surface.frame.fbp || page >= surface.colorEnd()) continue;
                    if (j == pass.target || !direct || tex.tbp0 % GSMem::BLOCKS_PER_PAGE || !snapshot.matchesVram ||
                        (pass.textureSurface && *pass.textureSurface != j))
                        throw std::invalid_argument("GS replay cannot sample this color surface alias");
                    pass.textureSurface = j;
                }
            };
            if (direct) visit(scale, resolveColor);
            if (!pass.textureSurface) visit(1, resolveColor);
            visit(pass.textureSurface ? scale : 1, [&](unsigned page) {
                if (pass.textureSurface && frame.uploadedPages.test(page)) {
                    const auto& producer = plan.surfaces[*pass.textureSurface];
                    if (page >= producer.frame.fbp && page < producer.colorEnd())
                        throw std::invalid_argument("GS texture mixes a live color surface with an uploaded page");
                }
                if (depthWriter[page] >= 0) {
                    // A display sprite may cross from its scaled CT32 producer
                    // into unrelated depth bytes. The sampler uses the captured
                    // CPU texel outside the producer's physical color pages.
                    if (direct && pass.textureSurface && state.prim.type == GS_PRIM_SPRITE) {
                        const auto& producer = plan.surfaces[*pass.textureSurface];
                        if (page < producer.frame.fbp || page >= producer.colorEnd()) return;
                    }
                    std::string evidence;
                    if (direct && tex.tbp0 % GSMem::BLOCKS_PER_PAGE == 0) {
                        const auto pixels = snapshot.pixels();
                        GSMem::TexturePageCache cache;
                        unsigned changed = 0;
                        unsigned words = 0;
                        for (unsigned y = 0; y < state.textureHeight; ++y) {
                            for (unsigned x = 0; x < state.textureWidth; ++x) {
                                if ((tex.tbp0 / GSMem::BLOCKS_PER_PAGE + y / 32 * tex.tbw + x / 64) % pages != page)
                                    continue;
                                const auto offset = (std::size_t(y) * state.textureWidth + x) * 4;
                                if (offset + 4 > pixels.size()) continue;
                                const auto value = GSMem::ReadTexture(cache, initialVram.data(), tex.psm,
                                                                      tex.tbp0, tex.tbw, x, y);
                                for (unsigned channel = 0; channel < 4; ++channel)
                                    changed += pixels[offset + channel] != uint8_t(value >> (8 * channel));
                                ++words;
                            }
                        }
                        evidence = ", snapshot bytes changed=" + std::to_string(changed) + "/" + std::to_string(words * 4);
                    }
                    throw std::invalid_argument("GS replay draw " + std::to_string(i) + " samples written depth page " +
                                                    std::to_string(page) + " after draw " + std::to_string(depthWriter[page]) +
                                                    " (TBP=" + std::to_string(tex.tbp0) + ", PSM=" + std::to_string(tex.psm) +
                                                    ", linear=" + std::to_string(state.linearFilter) + ", UV=" +
                                                    std::to_string(snapshot.batch.vertices[0].u) + "," + std::to_string(snapshot.batch.vertices[0].v) +
                                                    ".." + std::to_string(snapshot.batch.vertices[1].u) + "," +
                                                    std::to_string(snapshot.batch.vertices[1].v) + evidence + ")");
                }
            });
        }
        if (gsReplayDepthTest(state.context)) {
            written[pass.target] = true;
            const auto test = state.context.test;
            const bool rejectsDepthOnAlphaFail = (test & 1u) && ((test >> 1) & 7u) == 0 && ((test >> 12) & 3u) != 2;
            if (gsReplayWritesDepth(state.context) && !rejectsDepthOnAlphaFail && pass.left < pass.right && pass.top < pass.bottom) {
                const auto& surface = plan.surfaces[pass.target];
                const auto vertices = std::span(snapshot.batch.vertices).first(snapshot.batch.vertexCount);
                const double z = vertices.back().z;
                const bool flat = z >= 0 && z <= 65535 && z == std::floor(z) &&
                    (state.prim.type == GS_PRIM_SPRITE || std::all_of(vertices.begin(), vertices.end(),
                        [z](const auto& vertex) { return vertex.z == z; }));
                const uint32_t zbpBlocks = surface.depth->zbp * GSMem::BLOCKS_PER_PAGE;
                const bool fastZ16 = surface.depth->psm == GS_PSM_Z16 || surface.depth->psm == GS_PSM_Z16S;
                const bool shiftS = surface.depth->psm == GS_PSM_Z16S;
                const bool zAlwaysOrLess = ((test >> 17) & 3u) < 2;
                const uint32_t zVal = static_cast<uint32_t>(z);
                for (int y = pass.top / 64; y <= (pass.bottom - 1) / 64; ++y) {
                    for (int x = pass.left / 64; x <= (pass.right - 1) / 64; ++x) {
                        auto& writer = depthWriter.at(surface.depth->zbp + unsigned(y) * surface.frame.fbw + unsigned(x));
                        // A constant write cannot change an untouched page already holding that value.
                        bool unchanged = flat && writer < 0;
                        const int y0 = std::max(pass.top, y * 64);
                        const int y1 = std::min(pass.bottom, (y + 1) * 64);
                        const int x0 = std::max(pass.left, x * 64);
                        const int x1 = std::min(pass.right, (x + 1) * 64);
                        if (unchanged && fastZ16) {
                            const uint8_t* vramPtr = initialVram.data();
                            const uint32_t fbw = surface.frame.fbw;
                            for (int py = y0; unchanged && py < y1; ++py) {
                                for (int px = x0; px < x1; ++px) {
                                    uint16_t raw = 0;
                                    std::memcpy(&raw, vramPtr + fastAddressByteZ16(shiftS, zbpBlocks, fbw, unsigned(px), unsigned(py)), 2);
                                    if (raw != zVal && (zAlwaysOrLess || raw < zVal)) {
                                        unchanged = false;
                                        break;
                                    }
                                }
                            }
                        } else {
                            for (int py = y0; unchanged && py < y1; ++py) {
                                for (int px = x0; px < x1; ++px) {
                                    const auto initial = GSMem::ReadTexture(initialDepthCache, initialVram.data(), surface.depth->psm,
                                        zbpBlocks, surface.frame.fbw, px, py);
                                    if (initial != z && (zAlwaysOrLess || initial < z)) {
                                        unchanged = false;
                                        break;
                                    }
                                }
                            }
                        }
                        if (!unchanged) writer = int(i);
                    }
                }
            }
        }
    }
    return plan;
}

inline GsReplaySeed makeGsReplaySeed(std::span<const uint8_t> vram, const GsReplaySurface& surface) {
    const auto& source = surface.frame;
    const auto& depth = surface.depth;
    if (depth && depth->psm == GS_PSM_Z24)
        throw std::invalid_argument("CPU-backed Z24 has no GS replay framebuffer seed");
    GsReplaySeed seed{surface.width(), surface.height, {}, {}};
    const auto bytes = std::size_t(seed.width) * seed.height * 4;
    seed.color.resize(bytes);
    if (depth) seed.depth.resize(bytes);
    // Fast 8x8 block walk for CT32 color seed (1 address calc per 64 pixels).
    if (source.psm == GS_PSM_CT32 && (seed.width & 7u) == 0u && (seed.height & 7u) == 0u) {
        constexpr uint32_t kRowByteOffsets[8] = {0u, 8u, 64u, 72u, 128u, 136u, 192u, 200u};
        const size_t dstRowBytes = size_t(seed.width) * 4u;
        const uint32_t basePage = source.fbp;
        const uint32_t fbw = source.fbw;
        const uint32_t vramMask = static_cast<uint32_t>(GSMem::MEMORY_SIZE - 4u);
        const uint8_t* vramPtr = vram.data();
        uint8_t* dstBase = seed.color.data();
        for (uint32_t y = 0; y < seed.height; y += 8u) {
            const uint32_t pageY = basePage + (y >> 5u) * fbw;
            const auto& blkRow = kGsBlockTableC32[(y >> 3u) & 3u];
            uint8_t* rowDstBase = dstBase + size_t(y) * dstRowBytes;
            for (uint32_t x = 0; x < seed.width; x += 8u) {
                const uint32_t page = pageY + (x >> 6u);
                const uint32_t blockId = blkRow[(x >> 3u) & 7u];
                const uint32_t blockByteAddr = (((page << 11u) + (blockId << 6u)) << 2u) & vramMask;
                const uint8_t* blkSrc = vramPtr + blockByteAddr;
                uint8_t* d = rowDstBase + size_t(x) * 4u;
                for (unsigned ry = 0; ry < 8u; ++ry) {
                    const uint8_t* s = blkSrc + kRowByteOffsets[ry];
                    std::memcpy(d + 0,  s + 0,  8);
                    std::memcpy(d + 8,  s + 16, 8);
                    std::memcpy(d + 16, s + 32, 8);
                    std::memcpy(d + 24, s + 48, 8);
                    d += dstRowBytes;
                }
            }
        }
        if (depth) {
            const bool fastZ16 = depth->psm == GS_PSM_Z16 || depth->psm == GS_PSM_Z16S;
            const bool shiftS = depth->psm == GS_PSM_Z16S;
            const uint32_t zBase = depth->zbp * GSMem::BLOCKS_PER_PAGE;
            uint8_t* zDst = seed.depth.data();
            if (fastZ16) {
                for (uint32_t y = 0; y < seed.height; ++y) {
                    for (uint32_t x = 0; x < seed.width; ++x) {
                        const uint32_t addr = fastAddressByteZ16(shiftS, zBase, fbw, x, y);
                        const std::size_t idx = (std::size_t(y) * seed.width + x) * 4u;
                        zDst[idx] = vramPtr[addr];
                        zDst[idx + 1] = vramPtr[addr + 1];
                    }
                }
            } else {
                GSMem::TexturePageCache depthCache;
                for (uint32_t y = 0; y < seed.height; ++y) {
                    for (uint32_t x = 0; x < seed.width; ++x) {
                        const auto z = GSMem::ReadTexture(depthCache, vramPtr, depth->psm, zBase, fbw, x, y);
                        const std::size_t idx = (std::size_t(y) * seed.width + x) * 4u;
                        zDst[idx] = uint8_t(z);
                        zDst[idx + 1] = uint8_t(z >> 8);
                    }
                }
            }
        }
        return seed;
    }
    GSMem::TexturePageCache colorCache, depthCache;
    // The seed owns an immutable VRAM snapshot. A direct swizzled read can
    // supply the same bytes without copying a texture-cache page.
    const auto read = [&](GSMem::TexturePageCache& cache, uint32_t psm, uint32_t page, uint32_t x, uint32_t y) {
        const auto base = page * GSMem::BLOCKS_PER_PAGE;
        if (const auto pixel = fastReadFrameOrDepth(vram.data(), psm, base, source.fbw, x, y))
            return *pixel;
        return GSMem::ReadTexture(cache, vram.data(), psm, base, source.fbw, x, y);
    };
    for (uint32_t y = 0; y < seed.height; ++y) {
        for (uint32_t x = 0; x < seed.width; ++x) {
            const auto index = (std::size_t(y) * seed.width + x) * 4;
            const auto color = read(colorCache, source.psm, source.fbp, x, y);
            for (unsigned channel = 0; channel < 4; ++channel) seed.color[index + channel] = uint8_t(color >> (channel * 8));
            if (depth) {
                const auto z = read(depthCache, depth->psm, depth->zbp, x, y);
                seed.depth[index] = uint8_t(z);
                seed.depth[index + 1] = uint8_t(z >> 8);
            }
        }
    }
    return seed;
}

struct GsVBlankInterval {
    GsReplayFrame frame;
    GSPresentationRequest request;
    std::shared_ptr<const GsVBlankVram> finalVram;
    const void* backend{};
    uint64_t session{};
    bool wideFieldCopy{};
};

struct GsVBlankStats {
    uint64_t superseded{};
    uint64_t backendReplacements{};
    std::array<uint64_t, 4> rejected{};
    std::array<std::pair<uint64_t, uint64_t>, 4> firstRejectedTicks{};
    std::array<uint64_t, 3> budgetFailures{};
    uint64_t packedIntervals{}, compactImages{}, compactSavings{}, expandedAboveBudget{};
    uint64_t firstExpandedTick{}, firstStoredBytes{}, firstExpandedBytes{};
    std::array<std::optional<GsCaptureBudgetFailure>, 3> firstBudgetFailures{};
    uint64_t boundaryVramBytes{}, leadingVramBytes{}, sharedBoundaries{}, unchangedEmptyIntervals{};
    uint64_t clippedDraws{}, clippedTexturedDraws{};

    uint64_t rejectionCount() const noexcept { return rejected[1] + rejected[2] + rejected[3]; }
};

inline bool gsGpuPrimaryRequested() noexcept {
    static const bool enabled = [] {
        const char* value = std::getenv("DRAKENGARD_GPU_PRIMARY");
        return value && std::string_view(value) == "1";
    }();
    return enabled;
}

inline std::atomic<bool> gsGpuPrimaryArmed{false};

// Both boundary sources hold the CPU backend lock. One-shot export uses the
// display latch; live capture closes on the EE producer before it publishes VBlank.
class GsFrameReplayCapture;
extern GsFrameReplayCapture gsFrameReplayCapture;

class GsFrameReplayCapture {
public:
    using Clock = std::chrono::steady_clock;
    bool arm(std::size_t drawBudgetBytes, bool continuous = false) {
        return start(drawBudgetBytes, continuous, false);
    }

    bool armVBlank(std::size_t drawBudgetBytes, unsigned scale=0) {
        if (this != &gsFrameReplayCapture) return start(drawBudgetBytes,true,true);
        return GsCpuDrawFifo::beginSession([&]{return start(drawBudgetBytes,true,true);},scale);
    }
    bool active() const noexcept { return armed.load(std::memory_order_acquire); }
    bool ownsVBlank(const void* backend) const noexcept {
        return backend && producerBackend.load(std::memory_order_acquire) == backend;
    }
    bool intervalSkipsCpuDraw() const noexcept {
        return intervalSkipCpuDraw.load(std::memory_order_acquire);
    }
    bool vblankActive() const noexcept { return producer.load(std::memory_order_acquire); }

    static thread_local inline bool batchLocked = false;
    void lockBatch() { mutex.lock(); batchLocked = true; }
    void unlockBatch() noexcept { batchLocked = false; mutex.unlock(); }

    template<class Snapshot>
    void draw(const void* backend, const GSPrimitiveBatch& batch, Snapshot snapshot,
              std::span<const uint8_t> vram = {},
              const GSMem::TexturePageCache* textureCache = nullptr) {
        if (!active()) return;
        std::unique_lock lock(mutex, std::defer_lock);
        if (!batchLocked) lock.lock();
        if (owner != backend) return;
        const std::size_t drawIndex = frame.draws.size();
        const uint64_t timingScale = (drawIndex & 15u) == 7u ? 16u : (drawIndex == 0u ? 1u : 0u);
        const auto started = timingScale ? Clock::now() : Clock::time_point{};
        submitStarted = started;
        if (!sawDraw && leadingVramWrite) {
            if (vram.size() == intervalVramSize) {
                const auto tv0 = Clock::now();
                frame.sharedInitialVram.reset();
                frame.initialVram.assign(vram.begin(), vram.end());
                if (producer) vblankCounters.leadingVramBytes += vram.size();
                captureLeadVramNs += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - tv0).count();
            } else
                reject(GsReplayFrame::Status::VramWrite);
            leadingVramWrite = false;
        }
        sawDraw = true;
        if (frame.status != GsReplayFrame::Status::Complete) return;
        if (remaining < sizeof(GsTextureSnapshot)) {
            rejectBudget(GsCaptureBudgetFailure::Source::Draw, sizeof(GsTextureSnapshot));
            return;
        }
        if (producer && gsReplayOutsideScissor(batch)) {
            // Keep the batch and its ordinal for writes between draws. The CPU
            // raster, cache invalidation and any independent caller probe still run.
            remaining -= sizeof(GsTextureSnapshot);
            ++vblankCounters.clippedDraws;
            vblankCounters.clippedTexturedDraws += batch.state.prim.tme;
            frame.draws.emplace_back(batch, GsTextureSnapshot::Status::OutsideScissor,
                                     std::shared_ptr<const std::vector<uint8_t>>{});
            if (timingScale) frame.captureTime += (Clock::now() - started) * timingScale;
            return;
        }
        const auto ts0 = timingScale ? Clock::now() : Clock::time_point{};
        auto draw = [&] {
            const GsActiveCaptureVramScope vramScope(vram, textureCache);
            return snapshot();
        }();
        if (timingScale)
            captureSnapNs += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - ts0).count() * timingScale;
        std::size_t bytes = sizeof(GsTextureSnapshot);
        if (draw.rgba) {
            const auto& state = batch.state;
            const uint64_t key = state.context.tex0.tbp0 | (uint64_t(state.textureWidth) << 16) |
                                 (uint64_t(state.textureHeight) << 32) | (uint64_t(draw.encoding) << 48);
            const auto* rawPtr = draw.rgba.get();
            const std::size_t slot = (reinterpret_cast<std::uintptr_t>(rawPtr) >> 6u) & 15u;
            if (texPtrCache[slot].key == key && texPtrCache[slot].ptr == rawPtr) {
                // Fast direct-mapped pointer hit: identical shared_ptr already recorded in this frame
            } else {
                const auto [first, last] = textures.equal_range(key);
                auto same = std::find_if(first, last, [&](const auto& candidate) {
                    return candidate.second.pixels.get() == rawPtr;
                });
                if (same != last) {
                    draw.rgba = same->second.pixels;
                    texPtrCache[slot] = {key, draw.rgba.get()};
                } else {
                    const uint64_t byteHash = hashReplayTextureBytes(*draw.rgba);
                    same = std::find_if(first, last, [&](const auto& candidate) {
                        return candidate.second.byteHash == byteHash &&
                               candidate.second.pixels->size() == draw.rgba->size() &&
                               *candidate.second.pixels == *draw.rgba;
                    });
                    if (same != last) {
                        draw.rgba = same->second.pixels;
                        texPtrCache[slot] = {key, draw.rgba.get()};
                    } else {
                        bytes += draw.rgba->size();
                        if (bytes <= remaining) {
                            textures.emplace(key, CapturedTexture{draw.rgba, byteHash, state.context.tex0.psm});
                            texPtrCache[slot] = {key, draw.rgba.get()};
                            if (draw.encoding != GsSnapshotEncoding::Rgba &&
                                draw.status == GsTextureSnapshot::Status::Decoded && draw.rgba) {
                                ++compactImages;
                                compactSavings += std::size_t(state.textureWidth) * state.textureHeight * 4 - draw.rgba->size();
                            }
                        }
                    }
                }
            }
        }
        if (bytes > remaining) {
            rejectBudget(GsCaptureBudgetFailure::Source::Texture, bytes, &batch.state);
            return;
        }
        remaining -= bytes;
        if constexpr (std::is_same_v<decltype(draw), GsSnapshotCache::SnapshotPayload>) {
            frame.draws.emplace_back(batch, draw.status, std::move(draw.rgba), draw.matchesVram, draw.encoding);
        } else {
            frame.draws.push_back(std::move(draw));
        }
        if (timingScale) frame.captureTime += (Clock::now() - started) * timingScale;
    }

    void recordCpuDraw(const void* backend, Clock::time_point drawStart, Clock::time_point end,
                       uint64_t scaleFactor = 1, const GSPrimitiveBatch* batch = nullptr) {
        std::unique_lock lock(mutex, std::defer_lock);
        if (!batchLocked) lock.lock();
        if (owner != backend || frame.status != GsReplayFrame::Status::Complete) return;
        if (drawStart != Clock::time_point{}) {
            frame.cpuDrawTime += (end - drawStart) * scaleFactor;
            if (producer && submitStarted != Clock::time_point{})
                frame.drawOverlap.submit(submitStarted, end);
            else if (producer)
                ++frame.drawOverlap.commands;
        } else if (producer) {
            ++frame.drawOverlap.commands;
        }
        if (batch && batch->state.context.frame.fbw < 8u) {
            ++auxCpuDraws;
            const auto ptype = batch->state.prim.type;
            if (ptype == GS_PRIM_SPRITE) ++auxCpuSprites;
            else if (ptype >= GS_PRIM_TRIANGLE && ptype <= GS_PRIM_TRIFAN) ++auxCpuTris;
            if (batch->state.prim.tme) ++auxCpuTme;
            if (batch->state.context.zbuf.psm == GS_PSM_Z24) ++auxCpuZ24;
        }
        submitStarted = {};
    }

    struct AuxCpuDrawStats { uint64_t total{}, tris{}, sprites{}, tme{}, z24{}; };
    AuxCpuDrawStats takeAuxCpuDrawStats() {
        std::lock_guard lock(mutex);
        AuxCpuDrawStats out{auxCpuDraws, auxCpuTris, auxCpuSprites, auxCpuTme, auxCpuZ24};
        auxCpuDraws = auxCpuTris = auxCpuSprites = auxCpuTme = auxCpuZ24 = 0;
        return out;
    }

    void guestFence(const void* backend, GsDrawFence reason) {
        if (!vblankActive()) return;
        std::lock_guard lock(mutex);
        if (owner && owner == backend && frame.status == GsReplayFrame::Status::Complete)
            frame.drawOverlap.fence(reason, Clock::now());
    }

    void vramWrite(const void* backend) {
        gsSnapshotCache.onVramWriteAll(backend);
        if (!active()) return;
        std::unique_lock lock(mutex, std::defer_lock);
        if (!batchLocked) lock.lock();
        if (owner != backend) return;
        if (sawDraw) reject(GsReplayFrame::Status::VramWrite);
        else leadingVramWrite = true;
    }

    // The per-draw texture snapshots already include completed uploads. Mark
    // their physical destination pages to detect writes into GPU attachments.
    void imageUpload(const void* backend, const GSTransferCommand& transfer, uint32_t firstPixel,
                     std::span<const uint8_t> data) {
        gsSnapshotCache.onImageUpload(backend, transfer, firstPixel, data);
        if (!active()) return;
        std::unique_lock lock(mutex, std::defer_lock);
        if (!batchLocked) lock.lock();
        if (owner != backend || frame.status != GsReplayFrame::Status::Complete) return;
        if (!sawDraw) {
            leadingVramWrite = true;
            return;
        }
        const auto& dst = transfer.bitbltbuf;
        const auto psm = static_cast<GSMem::PixelStorageMode>(dst.dpsm);
        if (psm == GSMem::C32 || psm == GSMem::C24) {
            const uint32_t total = uint32_t(transfer.trxreg.rrw) * transfer.trxreg.rrh;
            if (firstPixel >= total) return;
            const unsigned channels = psm == GSMem::C24 ? 3u : 4u;
            const auto bytes = std::min<std::size_t>(data.size() / channels, total - firstPixel) * channels;
            if (!bytes) return;
            if (bytes + sizeof(GsReplayFrame::ColorUpload) > remaining) {
                rejectBudget(GsCaptureBudgetFailure::Source::Upload, bytes + sizeof(GsReplayFrame::ColorUpload));
                return;
            }
            remaining -= bytes + sizeof(GsReplayFrame::ColorUpload);
            frame.colorUploads.push_back({frame.draws.size(), transfer, firstPixel, {data.begin(), data.begin() + bytes}});
            return;
        }
        if (!frame.firstOtherUpload) frame.firstOtherUpload = transfer;
        unsigned width = 64, height = 32;
        switch (psm) {
        case GSMem::C32: case GSMem::C24: case GSMem::Z32: case GSMem::Z24:
        case GSMem::P8H: case GSMem::P4HL: case GSMem::P4HH: break;
        case GSMem::C16: case GSMem::C16S: case GSMem::Z16: case GSMem::Z16S: height = 64; break;
        case GSMem::P8: width = 128; height = 64; break;
        case GSMem::P4: width = 128; height = 128; break;
        default: reject(GsReplayFrame::Status::VramWrite); return;
        }
        if (!transfer.trxreg.rrw || !transfer.trxreg.rrh) return;
        if (psm == GSMem::P4) {
            const unsigned rowWidth = transfer.trxreg.rrw;
            const unsigned total = rowWidth * transfer.trxreg.rrh;
            if (firstPixel >= total) return;
            const auto count = std::min<std::size_t>(data.size() * 2, total - firstPixel);
            const unsigned stride = std::max<unsigned>(dst.dbw, 1) / 2;
            for (std::size_t pixel = firstPixel, end = pixel + count; pixel < end;) {
                const unsigned x = transfer.trxpos.dsax + unsigned(pixel % rowWidth);
                const unsigned y = transfer.trxpos.dsay + unsigned(pixel / rowWidth);
                const auto length = std::min({end - pixel, std::size_t(rowWidth - pixel % rowWidth),
                                              std::size_t(32 - x % 32)});
                const unsigned block = (dst.dbp % GSMem::BLOCKS_PER_PAGE) +
                                       GSPSMT4::blockTable4[(y / 16) % 8][(x / 32) % 4];
                const unsigned page = dst.dbp / GSMem::BLOCKS_PER_PAGE + y / 128 * stride + x / 128 +
                                      block / GSMem::BLOCKS_PER_PAGE;
                frame.uploadedPages.set(page % GsReplayFrame::PageCount);
                pixel += length;
            }
            return;
        }
        const unsigned startX = transfer.trxpos.dsax, startY = transfer.trxpos.dsay;
        const unsigned endX = startX + transfer.trxreg.rrw - 1, endY = startY + transfer.trxreg.rrh - 1;
        const unsigned stride = std::max<unsigned>(dst.dbw, 1u) * 64 / width;
        // Account for block-aligned bases that straddle two physical pages.
        for (unsigned y = startY / height; y <= endY / height; ++y) {
            for (unsigned x = startX / width; x <= endX / width; ++x) {
                const auto page = dst.dbp / GSMem::BLOCKS_PER_PAGE + y * stride + x;
                frame.uploadedPages.set(page % GsReplayFrame::PageCount);
                if (dst.dbp % GSMem::BLOCKS_PER_PAGE) frame.uploadedPages.set((page + 1) % GsReplayFrame::PageCount);
            }
        }
    }

    std::optional<GsReplayFrame> boundary(const void* backend, uint64_t tick, std::span<const uint8_t> vram,
                                          bool displayConfigured) {
        if (!active() || vram.empty()) return {};
        std::lock_guard lock(mutex);
        if (!armed || producer || finishing) return {};
        auto completed = closeInterval(backend, tick, vram, displayConfigured);
        finishing = completed.has_value();
        return completed;
    }

    void closeVBlank(const void* backend, const GSPresentationRequest& request,
                     std::span<const uint8_t> vram, bool displayConfigured, bool wideFieldCopy = false) {
        std::lock_guard lock(mutex);
        if (!producer || vram.empty() || (owner && (owner != backend || frame.startTick == request.vsyncTick))) return;
        if (owner) frame.drawOverlap.fence(GsDrawFence::VBlank, Clock::now());
        if (pending) {
            ++vblankCounters.superseded;
            pending.reset();
        }
        std::shared_ptr<const GsVBlankVram> image;
        if (displayConfigured || (owner && sawDraw)) {
            if (owner && !sawDraw && !leadingVramWrite && frame.sharedInitialVram &&
                frame.sharedInitialVram->bytes().size() == vram.size()) {
                image = frame.sharedInitialVram;
                ++vblankCounters.unchangedEmptyIntervals;
            } else {
                image = std::make_shared<GsVBlankVram>(vram);
                vblankCounters.boundaryVramBytes += vram.size();
            }
        }
        auto completed = closeInterval(backend, request.vsyncTick, vram, displayConfigured, image);
        if (!completed) return;
        const auto status = static_cast<std::size_t>(completed->status);
        if (status && !vblankCounters.rejected[status]++)
            vblankCounters.firstRejectedTicks[status] = {completed->startTick, completed->endTick};
        if (const auto& failure = completed->budgetFailure) {
            const auto source = static_cast<unsigned>(failure->source);
            if (!vblankCounters.budgetFailures[source]++) vblankCounters.firstBudgetFailures[source] = *failure;
        }
        if (displayConfigured) ++vblankCounters.sharedBoundaries;
        pending.emplace(GsVBlankInterval{std::move(*completed), request, std::move(image), backend, session, wideFieldCopy});
    }

    std::optional<GsVBlankInterval> takeVBlank(const void* backend) {
        std::lock_guard lock(mutex);
        if (!pending || pending->backend != backend) return {};
        return std::exchange(pending, std::nullopt);
    }

    void publishVBlankScanout(uint64_t capturedSession, GsReplayFrame finished) {
        std::lock_guard lock(mutex);
        if (producer && session == capturedSession) ready.emplace(std::move(finished));
    }

    void detachVBlankBackend(const void* backend) {
        std::lock_guard lock(mutex);
        if (!producer || owner != backend) return;
        ++session;
        ++vblankCounters.backendReplacements;
        pending.reset();
        ready.reset();
        beginInterval(nullptr,0,{},false);
    }
    std::pair<uint64_t, uint64_t> takeCaptureSubNs() {
        std::lock_guard lock(mutex);
        auto out = std::make_pair(captureLeadVramNs, captureSnapNs);
        captureLeadVramNs = 0;
        captureSnapNs = 0;
        return out;
    }

    GsVBlankStats vblankStats() {
        std::lock_guard lock(mutex);
        return vblankCounters;
    }

    void publish(GsReplayFrame finished) {
        std::lock_guard lock(mutex);
        if (!finishing) return;
        ready.emplace(std::move(finished));
        finishing = false;
        if (!rolling) armed.store(false, std::memory_order_release);
    }

    std::optional<GsReplayFrame> take() {
        std::lock_guard lock(mutex);
        return std::exchange(ready, std::nullopt);
    }

    void stop() {
        const auto discard=[&] {
            std::lock_guard lock(mutex);
            armed.store(false, std::memory_order_release);
            producer.store(false, std::memory_order_release);
            finishing = false;
            beginInterval(nullptr, 0, {}, false);
            ready.reset();
            pending.reset();
        };
        if (this == &gsFrameReplayCapture) GsCpuDrawFifo::closeSession(discard);
        else discard();
    }

private:
    bool start(std::size_t drawBudgetBytes, bool continuous, bool atVBlank) {
        std::lock_guard lock(mutex);
        if (!drawBudgetBytes || armed || ready) return false;
        budget = drawBudgetBytes;
        rolling = continuous;
        vblankCounters = {};
        ++session;
        producer.store(atVBlank, std::memory_order_release);
        armed.store(true, std::memory_order_release);
        return true;
    }

    std::optional<GsReplayFrame> closeInterval(const void* backend, uint64_t tick,
                                              std::span<const uint8_t> vram, bool displayConfigured,
                                              std::shared_ptr<const GsVBlankVram> image = {}) {
        if (owner && (owner != backend || tick == frame.startTick)) return {};
        if (!owner || !sawDraw) {
            beginInterval(backend, tick, vram, displayConfigured, std::move(image));
            return {};
        }
        if (tick < frame.startTick || tick - frame.startTick != 1)
            reject(GsReplayFrame::Status::Discontinuous);
        frame.endTick = tick;
        if (producer && frame.status == GsReplayFrame::Status::Complete && compactImages) {
            ++vblankCounters.packedIntervals;
            vblankCounters.compactImages += compactImages;
            vblankCounters.compactSavings += compactSavings;
            if (compactSavings > remaining && !vblankCounters.expandedAboveBudget++) {
                vblankCounters.firstExpandedTick = frame.startTick;
                vblankCounters.firstStoredBytes = budget - remaining;
                vblankCounters.firstExpandedBytes = budget - remaining + compactSavings;
            }
        }
        auto completed = std::move(frame);
        beginInterval(backend, tick, vram, rolling && displayConfigured, std::move(image));
        // Consecutive VBlanks usually carry similar draw counts. Allow a small
        // increase without moving the whole list again on the last few draws.
        if (owner && producer && completed.status == GsReplayFrame::Status::Complete) {
            const auto count = completed.draws.size();
            frame.draws.reserve(std::min(count + count / 8, budget / sizeof(GsTextureSnapshot)));
        }
        return completed;
    }

    void beginInterval(const void* backend, uint64_t tick, std::span<const uint8_t> vram,
                       bool displayConfigured, std::shared_ptr<const GsVBlankVram> image = {}) {
        frame = {};
        submitStarted = {};
        textures.clear();
        texPtrCache = {};
        sawDraw = false;
        leadingVramWrite = false;
        owner = displayConfigured ? backend : nullptr;
        producerBackend.store(producer ? owner : nullptr, std::memory_order_release);
        const bool skipCpu = owner != nullptr && producer && gsGpuPrimaryRequested() &&
                             gsGpuPrimaryArmed.load(std::memory_order_acquire);
        intervalSkipCpuDraw.store(skipCpu, std::memory_order_release);
        frame.cpuDrawsSkipped = skipCpu;
        remaining = budget;
        compactImages = compactSavings = 0;
        intervalVramSize = vram.size();
        if (!owner) return;
        frame.startTick = tick;
        frame.pairCpuPixels = !rolling;
        if (image) frame.sharedInitialVram = std::move(image);
        else frame.initialVram.assign(vram.begin(), vram.end());
    }

    void rejectBudget(GsCaptureBudgetFailure::Source source, std::size_t required,
                      const GSDrawState* requested = nullptr) {
        if (producer) {
            auto& failure = frame.budgetFailure.emplace();
            failure.source = source;
            if (!vblankCounters.budgetFailures[static_cast<unsigned>(source)]) {
                failure.tick = frame.startTick;
                failure.required = required;
                failure.remaining = remaining;
                failure.draws = frame.draws.size();
                failure.textures = textures.size();
                failure.uploads = frame.colorUploads.size();
                failure.drawBytes = failure.draws * sizeof(GsTextureSnapshot);
                for (const auto& upload : frame.colorUploads)
                    failure.uploadBytes += sizeof(GsReplayFrame::ColorUpload) + upload.pixels.size();
                failure.textureBytes = budget - remaining - failure.drawBytes - failure.uploadBytes;
                if (requested) {
                    failure.requestedPsm = requested->context.tex0.psm;
                    failure.requestedTbp = requested->context.tex0.tbp0;
                    failure.requestedWidth = requested->textureWidth;
                    failure.requestedHeight = requested->textureHeight;
                }
                std::unordered_set<const std::vector<uint8_t>*> allocations;
                for (const auto& [key, asset] : textures) {
                    const auto group = asset.firstPsm == GS_PSM_CT32 ? 0 : asset.firstPsm == GS_PSM_T8 ? 1 :
                                       asset.firstPsm == GS_PSM_T4 ? 2 : 3;
                    failure.bytesByPsm[group] += asset.pixels->size();
                    if (key >> 48) failure.compactBytes += asset.pixels->size();
                    if (allocations.insert(asset.pixels.get()).second)
                        failure.uniqueTextureCapacity += asset.pixels->capacity();
                }
            }
        }
        reject(GsReplayFrame::Status::BudgetExceeded);
    }

    void reject(GsReplayFrame::Status reason) {
        if (frame.status != GsReplayFrame::Status::Complete) return;
        frame.status = reason;
        frame.draws.clear();
        frame.colorUploads.clear();
        frame.initialVram.clear();
        frame.sharedInitialVram.reset();
        textures.clear();
        texPtrCache = {};
    }

    std::mutex mutex;
    uint64_t captureLeadVramNs = 0;
    uint64_t captureSnapNs = 0;
    uint64_t auxCpuDraws = 0, auxCpuTris = 0, auxCpuSprites = 0, auxCpuTme = 0, auxCpuZ24 = 0;
    struct TexPtrSlot { uint64_t key{}; const std::vector<uint8_t>* ptr{}; };
    std::array<TexPtrSlot, 16> texPtrCache{};
    std::atomic<bool> armed = false;
    std::atomic<bool> producer = false;
    uint64_t session{};
    GsVBlankStats vblankCounters;
    std::optional<GsVBlankInterval> pending;
    bool finishing = false;
    bool sawDraw = false;
    bool leadingVramWrite = false;
    bool rolling = false;
    const void* owner = nullptr;
    std::atomic<const void*> producerBackend{nullptr};
    std::atomic<bool> intervalSkipCpuDraw{false};
    Clock::time_point submitStarted{};
    std::size_t remaining{}, budget{}, intervalVramSize{}, compactImages{}, compactSavings{};
    GsReplayFrame frame;
    static uint64_t hashReplayTextureBytes(std::span<const uint8_t> bytes) noexcept {
        uint64_t h = 0xcbf29ce484222325ull ^ bytes.size();
        constexpr uint64_t kMul = 0x100000001b3ull;
        const std::size_t n = bytes.size();
        std::size_t off = 0;
        for (; off + 8 <= n; off += 8) {
            uint64_t w;
            std::memcpy(&w, bytes.data() + off, 8);
            h = (h ^ w) * kMul;
        }
        for (; off < n; ++off) {
            h = (h ^ bytes[off]) * kMul;
        }
        return h;
    }

    struct CapturedTexture {
        std::shared_ptr<const std::vector<uint8_t>> pixels;
        uint64_t byteHash{};
        uint8_t firstPsm;
    };
    std::unordered_multimap<uint64_t, CapturedTexture> textures;
    std::optional<GsReplayFrame> ready;
};

inline GsFrameReplayCapture gsFrameReplayCapture;

inline bool gsShouldSkipCpuDraw(bool ownsVBlank) noexcept {
    return ownsVBlank && gsGpuPrimaryRequested() &&
           gsFrameReplayCapture.intervalSkipsCpuDraw();
}

// Populated only by PresentFromLocalMemory on the presentation thread.
inline thread_local GsReplayScanout* gsReplayScanout = nullptr;

}
