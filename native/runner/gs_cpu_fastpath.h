#pragma once

#include "gs_bilinear.h"
#include "gs_texture_snapshot.h"
#include "runtime/gs/gs_types.h"
#include "runtime/gs/ps2_gs_common.h"
#include "runtime/gs/ps2_gs_memory.h"
#include "runtime/gs/ps2_gs_psmt4.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace drakengard {

inline constexpr std::array<std::array<uint8_t, 8>, 4> kGsBlockTableC32{{
    {0, 1, 4, 5, 16, 17, 20, 21},
    {2, 3, 6, 7, 18, 19, 22, 23},
    {8, 9, 12, 13, 24, 25, 28, 29},
    {10, 11, 14, 15, 26, 27, 30, 31},
}};

inline constexpr std::array<std::array<uint8_t, 4>, 8> kGsBlockTableZ16{{
    {24, 26, 16, 18},
    {25, 27, 17, 19},
    {28, 30, 20, 22},
    {29, 31, 21, 23},
    {8, 10, 0, 2},
    {9, 11, 1, 3},
    {12, 14, 4, 6},
    {13, 15, 5, 7},
}};

inline constexpr std::array<std::array<uint8_t, 4>, 8> kGsBlockTableZ16S{{
    {24, 26, 8, 10},
    {25, 27, 9, 11},
    {16, 18, 0, 2},
    {17, 19, 1, 3},
    {28, 30, 12, 14},
    {29, 31, 13, 15},
    {20, 22, 4, 6},
    {21, 23, 5, 7},
}};

inline constexpr std::array<std::array<uint8_t, 8>, 4> kGsBlockTableP8{{
    {0, 1, 4, 5, 16, 17, 20, 21},
    {2, 3, 6, 7, 18, 19, 22, 23},
    {8, 9, 12, 13, 24, 25, 28, 29},
    {10, 11, 14, 15, 26, 27, 30, 31},
}};

inline constexpr std::array<std::array<uint8_t, 4>, 8> kGsBlockTableP4{{
    {0, 2, 8, 10},
    {1, 3, 9, 11},
    {4, 6, 12, 14},
    {5, 7, 13, 15},
    {16, 18, 24, 26},
    {17, 19, 25, 27},
    {20, 22, 28, 30},
    {21, 23, 29, 31},
}};

inline constexpr std::array<std::array<uint16_t, 8>, 8> kGsColumnTable32{{
    {0, 1, 4, 5, 8, 9, 12, 13},
    {2, 3, 6, 7, 10, 11, 14, 15},
    {16, 17, 20, 21, 24, 25, 28, 29},
    {18, 19, 22, 23, 26, 27, 30, 31},
    {32, 33, 36, 37, 40, 41, 44, 45},
    {34, 35, 38, 39, 42, 43, 46, 47},
    {48, 49, 52, 53, 56, 57, 60, 61},
    {50, 51, 54, 55, 58, 59, 62, 63},
}};

inline constexpr std::array<std::array<uint16_t, 16>, 8> kGsColumnTable16{{
    {0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27},
    {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31},
    {32, 34, 40, 42, 48, 50, 56, 58, 33, 35, 41, 43, 49, 51, 57, 59},
    {36, 38, 44, 46, 52, 54, 60, 62, 37, 39, 45, 47, 53, 55, 61, 63},
    {64, 66, 72, 74, 80, 82, 88, 90, 65, 67, 73, 75, 81, 83, 89, 91},
    {68, 70, 76, 78, 84, 86, 92, 94, 69, 71, 77, 79, 85, 87, 93, 95},
    {96, 98, 104, 106, 112, 114, 120, 122, 97, 99, 105, 107, 113, 115, 121, 123},
    {100, 102, 108, 110, 116, 118, 124, 126, 101, 103, 109, 111, 117, 119, 125, 127},
}};

inline constexpr std::array<std::array<uint16_t, 16>, 16> kGsColumnTable8{{
    {0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54},
    {8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62},
    {33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23},
    {41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31},
    {96, 100, 112, 116, 64, 68, 80, 84, 98, 102, 114, 118, 66, 70, 82, 86},
    {104, 108, 120, 124, 72, 76, 88, 92, 106, 110, 122, 126, 74, 78, 90, 94},
    {65, 69, 81, 85, 97, 101, 113, 117, 67, 71, 83, 87, 99, 103, 115, 119},
    {73, 77, 89, 93, 105, 109, 121, 125, 75, 79, 91, 95, 107, 111, 123, 127},
    {128, 132, 144, 148, 160, 164, 176, 180, 130, 134, 146, 150, 162, 166, 178, 182},
    {136, 140, 152, 156, 168, 172, 184, 188, 138, 142, 154, 158, 170, 174, 186, 190},
    {161, 165, 177, 181, 129, 133, 145, 149, 163, 167, 179, 183, 131, 135, 147, 151},
    {169, 173, 185, 189, 137, 141, 153, 157, 171, 175, 187, 191, 139, 143, 155, 159},
    {224, 228, 240, 244, 192, 196, 208, 212, 226, 230, 242, 246, 194, 198, 210, 214},
    {232, 236, 248, 252, 200, 204, 216, 220, 234, 238, 250, 254, 202, 206, 218, 222},
    {193, 197, 209, 213, 225, 229, 241, 245, 195, 199, 211, 215, 227, 231, 243, 247},
    {201, 205, 217, 221, 233, 237, 249, 253, 203, 207, 219, 223, 235, 239, 251, 255},
}};

