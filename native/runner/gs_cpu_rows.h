#pragma once

#include <array>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

namespace drakengard {

// Synchronous row ranges. Submit retains the backend lock until all work joins.
class GsCpuRows {
public:
    static constexpr unsigned MaxLanes = 5;

    explicit GsCpuRows(unsigned lanes) : laneCount(lanes) {
        for (unsigned i = 0; i + 1 < lanes; ++i)
            workers[i] = std::jthread([this, i](std::stop_token stop) { work(stop, i + 1); });
    }

    unsigned lanes() const noexcept { return laneCount; }

    template<class Draw>
    void run(const Draw& draw) {
        {
            std::lock_guard lock(mutex);
            context = &draw;
            task = [](const void* value, unsigned lane) { (*static_cast<const Draw*>(value))(lane); };
            pending = laneCount - 1;
            ++generation;
        }
        ready.notify_all();
        draw(0);
        std::unique_lock lock(mutex);
        done.wait(lock, [&] { return pending == 0; });
    }

private:
    void work(std::stop_token stop, unsigned lane) {
        std::unique_lock lock(mutex);
        unsigned seen = 0;
        while (ready.wait(lock, stop, [&] { return generation != seen; })) {
            seen = generation;
            const auto invoke = task;
            const auto args = context;
            lock.unlock();
            invoke(args, lane);
            lock.lock();
            if (--pending == 0) done.notify_one();
        }
    }

    std::mutex mutex;
    std::condition_variable_any ready;
    std::condition_variable done;
    const void* context{};
    void (*task)(const void*, unsigned){};
    unsigned generation{}, pending{};
    const unsigned laneCount;
    // Destroy the workers before the synchronization fields.
    std::array<std::jthread, MaxLanes - 1> workers;
};

// Each CPU backend serializes Submit with its own mutex. The pool may serve
// many submitting threads and joins its workers when that backend is destroyed.
class GsCpuRowsOwner {
public:
    GsCpuRows* available() {
        if (attempted) return rows.get();
        attempted = true;
        const auto logicalCpus = std::thread::hardware_concurrency();
        if (logicalCpus >= 4) {
            try {
                rows = std::make_unique<GsCpuRows>(logicalCpus >= 10 ? GsCpuRows::MaxLanes : 3);
            } catch (const std::system_error&) {
                return nullptr;
            }
        }
        return rows.get();
    }

private:
    std::unique_ptr<GsCpuRows> rows;
    bool attempted{};
};

}
