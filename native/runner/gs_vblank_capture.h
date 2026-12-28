#pragma once

#include "gs_frame_replay.h"
#include "gs_field_picture.h"
#include "runtime/gs/gs_frontend.h"
#include <utility>

namespace drakengard {

// Reuse the frontend's display-register decoding and its actual backend. The
// producer only closes the command interval. CPU scanout and GL run on the UI.
inline thread_local const uint64_t* gsProducerVBlankTick = nullptr;
inline thread_local GsVBlankInterval* gsDisplayVBlankInterval = nullptr;
inline thread_local uint64_t gsLatchedHostTick{};

// The verified GS state mutex guards publication and the UI swap. Keep one
// latest CPU image while HD replay is off, without recording draw commands.
inline struct CpuScanout {
    const void* backend{};
    GSPresentationRequest request{};
    bool wide{};
    std::vector<uint8_t> bytes;
} cpuScanout;
inline thread_local bool consumeCpuScanout{};

inline void captureGsVBlank(GS& gs, uint64_t tick) {
    if (!gsFrameReplayCapture.vblankActive() &&
        (!ownsGamePicture(&gs) || gsFrameReplayCapture.active())) return;
    struct Restore {
        const uint64_t* previous;
        ~Restore() { gsProducerVBlankTick = previous; }
    } restore{std::exchange(gsProducerVBlankTick, &tick)};
    gs.latchHostPresentationFrame();
}

struct GsDisplayVBlankScope {
    explicit GsDisplayVBlankScope(GsVBlankInterval* frame, bool cpu = false)
        : previous(std::exchange(gsDisplayVBlankInterval, frame)), oldCpu(std::exchange(consumeCpuScanout, cpu)) {}
    ~GsDisplayVBlankScope() { gsDisplayVBlankInterval = previous; consumeCpuScanout = oldCpu; }
    GsDisplayVBlankScope(const GsDisplayVBlankScope&) = delete;
    GsDisplayVBlankScope& operator=(const GsDisplayVBlankScope&) = delete;
private:
    GsVBlankInterval* previous;
    bool oldCpu;
};

}