inline constexpr std::array<std::array<uint16_t, 32>, 16> kGsColumnTable4{{
    {0, 8, 32, 40, 64, 72, 96, 104, 2, 10, 34, 42, 66, 74, 98, 106, 4, 12, 36, 44, 68, 76, 100, 108, 6, 14, 38, 46, 70, 78, 102, 110},
    {16, 24, 48, 56, 80, 88, 112, 120, 18, 26, 50, 58, 82, 90, 114, 122, 20, 28, 52, 60, 84, 92, 116, 124, 22, 30, 54, 62, 86, 94, 118, 126},
    {65, 73, 97, 105, 1, 9, 33, 41, 67, 75, 99, 107, 3, 11, 35, 43, 69, 77, 101, 109, 5, 13, 37, 45, 71, 79, 103, 111, 7, 15, 39, 47},
    {81, 89, 113, 121, 17, 25, 49, 57, 83, 91, 115, 123, 19, 27, 51, 59, 85, 93, 117, 125, 21, 29, 53, 61, 87, 95, 119, 127, 23, 31, 55, 63},
    {192, 200, 224, 232, 128, 136, 160, 168, 194, 202, 226, 234, 130, 138, 162, 170, 196, 204, 228, 236, 132, 140, 164, 172, 198, 206, 230, 238, 134, 142, 166, 174},
    {208, 216, 240, 248, 144, 152, 176, 184, 210, 218, 242, 250, 146, 154, 178, 186, 212, 220, 244, 252, 148, 156, 180, 188, 214, 222, 246, 254, 150, 158, 182, 190},
    {129, 137, 161, 169, 193, 201, 225, 233, 131, 139, 163, 171, 195, 203, 227, 235, 133, 141, 165, 173, 197, 205, 229, 237, 135, 143, 167, 175, 199, 207, 231, 239},
    {145, 153, 177, 185, 209, 217, 241, 249, 147, 155, 179, 187, 211, 219, 243, 251, 149, 157, 181, 189, 213, 221, 245, 253, 151, 159, 183, 191, 215, 223, 247, 255},
    {256, 264, 288, 296, 320, 328, 352, 360, 258, 266, 290, 298, 322, 330, 354, 362, 260, 268, 292, 300, 324, 332, 356, 364, 262, 270, 294, 302, 326, 334, 358, 366},
    {272, 280, 304, 312, 336, 344, 368, 376, 274, 282, 306, 314, 338, 346, 370, 378, 276, 284, 308, 316, 340, 348, 372, 380, 278, 286, 310, 318, 342, 350, 374, 382},
    {321, 329, 353, 361, 257, 265, 289, 297, 323, 331, 355, 363, 259, 267, 291, 299, 325, 333, 357, 365, 261, 269, 293, 301, 327, 335, 359, 367, 263, 271, 295, 303},
    {337, 345, 369, 377, 273, 281, 305, 313, 339, 347, 371, 379, 275, 283, 307, 315, 341, 349, 373, 381, 277, 285, 309, 317, 343, 351, 375, 383, 279, 287, 311, 319},
    {448, 456, 480, 488, 384, 392, 416, 424, 450, 458, 482, 490, 386, 394, 418, 426, 452, 460, 484, 492, 388, 396, 420, 428, 454, 462, 486, 494, 390, 398, 422, 430},
    {464, 472, 496, 504, 400, 408, 432, 440, 466, 474, 498, 506, 402, 410, 434, 442, 468, 476, 500, 508, 404, 412, 436, 444, 470, 478, 502, 510, 406, 414, 438, 446},
    {385, 393, 417, 425, 449, 457, 481, 489, 387, 395, 419, 427, 451, 459, 483, 491, 389, 397, 421, 429, 453, 461, 485, 493, 391, 399, 423, 431, 455, 463, 487, 495},
    {401, 409, 433, 441, 465, 473, 497, 505, 403, 411, 435, 443, 467, 475, 499, 507, 405, 413, 437, 445, 469, 477, 501, 509, 407, 415, 439, 447, 471, 479, 503, 511},
}};

