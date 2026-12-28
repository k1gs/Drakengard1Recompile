#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>

namespace drakengard {

// Set by the display thread while it latches the corresponding CPU scanout.
inline thread_local uint64_t latchedHostScanoutMode = 0;

inline uint32_t hostScanoutRowStep(uint64_t mode) { return (mode & 3u) == 3u ? 2u : 1u; }

// A field row covers two display lines in interlaced frame mode. A pixel
// belongs to the guest row that contains its centre on the output grid.
struct GsRasterGrid {
    int x, yNumerator, yDenominator;
    GsRasterGrid(int scale) : x(scale), yNumerator(scale), yDenominator(1) {}
    GsRasterGrid(int scale, int numerator, int denominator)
        : x(scale), yNumerator(numerator), yDenominator(denominator) {}
    float yScale() const { return float(yNumerator) / float(yDenominator); }
    int edge(int row) const {
        return int((2LL * row * yNumerator + yDenominator - 1) / (2LL * yDenominator));
    }
    int guestRows(int pixels) const {
        return int((int64_t(pixels) * yDenominator + yNumerator / 2) / yNumerator);
    }
};

}

// INT+FFMD scans a half-height framebuffer into an interlaced display.
// PCSX2 v2.8.2 GSState::GSPCRTCRegs::SetRects rounds odd read heights up.
inline uint32_t gsScanoutReadHeight(uint32_t height,uint64_t smode2) {
    return (smode2&3u)==3u ? height/2u+height%2u : height;
}

inline void expandGsFrameScanout(std::span<uint8_t> pixels,uint32_t stride,
                                uint32_t height,uint64_t smode2) {
    if ((smode2&3u)!=3u) return;
    if (!stride || uint64_t(stride)*height>pixels.size())
        throw std::runtime_error("GS scanout exceeds presentation storage");
    // Bottom-up permits expansion in place and never reads the other half of VRAM.
    for (uint32_t y=height;y-->0;) {
        const uint32_t source=y/2u;
        if (source!=y) std::memcpy(pixels.data()+size_t(y)*stride,
                                 pixels.data()+size_t(source)*stride,stride);
    }
}
