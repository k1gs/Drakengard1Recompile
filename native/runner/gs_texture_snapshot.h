#pragma once

#include "runtime/gs/gs_types.h"
#include "gs_indexed_snapshot.h"
#include <functional>
#include <stdexcept>
#include <type_traits>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace drakengard {

enum class GsSnapshotEncoding : uint8_t { Rgba, Palette4, Palette8 };

struct GsSnapshotStorageKey {
    const std::vector<uint8_t>* storage{};
    uint16_t width{}, height{};
    GsSnapshotEncoding encoding{};
    bool operator==(const GsSnapshotStorageKey&) const = default;
};

struct GsSnapshotStorageHash {
    std::size_t operator()(const GsSnapshotStorageKey& key) const noexcept {
        auto shape = uint64_t(key.width) | (uint64_t(key.height) << 16) | (uint64_t(key.encoding) << 32);
        const auto p = std::hash<const void*>{}(key.storage);
        return p ^ (std::hash<uint64_t>{}(shape) + 0x9e3779b9u + (p << 6) + (p >> 2));
    }
};

inline GsSnapshotEncoding gsLiveTextureEncoding(const GSDrawState& state, bool compact) {
    if (!compact || !state.prim.tme) return GsSnapshotEncoding::Rgba;
    const unsigned psm = state.context.tex0.psm;
    if (psm != GS_PSM_T4 && psm != GS_PSM_T8) return GsSnapshotEncoding::Rgba;
    if (!std::has_single_bit(state.textureWidth) || !std::has_single_bit(state.textureHeight) ||
        state.textureWidth > 1024 || state.textureHeight > 1024) return GsSnapshotEncoding::Rgba;
    const std::size_t count = std::size_t(state.textureWidth) * state.textureHeight;
    const auto bits = psm == GS_PSM_T4 ? gsIndexedSnapshot::Bits::Four : gsIndexedSnapshot::Bits::Eight;
    const auto size = gsIndexedSnapshot::packedBytes(count, bits);
    if (!size || size >= count * 4) return GsSnapshotEncoding::Rgba;
    return psm == GS_PSM_T4 ? GsSnapshotEncoding::Palette4 : GsSnapshotEncoding::Palette8;
}

struct GsTextureSnapshot {
    enum class Status { Untextured, Decoded, Unsupported, OutsideScissor };
    GSPrimitiveBatch batch;
    Status status;
    std::shared_ptr<const std::vector<uint8_t>> rgba; // Immutable contiguous payload; encoding describes its row-major pixels.
    bool matchesVram = false;
    GsSnapshotEncoding encoding = GsSnapshotEncoding::Rgba;

    GsSnapshotStorageKey storageKey() const noexcept {
        return {rgba.get(), batch.state.textureWidth, batch.state.textureHeight, encoding};
    }
    std::span<const uint8_t> storedBytes() const noexcept {
        return rgba ? std::span<const uint8_t>(*rgba) : std::span<const uint8_t>{};
    }
    bool validTexturePayload() const noexcept {
        const auto& s = batch.state;
        if (!s.prim.tme) return status == Status::Untextured && storedBytes().empty() && encoding == GsSnapshotEncoding::Rgba;
        if (status != Status::Decoded || !rgba || !s.textureWidth || !s.textureHeight ||
            s.textureWidth > 1024 || s.textureHeight > 1024) return false;
        const auto count = std::size_t(s.textureWidth) * s.textureHeight;
        if (encoding == GsSnapshotEncoding::Rgba) return rgba->size() == count * 4;
        if (matchesVram || gsLiveTextureEncoding(s, true) != encoding) return false;
        const bool four = encoding == GsSnapshotEncoding::Palette4;
        const auto bits = four ? gsIndexedSnapshot::Bits::Four : gsIndexedSnapshot::Bits::Eight;
        return rgba->size() == gsIndexedSnapshot::packedBytes(count, bits) &&
               !(four && (count & 1) && (rgba->back() & 0xf0));
    }
    std::span<const uint8_t> decodedPixels(std::vector<uint8_t>& scratch) const {
        if (!validTexturePayload()) throw std::invalid_argument("Invalid GS texture snapshot payload");
        if (encoding == GsSnapshotEncoding::Rgba) return storedBytes();
        const auto& state = batch.state;
        scratch.resize(std::size_t(state.textureWidth) * state.textureHeight * 4);
        const auto bits = encoding == GsSnapshotEncoding::Palette4 ? gsIndexedSnapshot::Bits::Four : gsIndexedSnapshot::Bits::Eight;
        if (!gsIndexedSnapshot::unpack(storedBytes(), bits, scratch)) throw std::invalid_argument("Invalid indexed GS texture snapshot");
        return scratch;
    }

    // Only direct CT32 depth diagnostics and independent raw probes use this accessor.
    std::span<const uint8_t> pixels() const noexcept {
        return encoding == GsSnapshotEncoding::Rgba ? storedBytes() : std::span<const uint8_t>{};
    }
};