inline uint32_t fastAddressByteC32(uint32_t base, uint32_t bw, uint32_t x, uint32_t y) noexcept {
    const uint32_t page = (base >> 5u) + (y >> 5u) * bw + (x >> 6u);
    const uint32_t blockId = kGsBlockTableC32[(y >> 3u) & 3u][(x >> 3u) & 7u];
    const uint32_t colId = kGsColumnTable32[y & 7u][x & 7u];
    const uint32_t pixelAddr = (page << 11u) + (((base & 31u) + blockId) << 6u) + colId;
    return (pixelAddr << 2u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 4u);
}

inline uint32_t fastAddressByteZ16(bool shiftS, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) noexcept {
    const uint32_t page = (base >> 5u) + (y >> 6u) * bw + (x >> 6u);
    const uint32_t blockId = (shiftS ? kGsBlockTableZ16S : kGsBlockTableZ16)[(y >> 3u) & 7u][(x >> 4u) & 3u];
    const uint32_t colId = kGsColumnTable16[y & 7u][x & 15u];
    const uint32_t pixelAddr = (page << 12u) + (((base & 31u) + blockId) << 7u) + colId;
    return (pixelAddr << 1u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 2u);
}

inline uint32_t fastAddressByteP8(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y) noexcept {
    const uint32_t page = (bp >> 5u) + (y >> 6u) * ((bw * 64u) / 128u) + (x >> 7u);
    const uint32_t blockId = kGsBlockTableP8[(y >> 4u) & 3u][(x >> 4u) & 7u];
    const uint32_t colId = kGsColumnTable8[y & 15u][x & 15u];
    const uint32_t pixelAddr = (page << 13u) + (((bp & 31u) + blockId) << 8u) + colId;
    return pixelAddr & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u);
}

inline void fastAddressByteP4(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t& outByteAddr,
                              uint32_t& outShift) noexcept {
    const uint32_t page = (bp >> 5u) + (y >> 7u) * ((bw * 64u) / 128u) + (x >> 7u);
    const uint32_t blockId = kGsBlockTableP4[(y >> 4u) & 7u][(x >> 5u) & 3u];
    const uint32_t colId = kGsColumnTable4[y & 15u][x & 31u];
    const uint32_t pixelAddr = (page << 14u) + (((bp & 31u) + blockId) << 9u) + colId;
    const uint32_t bits = pixelAddr << 2u;
    outByteAddr = (bits >> 3u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u);
    outShift = bits & 7u;
}

inline std::optional<uint32_t> fastReadFrameOrDepth(const uint8_t* vram, uint32_t psm, uint32_t base, uint32_t bw,
                                                    uint32_t x, uint32_t y) noexcept {
    const uint32_t masked = psm & 0x3Fu;
    if (masked == GS_PSM_CT32) {
        const uint32_t byteAddr = fastAddressByteC32(base, bw, x, y);
        uint32_t value{};
        std::memcpy(&value, vram + byteAddr, sizeof(value));
        return value;
    }
    if (masked == GS_PSM_Z16 || masked == GS_PSM_Z16S) {
        const uint32_t byteAddr = fastAddressByteZ16(masked == GS_PSM_Z16S, base, bw, x, y);
        uint16_t value{};
        std::memcpy(&value, vram + byteAddr, sizeof(value));
        return static_cast<uint32_t>(value);
    }
    return std::nullopt;
}

inline bool fastWriteFrameOrDepth(uint8_t* vram, uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y,
                                  uint32_t value) noexcept {
    const uint32_t masked = psm & 0x3Fu;
    if (masked == GS_PSM_CT32) {
        const uint32_t byteAddr = fastAddressByteC32(base, bw, x, y);
        std::memcpy(vram + byteAddr, &value, sizeof(value));
        return true;
    }
    if (masked == GS_PSM_Z16 || masked == GS_PSM_Z16S) {
        const uint32_t byteAddr = fastAddressByteZ16(masked == GS_PSM_Z16S, base, bw, x, y);
        const uint16_t packed = static_cast<uint16_t>(value);
        std::memcpy(vram + byteAddr, &packed, sizeof(packed));
        return true;
    }
    return false;
}

