#pragma once

#include "gs_frame_replay.h"
#include "runtime/gs/gs_frontend.h"
#include <utility>

namespace drakengard {

// Reuse the frontend's display-register decoding and its actual backend. The
// producer only closes the command interval. CPU scanout and GL run on the UI.
inline thread_local const uint64_t* gsProducerVBlankTick = nullptr;
inline thread_local GsVBlankInterval* gsDisplayVBlankInterval = nullptr;
inline thread_local uint64_t gsLatchedHostTick{};

inline void captureGsVBlank(GS& gs, uint64_t tick) {
    if (!gsFrameReplayCapture.vblankActive()) return;
    struct Restore {
        const uint64_t* previous;
        ~Restore() { gsProducerVBlankTick = previous; }
    } restore{std::exchange(gsProducerVBlankTick, &tick)};
    gs.latchHostPresentationFrame();
}

struct GsDisplayVBlankScope {
    explicit GsDisplayVBlankScope(GsVBlankInterval* frame)
        : previous(std::exchange(gsDisplayVBlankInterval, frame)) {}
    ~GsDisplayVBlankScope() { gsDisplayVBlankInterval = previous; }
    GsDisplayVBlankScope(const GsDisplayVBlankScope&) = delete;
    GsDisplayVBlankScope& operator=(const GsDisplayVBlankScope&) = delete;
private:
    GsVBlankInterval* previous;
};

}
