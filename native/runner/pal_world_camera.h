#pragma once

#include "game_picture_aspect.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace drakengard {

// The European field update passes this camera's perspective and combined
// matrices to the render-state builder. Other callers also use the matrix
// constructor for private projections.
inline constexpr uint32_t palFieldCamera = 0x3b1370;
inline constexpr uint32_t palFieldProjection = palFieldCamera + 0x220;
inline constexpr uint32_t palFieldViewProjection = palFieldCamera + 0x2a0;
inline constexpr uint32_t palFieldProjectionReturn = 0x129bf8;
inline constexpr uint32_t palRenderCamera = 0x484cc0;
inline constexpr float palWideProjectionScale = 3.0f / 4.0f;
inline constexpr float palWideCameraWidth = 640.0f / palWideProjectionScale;
inline constexpr float palWideCameraHalfWidth = palWideCameraWidth * 0.5f;

inline bool palFieldProjectionCall(uint32_t destination, uint32_t returnPc) {
    return destination == palFieldProjection && returnPc == palFieldProjectionReturn;
}

// EE owns both operations. Match the bytes copied to the renderer to a
// completed projection, including after a suspended guest call resumes.
struct PalWorldCameraReceipt {
    const uint8_t* memory{};
    uint32_t stack{};
    bool pending{}, complete{};
    std::array<uint8_t, 64> matrix{};

    void begin(const uint8_t* ram, uint32_t destination, uint32_t returnPc, uint32_t sp) {
        if (destination != palFieldProjection) return;
        pending = palFieldProjectionCall(destination, returnPc) && wideGamePicture();
        complete = false;
        memory = ram;
        stack = sp;
    }

    void finish(const uint8_t* ram, uint32_t destination, uint32_t returnPc, uint32_t sp) {
        if (destination == palFieldProjection && memory == ram && stack == sp && pending &&
            palFieldProjectionCall(destination, returnPc)) {
            std::memcpy(matrix.data(), ram + palFieldProjection, matrix.size());
            pending = false;
            complete = true;
        }
    }

    bool bound(const uint8_t* ram, uint32_t projection, uint32_t combined, uint32_t returnPc) const {
        return complete && memory == ram && wideGamePicture() && projection == palFieldProjection &&
            combined == palFieldViewProjection && returnPc == 0x146584 &&
            std::memcmp(matrix.data(), ram + 0x5ded80, matrix.size()) == 0;
    }
};
inline thread_local PalWorldCameraReceipt palWorldCameraReceipt;

enum class PalCameraChange { Projection, FrustumWidth, HorizontalAngle };
inline void reportPalCameraChange(PalCameraChange change, float before, float after, float vertical) {
    static std::array<std::atomic_flag,3> seen{};
    auto& once = seen[static_cast<unsigned>(change)];
    if (once.test(std::memory_order_relaxed) || once.test_and_set(std::memory_order_relaxed)) return;
    constexpr const char* names[]{"projection-x","frustum-width","horizontal-angle-half-width"};
    std::fprintf(stderr, "[pal-camera] %s original=%.9g wide=%.9g vertical=%.9g\n",
                 names[static_cast<unsigned>(change)], before, after, vertical);
}

}