inline std::optional<uint32_t> fastReadTexture(GSMem::TexturePageCache& cache, const uint8_t* vram, uint32_t psm,
                                               uint32_t bp, uint32_t bw, uint32_t x, uint32_t y) noexcept {
    const uint32_t masked = psm & 0x3Fu;
    if (masked == GS_PSM_CT32) {
        const uint32_t byteAddr = fastAddressByteC32(bp, bw, x, y);
        uint32_t value{};
        std::memcpy(&value, cache.Resolve(vram, byteAddr), sizeof(value));
        return value;
    }
    if (masked == GS_PSM_T8) {
        const uint32_t byteAddr = fastAddressByteP8(bp, bw, x, y);
        return static_cast<uint32_t>(*cache.Resolve(vram, byteAddr));
    }
    if (masked == GS_PSM_T4) {
        uint32_t byteAddr{};
        uint32_t shift{};
        fastAddressByteP4(bp, bw, x, y, byteAddr, shift);
        return static_cast<uint32_t>((*cache.Resolve(vram, byteAddr) >> shift) & 0x0Fu);
    }
    return std::nullopt;
}

struct GsFastClut {
    std::array<uint32_t, 256> entries{};
    bool valid = false;
};

template<class LookupFn>
inline GsFastClut buildGsFastClut(const GSDrawState& state, const std::array<uint16_t, 512>& rawClut, LookupFn&& lookup) {
    GsFastClut result;
    if (!state.prim.tme) return result;
    const auto& tex = state.context.tex0;
    if (tex.psm != GS_PSM_T8 && tex.psm != GS_PSM_T4) return result;
    result.valid = true;
    if (tex.psm == GS_PSM_T8 && tex.cpsm == GS_PSM_CT32 && tex.csa == 0u) {
        for (uint32_t i = 0; i < 256u; ++i) {
            result.entries[i] = static_cast<uint32_t>(rawClut[i]) | (static_cast<uint32_t>(rawClut[i + 256u]) << 16u);
        }
    } else if (tex.psm == GS_PSM_T8) {
        for (uint32_t i = 0; i < 256u; ++i) result.entries[i] = lookup(static_cast<uint8_t>(i));
    } else {
        for (uint32_t i = 0; i < 16u; ++i) result.entries[i] = lookup(static_cast<uint8_t>(i));
    }
    return result;
}

inline int fastWrapTextureCoordinate(int coordinate, int textureSize, uint8_t mode, uint16_t regionMin,
                                     uint16_t regionMax) noexcept {
    switch (mode & 0x3u) {
    case 0:
        return static_cast<int>(static_cast<uint32_t>(coordinate) & static_cast<uint32_t>(textureSize - 1));
    case 1:
        return GSInternal::clampInt(coordinate, 0, textureSize - 1);
    case 2:
        return std::min(std::max(coordinate, static_cast<int>(regionMin)), static_cast<int>(regionMax));
    case 3:
        return static_cast<int>((static_cast<uint32_t>(coordinate) & static_cast<uint32_t>(regionMin)) |
                                static_cast<uint32_t>(regionMax));
    default:
        return coordinate;
    }
}

inline uint32_t sampleIndexedFast(GSMem::TexturePageCache& cache, const uint8_t* vram, const GSDrawState& state,
                                  const GsFastClut& clut, float s, float t, float q, uint16_t u, uint16_t v) noexcept {
    const auto& ctx = state.context;
    const auto& tex = ctx.tex0;
    const int texW = state.textureWidth;
    const int texH = state.textureHeight;
    const uint64_t clamp = ctx.clamp;
    const uint8_t wrapU = static_cast<uint8_t>(clamp & 0x3u);
    const uint8_t wrapV = static_cast<uint8_t>((clamp >> 2) & 0x3u);
    const uint16_t minU = static_cast<uint16_t>((clamp >> 4) & 0x3FFu);
    const uint16_t maxU = static_cast<uint16_t>((clamp >> 14) & 0x3FFu);
    const uint16_t minV = static_cast<uint16_t>((clamp >> 24) & 0x3FFu);
    const uint16_t maxV = static_cast<uint16_t>((clamp >> 34) & 0x3FFu);

    float texUf, texVf;
    if (state.prim.fst) {
        texUf = static_cast<float>(u) / 16.0f;
        texVf = static_cast<float>(v) / 16.0f;
    } else {
        const float safeQ = (std::fabs(q) > 1.0e-8f) ? q : 1.0f;
        const float invQ = 1.0f / safeQ;
        texUf = s * invQ * static_cast<float>(texW);
        texVf = t * invQ * static_cast<float>(texH);
    }

    const bool isT4 = tex.psm == GS_PSM_T4;
    const auto samplePoint = [&](int sampleU, int sampleV) noexcept -> uint32_t {
        const uint32_t wu = static_cast<uint32_t>(fastWrapTextureCoordinate(sampleU, texW, wrapU, minU, maxU));
        const uint32_t wv = static_cast<uint32_t>(fastWrapTextureCoordinate(sampleV, texH, wrapV, minV, maxV));
        if (isT4) {
            uint32_t byteAddr{};
            uint32_t shift{};
            fastAddressByteP4(tex.tbp0, tex.tbw, wu, wv, byteAddr, shift);
            const uint8_t idx = static_cast<uint8_t>((*cache.Resolve(vram, byteAddr) >> shift) & 0x0Fu);
            return clut.entries[idx];
        }
        const uint32_t byteAddr = fastAddressByteP8(tex.tbp0, tex.tbw, wu, wv);
        const uint8_t idx = *cache.Resolve(vram, byteAddr);
        return clut.entries[idx];
    };

    if (!state.linearFilter) {
        return samplePoint(static_cast<int>(texUf), static_cast<int>(texVf));
    }

    const float sampleU = texUf - 0.5f;
    const float sampleV = texVf - 0.5f;
    const int u0 = static_cast<int>(std::floor(sampleU));
    const int v0 = static_cast<int>(std::floor(sampleV));
    const int u1 = u0 + 1;
    const int v1 = v0 + 1;
    const float fx = sampleU - static_cast<float>(u0);
    const float fy = sampleV - static_cast<float>(v0);

    const uint32_t c00 = samplePoint(u0, v0);
    const uint32_t c10 = samplePoint(u1, v0);
    const uint32_t c01 = samplePoint(u0, v1);
    const uint32_t c11 = samplePoint(u1, v1);
    return filterGsBilinearRgba(c00, c10, c01, c11, fx, fy);
}

