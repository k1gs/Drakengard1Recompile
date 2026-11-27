#include "gs_cpu_rows.h"

#include <array>
#include <atomic>
#include <memory>
#include <thread>

namespace {
drakengard::GsCpuRows* submit(drakengard::GsCpuRowsOwner& owner) {
    auto* rows = owner.available();
    if (!rows) return nullptr;
    std::atomic<unsigned> visited{};
    rows->run([&](unsigned lane) noexcept { visited.fetch_or(1u << lane); });
    return visited.load() == (1u << rows->lanes()) - 1 ? rows : nullptr;
}
}

int main() {
    if (std::thread::hardware_concurrency() < 4) return 77;
    auto first = std::make_unique<drakengard::GsCpuRowsOwner>();
    drakengard::GsCpuRowsOwner second;
    std::array<drakengard::GsCpuRows*, 2> previous{};
    std::thread([&] { previous = {submit(*first), submit(second)}; }).join();
    if (!previous[0] || !previous[1] || previous[0] == previous[1]) return 1;

    bool reused{};
    std::thread([&] {
        reused = submit(*first) == previous[0];
        first.reset();
        reused = reused && submit(second) == previous[1];
    }).join();
    return reused ? 0 : 1;
}
