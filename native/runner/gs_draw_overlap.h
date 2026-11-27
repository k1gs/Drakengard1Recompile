#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace drakengard {

// Project the measured draw submissions onto one FIFO worker. Time outside
// submissions can consume pending work, but a guest-visible fence drains it.
// This is an optimistic timing model. It never submits work or signals a fence.
enum class GsDrawFence { VBlank, Finish, Signal, Label, Readback, Count };

struct GsDrawOverlap {
    using Clock = std::chrono::steady_clock;
    using Duration = Clock::duration;
    Clock::time_point previousEnd{};
    Duration backlog{}, overlapped{}, waited{};
    uint64_t commands{}, span{}, longestSpan{};
    std::array<uint64_t, static_cast<std::size_t>(GsDrawFence::Count)> fences{};

    void submit(Clock::time_point start, Clock::time_point end) {
        advance(start);
        backlog += end - start;
        previousEnd = end;
        ++commands;
        longestSpan = std::max(longestSpan, ++span);
    }

    void fence(GsDrawFence reason, Clock::time_point now) {
        advance(now);
        waited += backlog;
        backlog = {};
        span = 0;
        ++fences[static_cast<std::size_t>(reason)];
    }

    void addCompletedFrame(const GsDrawOverlap& frame) {
        commands += frame.commands;
        waited += frame.waited;
        overlapped += frame.overlapped;
        longestSpan = std::max(longestSpan, frame.longestSpan);
        for (std::size_t i = 0; i < fences.size(); ++i) fences[i] += frame.fences[i];
    }

private:
    void advance(Clock::time_point now) {
        if (backlog > Duration::zero() && now > previousEnd) {
            const auto available = std::min(now - previousEnd, backlog);
            overlapped += available;
            backlog -= available;
        }
        previousEnd = now;
    }
};

}