inline constexpr std::size_t kGsFastPageCount = GSMem::MEMORY_SIZE / GSMem::GS_PAGE_SIZE;
using GsPageMask = std::bitset<kGsFastPageCount>;

inline GsPageMask computeGsTexturePages(uint8_t psm, uint32_t tbp0, uint8_t tbw, uint16_t width, uint16_t height) noexcept {
    GsPageMask pages;
    if (!width || !height) return pages;
    const unsigned pageW = (psm == GS_PSM_CT32) ? 64u : 128u;
    const unsigned pageH = (psm == GS_PSM_CT32) ? 32u : (psm == GS_PSM_T8 ? 64u : 128u);
    const unsigned basePage = tbp0 / GSMem::BLOCKS_PER_PAGE;
    const unsigned rowStride = (static_cast<unsigned>(tbw) * 64u) / pageW;
    const bool unaligned = (tbp0 % GSMem::BLOCKS_PER_PAGE) != 0u;
    const unsigned maxRow = (height - 1u) / pageH;
    const unsigned maxCol = (width - 1u) / pageW;
    for (unsigned ry = 0; ry <= maxRow; ++ry) {
        for (unsigned rx = 0; rx <= maxCol; ++rx) {
            const unsigned page = basePage + ry * rowStride + rx;
            pages.set(page % kGsFastPageCount);
            if (unaligned) pages.set((page + 1u) % kGsFastPageCount);
        }
    }
    return pages;
}

inline GsPageMask computeGsDrawWrittenPages(const GSPrimitiveBatch& batch) noexcept {
    GsPageMask pages;
    if (!batch.vertexCount) return pages;
    const auto& ctx = batch.state.context;
    if (ctx.scissor.x0 > ctx.scissor.x1 || ctx.scissor.y0 > ctx.scissor.y1) return pages;

    const float ofx = static_cast<float>(ctx.xyoffset.ofx >> 4);
    const float ofy = static_cast<float>(ctx.xyoffset.ofy >> 4);
    float fMinX = batch.vertices[0].x - ofx;
    float fMaxX = fMinX;
    float fMinY = batch.vertices[0].y - ofy;
    float fMaxY = fMinY;
    const std::size_t count = std::min<std::size_t>(batch.vertexCount, batch.vertices.size());
    for (std::size_t i = 1; i < count; ++i) {
        const float vx = batch.vertices[i].x - ofx;
        const float vy = batch.vertices[i].y - ofy;
        fMinX = std::min(fMinX, vx);
        fMaxX = std::max(fMaxX, vx);
        fMinY = std::min(fMinY, vy);
        fMaxY = std::max(fMaxY, vy);
    }
    if (!std::isfinite(fMinX) || !std::isfinite(fMaxX) || !std::isfinite(fMinY) || !std::isfinite(fMaxY)) {
        pages.set();
        return pages;
    }

    const int minX = std::max<int>(ctx.scissor.x0, static_cast<int>(std::floor(fMinX)));
    const int maxX = std::min<int>(ctx.scissor.x1, static_cast<int>(std::ceil(fMaxX)) + 1);
    const int minY = std::max<int>(ctx.scissor.y0, static_cast<int>(std::floor(fMinY)));
    const int maxY = std::min<int>(ctx.scissor.y1, static_cast<int>(std::ceil(fMaxY)) + 1);
    if (minX > maxX || minY > maxY) return pages;

    const uint32_t fbw = std::max<uint32_t>(ctx.frame.fbw, 1u);
    const unsigned colStart = static_cast<unsigned>(minX) / 64u;
    const unsigned colEnd = static_cast<unsigned>(maxX) / 64u;
    const unsigned colorPageH = (ctx.frame.psm == GS_PSM_CT16 || ctx.frame.psm == GS_PSM_CT16S) ? 64u : 32u;
    const unsigned colorRowStart = static_cast<unsigned>(minY) / colorPageH;
    const unsigned colorRowEnd = static_cast<unsigned>(maxY) / colorPageH;
    for (unsigned py = colorRowStart; py <= colorRowEnd; ++py) {
        for (unsigned px = colStart; px <= colEnd; ++px) {
            pages.set((ctx.frame.fbp + py * fbw + px) % kGsFastPageCount);
        }
    }

    if (!ctx.zbuf.zmask) {
        const unsigned depthPageH = (ctx.zbuf.psm == GS_PSM_Z16 || ctx.zbuf.psm == GS_PSM_Z16S) ? 64u : 32u;
        const unsigned depthRowStart = static_cast<unsigned>(minY) / depthPageH;
        const unsigned depthRowEnd = static_cast<unsigned>(maxY) / depthPageH;
        for (unsigned py = depthRowStart; py <= depthRowEnd; ++py) {
            for (unsigned px = colStart; px <= colEnd; ++px) {
                pages.set((ctx.zbuf.zbp + py * fbw + px) % kGsFastPageCount);
            }
        }
    }
    return pages;
}