// Opt in on the GS submission thread. The sink runs under the backend lock
// and may retain the snapshot, but must not call back into GS or do GL work.
class GsTextureSnapshotScope {
public:
    using Sink = void (*)(void*, GsTextureSnapshot&&);

    GsTextureSnapshotScope(Sink sink, void* context) noexcept
        : sink(sink), context(context), previous(std::exchange(active, this)) {}
    ~GsTextureSnapshotScope() { active = previous; }
    GsTextureSnapshotScope(const GsTextureSnapshotScope&) = delete;
    GsTextureSnapshotScope& operator=(const GsTextureSnapshotScope&) = delete;

    static inline thread_local const GsTextureSnapshotScope* active = nullptr;

    void submit(GsTextureSnapshot&& snapshot) const { sink(context, std::move(snapshot)); }

private:
    Sink sink;
    void* context;
    const GsTextureSnapshotScope* previous;
};

template<class TextureCache, class Sample, class Lookup>
GsTextureSnapshot snapshotGsTexture(const GSPrimitiveBatch& batch, const TextureCache& cache,
                                   const uint8_t* vram, Sample sample, GsSnapshotEncoding encoding, Lookup lookup) {
    using Status = GsTextureSnapshot::Status;
    GsTextureSnapshot result{batch, Status::Untextured, {}};
    if (!batch.state.prim.tme) return result;

    const auto& state = batch.state;
    const auto& tex = state.context.tex0;
    const bool direct = tex.psm == GS_PSM_CT32 || tex.psm == GS_PSM_CT24;
    const bool indexed = tex.psm == GS_PSM_T4 || tex.psm == GS_PSM_T8;
    const bool paletteSupported = tex.cpsm == GS_PSM_CT32 || tex.cpsm == GS_PSM_CT24 ||
                                  tex.cpsm == GS_PSM_CT16 || tex.cpsm == GS_PSM_CT16S;
    const auto width = state.textureWidth;
    const auto height = state.textureHeight;
    if ((!direct && !(indexed && paletteSupported)) || ((state.context.tex1 >> 2) & 7) ||
        !std::has_single_bit(width) || !std::has_single_bit(height) || width > 1024 || height > 1024) {
        result.status = Status::Unsupported;
        return result;
    }


    // Submit holds the VRAM lock. Only the first page can contain stale
    // texels: a miss replaces the single cached page with current VRAM.
    // Avoid copying the 8 KB TexturePageCache when the cache is not holding a stale page.
    constexpr auto pageMask = uint32_t(TextureCache::kPageSize - 1);
    const uint8_t* firstPage = nullptr;
    uint32_t firstPageBase = 0;
    bool leftFirstPage = false;
    thread_local TextureCache snapshotCache;
    bool snapshotCacheCopied = false;
    const auto readCached = [&](uint32_t address) -> const uint8_t* {
        const auto page = address & ~pageMask;
        if (!firstPage) {
            firstPageBase = page;
            if (!snapshotCacheCopied) {
                snapshotCache = cache;
                snapshotCacheCopied = true;
            }
            firstPage = snapshotCache.Resolve(vram, page);
            if (firstPage == vram + page || std::memcmp(firstPage, vram + page, TextureCache::kPageSize) == 0) {
                leftFirstPage = true;
                return vram + address;
            }
        }
        leftFirstPage |= page != firstPageBase;
        return leftFirstPage ? vram + address : firstPage + (address & pageMask);
    };
    if constexpr (!std::is_same_v<Lookup, std::nullptr_t>) {
        if (encoding != GsSnapshotEncoding::Rgba) {
            const auto bits = encoding == GsSnapshotEncoding::Palette4 ? gsIndexedSnapshot::Bits::Four : gsIndexedSnapshot::Bits::Eight;
            const auto shift = std::countr_zero(width);
            auto stored = gsIndexedSnapshot::capture(std::size_t(width) * height, bits, [&](std::size_t i) {
                return sample(unsigned(i) & (width - 1), unsigned(i) >> shift, readCached, false).first;
            }, lookup);
            if (!stored) {
                result.status = Status::Unsupported;
                return result;
            }
            result.rgba = std::make_shared<const std::vector<uint8_t>>(std::move(*stored));
            result.status = Status::Decoded;
            result.encoding = encoding;
            return result;
        }
    }
    auto pixels = std::make_shared<std::vector<uint8_t>>(std::size_t(width) * height * 4);
    auto* rgba = pixels->data();
    result.matchesVram = tex.psm == GS_PSM_CT32;
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            const auto [texel, current] = sample(x, y, readCached, result.matchesVram);
            result.matchesVram &= current;
            std::memcpy(rgba, &texel, 4);
            rgba += 4;
        }
    }
    result.status = Status::Decoded;
    result.rgba = std::move(pixels);
    return result;
}

template<class TextureCache, class Sample>
GsTextureSnapshot snapshotGsTexture(const GSPrimitiveBatch& batch, const TextureCache& cache,
                                   const uint8_t* vram, Sample sample) {
    return snapshotGsTexture(batch, cache, vram, sample, GsSnapshotEncoding::Rgba, nullptr);
}

}
