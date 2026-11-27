#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace drakengard {

inline std::atomic<bool> measureNativePhases{false};
inline std::atomic<int64_t> iopWallNanoseconds{0};
inline std::atomic<int64_t> vif1WallNanoseconds{0};
inline std::atomic<int64_t> vu1WallNanoseconds{0};
inline std::atomic<int64_t> xgkickWallNanoseconds{0};
inline std::atomic<int64_t> latchWallNanoseconds{0};

class NativePhaseTime {
    using Clock = std::chrono::steady_clock;
    std::atomic<int64_t>& counter;
    Clock::time_point started;

public:
    explicit NativePhaseTime(std::atomic<int64_t>& counter, bool applicable = true) noexcept
        : counter(counter), started(applicable && measureNativePhases.load(std::memory_order_relaxed)
              ? Clock::now() : Clock::time_point{}) {}
    NativePhaseTime(const NativePhaseTime&) = delete;
    NativePhaseTime& operator=(const NativePhaseTime&) = delete;

    ~NativePhaseTime() {
        if (started == Clock::time_point{}) return;
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - started);
        counter.fetch_add(elapsed.count(), std::memory_order_relaxed);
    }
};

struct NativePhaseSnapshot {
    int64_t iop = iopWallNanoseconds.load(std::memory_order_relaxed);
    int64_t vif1 = vif1WallNanoseconds.load(std::memory_order_relaxed);
    int64_t vu1 = vu1WallNanoseconds.load(std::memory_order_relaxed);
    int64_t xgkick = xgkickWallNanoseconds.load(std::memory_order_relaxed);
    int64_t latch = latchWallNanoseconds.load(std::memory_order_relaxed);
};

}