inline GsPageMask computeGsUploadWrittenPages(const GSTransferCommand& transfer, uint32_t firstPixel,
                                              std::size_t dataBytes) noexcept {
    GsPageMask pages;
    if (!transfer.trxreg.rrw || !transfer.trxreg.rrh || !dataBytes) return pages;
    const auto& dst = transfer.bitbltbuf;
    const auto psm = static_cast<GSMem::PixelStorageMode>(dst.dpsm);
    if (psm == GSMem::P4) {
        const unsigned rowWidth = transfer.trxreg.rrw;
        const unsigned total = rowWidth * transfer.trxreg.rrh;
        if (firstPixel >= total) return pages;
        const auto count = std::min<std::size_t>(dataBytes * 2u, total - firstPixel);
        const unsigned stride = std::max<unsigned>(dst.dbw, 1u) / 2u;
        for (std::size_t pixel = firstPixel, end = pixel + count; pixel < end;) {
            const unsigned x = transfer.trxpos.dsax + static_cast<unsigned>(pixel % rowWidth);
            const unsigned y = transfer.trxpos.dsay + static_cast<unsigned>(pixel / rowWidth);
            const auto length = std::min({end - pixel, std::size_t(rowWidth - pixel % rowWidth), std::size_t(32u - x % 32u)});
            const unsigned block = (dst.dbp % GSMem::BLOCKS_PER_PAGE) + GSPSMT4::blockTable4[(y / 16u) % 8u][(x / 32u) % 4u];
            const unsigned page = dst.dbp / GSMem::BLOCKS_PER_PAGE + (y / 128u) * stride + x / 128u +
                                  block / GSMem::BLOCKS_PER_PAGE;
            pages.set(page % kGsFastPageCount);
            pixel += length;
        }
        return pages;
    }

    unsigned width = 64u, height = 32u;
    switch (psm) {
    case GSMem::C32: case GSMem::C24: case GSMem::Z32: case GSMem::Z24:
    case GSMem::P8H: case GSMem::P4HL: case GSMem::P4HH: break;
    case GSMem::C16: case GSMem::C16S: case GSMem::Z16: case GSMem::Z16S: height = 64u; break;
    case GSMem::P8: width = 128u; height = 64u; break;
    default: pages.set(); return pages;
    }

    const unsigned startX = transfer.trxpos.dsax, startY = transfer.trxpos.dsay;
    const unsigned endX = startX + transfer.trxreg.rrw - 1u, endY = startY + transfer.trxreg.rrh - 1u;
    const unsigned stride = std::max<unsigned>(dst.dbw, 1u) * 64u / width;
    for (unsigned y = startY / height; y <= endY / height; ++y) {
        for (unsigned x = startX / width; x <= endX / width; ++x) {
            const unsigned page = dst.dbp / GSMem::BLOCKS_PER_PAGE + y * stride + x;
            pages.set(page % kGsFastPageCount);
            if (dst.dbp % GSMem::BLOCKS_PER_PAGE) pages.set((page + 1u) % kGsFastPageCount);
        }
    }
    return pages;
}

class GsSnapshotCache {
public:
    static constexpr std::size_t MaxSnapshots = 128;
    static constexpr std::size_t MaxBackends = 16;

    struct Stats {
        uint64_t hits{};
        uint64_t misses{};
        uint64_t uncachedBypass{};
    };

    void onReset(const void* backend) {
        if (!backend) return;
        std::lock_guard lock(mutex);
        if (auto* state = findBackend(backend)) {
            state->unflushedPages.reset();
            const uint64_t nextEpoch = ++state->epoch;
            state->pageEpoch.fill(nextEpoch);
            ++state->clutEpoch;
            state->entries.clear();
            state->lastUse = ++accessTick;
        }
    }

    void onClutLoad(const void* backend) {
        if (!backend) return;
        std::lock_guard lock(mutex);
        auto& state = findOrCreateBackend(backend);
        ++state.clutEpoch;
        state.lastUse = ++accessTick;
    }

    void onTextureFlush(const void* backend) {
        if (!backend) return;
        std::lock_guard lock(mutex);
        auto& state = findOrCreateBackend(backend);
        state.unflushedPages.reset();
        state.lastUse = ++accessTick;
    }

    void onVramWriteAll(const void* backend) {
        if (!backend) return;
        std::lock_guard lock(mutex);
        auto& state = findOrCreateBackend(backend);
        state.unflushedPages.set();
        const uint64_t nextEpoch = ++state.epoch;
        state.pageEpoch.fill(nextEpoch);
        state.lastUse = ++accessTick;
    }

    void onImageUpload(const void* backend, const GSTransferCommand& transfer, uint32_t firstPixel,
                       std::span<const uint8_t> data) {
        if (!backend) return;
        const auto pages = computeGsUploadWrittenPages(transfer, firstPixel, data.size());
        if (pages.none()) return;
        std::lock_guard lock(mutex);
        auto& state = findOrCreateBackend(backend);
        state.unflushedPages |= pages;
        const uint64_t nextEpoch = ++state.epoch;
        for (std::size_t p = 0; p < kGsFastPageCount; ++p) {
            if (pages.test(p)) state.pageEpoch[p] = nextEpoch;
        }
        state.lastUse = ++accessTick;
    }

    void onDrawComplete(const void* backend, const GSPrimitiveBatch& batch) {
        if (!backend) return;
        const auto pages = computeGsDrawWrittenPages(batch);
        if (pages.none()) return;
        std::lock_guard lock(mutex);
        auto& state = findOrCreateBackend(backend);
        state.unflushedPages |= pages;
        const uint64_t nextEpoch = ++state.epoch;
        for (std::size_t p = 0; p < kGsFastPageCount; ++p) {
            if (pages.test(p)) state.pageEpoch[p] = nextEpoch;
        }
        state.lastUse = ++accessTick;
    }

    template<class SnapshotFn>
    GsTextureSnapshot get(const void* backend, const GSPrimitiveBatch& batch, SnapshotFn&& snapshotFn) {
        using Status = GsTextureSnapshot::Status;
        if (!batch.state.prim.tme) return {batch, Status::Untextured, {}, false};

        const auto& state = batch.state;
        const auto& tex = state.context.tex0;
        const bool indexed = tex.psm == GS_PSM_T4 || tex.psm == GS_PSM_T8;
        const bool paletteSupported = tex.cpsm == GS_PSM_CT32 || tex.cpsm == GS_PSM_CT24 ||
                                      tex.cpsm == GS_PSM_CT16 || tex.cpsm == GS_PSM_CT16S;
        const auto width = state.textureWidth;
        const auto height = state.textureHeight;
        if ((tex.psm != GS_PSM_CT32 && !(indexed && paletteSupported)) || ((state.context.tex1 >> 2) & 7u) ||
            !std::has_single_bit(width) || !std::has_single_bit(height) || width > 1024 || height > 1024) {
            return {batch, Status::Unsupported, {}, false};
        }

        const auto texPages = computeGsTexturePages(tex.psm, tex.tbp0, tex.tbw, width, height);
        SnapshotKey key{};
        key.tbp0 = tex.tbp0;
        key.width = width;
        key.height = height;
        key.tbw = tex.tbw;
        key.psm = tex.psm;
        if (indexed) {
            key.cpsm = tex.cpsm;
            key.csm = tex.csm;
            key.csa = tex.csa;
            key.ta0 = state.texa.ta0;
            key.ta1 = state.texa.ta1;
            key.aem = state.texa.aem ? 1u : 0u;
        }

        uint64_t expectedMaxEpoch = 0;
        uint64_t expectedClutEpoch = 0;
        {
            std::lock_guard lock(mutex);
            auto& bState = findOrCreateBackend(backend);
            bState.lastUse = ++accessTick;
            if ((texPages & bState.unflushedPages).any()) {
                ++statUncachedBypass;
                return snapshotFn();
            }
            expectedMaxEpoch = maxPageEpoch(bState, texPages);
            expectedClutEpoch = indexed ? bState.clutEpoch : 0;
            key.clutEpoch = expectedClutEpoch;
            for (auto& entry : bState.entries) {
                if (entry.key == key && entry.maxPageEpoch == expectedMaxEpoch) {
                    entry.lastUse = ++bState.entryTick;
                    ++statHits;
                    return {batch, Status::Decoded, entry.rgba, entry.matchesVram};
                }
            }
        }

        auto result = snapshotFn();
        ++statMisses;
        if (result.status == Status::Decoded && result.rgba) {
            std::lock_guard lock(mutex);
            if (auto* bState = findBackend(backend)) {
                const uint64_t currentClut = indexed ? bState->clutEpoch : 0;
                if ((texPages & bState->unflushedPages).none() &&
                    currentClut == expectedClutEpoch &&
                    maxPageEpoch(*bState, texPages) == expectedMaxEpoch) {
                    const uint64_t stamp = ++bState->entryTick;
                    for (auto& entry : bState->entries) {
                        if (entry.key == key) {
                            entry.maxPageEpoch = expectedMaxEpoch;
                            entry.rgba = result.rgba;
                            entry.matchesVram = result.matchesVram;
                            entry.lastUse = stamp;
                            return result;
                        }
                    }
                    if (bState->entries.size() >= MaxSnapshots) {
                        const auto victim = std::min_element(bState->entries.begin(), bState->entries.end(),
                                                             [](const Entry& a, const Entry& b) {
                                                                 return a.lastUse < b.lastUse;
                                                             });
                        *victim = {key, expectedMaxEpoch, result.rgba, result.matchesVram, stamp};
                    } else {
                        bState->entries.push_back({key, expectedMaxEpoch, result.rgba, result.matchesVram, stamp});
                    }
                }
            }
        }
        return result;
    }

    Stats stats() const noexcept {
        return {statHits.load(std::memory_order_relaxed),
                statMisses.load(std::memory_order_relaxed),
                statUncachedBypass.load(std::memory_order_relaxed)};
    }

    void resetStats() noexcept {
        statHits.store(0, std::memory_order_relaxed);
        statMisses.store(0, std::memory_order_relaxed);
        statUncachedBypass.store(0, std::memory_order_relaxed);
    }

private:
    struct SnapshotKey {
        uint32_t tbp0{};
        uint16_t width{};
        uint16_t height{};
        uint8_t tbw{};
        uint8_t psm{};
        uint8_t cpsm{};
        uint8_t csm{};
        uint8_t csa{};
        uint8_t ta0{};
        uint8_t ta1{};
        uint8_t aem{};
        uint64_t clutEpoch{};
        bool operator==(const SnapshotKey&) const = default;
    };

    struct Entry {
        SnapshotKey key;
        uint64_t maxPageEpoch{};
        std::shared_ptr<const std::vector<uint8_t>> rgba;
        bool matchesVram{};
        uint64_t lastUse{};
    };

    struct BackendState {
        const void* owner{};
        GsPageMask unflushedPages{};
        std::array<uint64_t, kGsFastPageCount> pageEpoch{};
        uint64_t epoch{1};
        uint64_t clutEpoch{1};
        uint64_t entryTick{0};
        uint64_t lastUse{0};
        std::vector<Entry> entries;

        BackendState() { unflushedPages.set(); }
    };

    BackendState* findBackend(const void* owner) noexcept {
        for (auto& b : backends) {
            if (b.owner == owner) return &b;
        }
        return nullptr;
    }

    BackendState& findOrCreateBackend(const void* owner) {
        if (auto* existing = findBackend(owner)) return *existing;
        if (backends.size() < MaxBackends) {
            backends.emplace_back();
            auto& created = backends.back();
            created.owner = owner;
            created.lastUse = ++accessTick;
            return created;
        }
        const auto victim = std::min_element(backends.begin(), backends.end(),
                                             [](const BackendState& a, const BackendState& b) {
                                                 return a.lastUse < b.lastUse;
                                             });
        *victim = BackendState{};
        victim->owner = owner;
        victim->lastUse = ++accessTick;
        return *victim;
    }

    static uint64_t maxPageEpoch(const BackendState& state, const GsPageMask& pages) noexcept {
        uint64_t highest = 0;
        for (std::size_t p = 0; p < kGsFastPageCount; ++p) {
            if (pages.test(p)) highest = std::max(highest, state.pageEpoch[p]);
        }
        return highest;
    }

    std::mutex mutex;
    std::vector<BackendState> backends;
    uint64_t accessTick{};
    std::atomic<uint64_t> statHits{};
    std::atomic<uint64_t> statMisses{};
    std::atomic<uint64_t> statUncachedBypass{};
};

inline GsSnapshotCache gsSnapshotCache;

} // namespace drakengard
