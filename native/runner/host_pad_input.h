#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
void pollVirtualPadInput();
bool configureHostPadWindow();
bool hostPadWindowRunsAlways();
bool hostPadWindowHiddenRequested();
bool hostPadWindowIsHidden();
void finishHostPadWindowConfiguration();
uint16_t pollHostArrowInput(bool focused);
bool isHostVkDown(int vk, bool focused);

struct HostXInputSample {
    bool connected{};
    uint16_t pressedMask{}; // Active-high DualShock2 bitmask
    std::array<float, 4> axes{}; // RX, RY, LX, LY in [-1, 1], Y: -1=up, +1=down
};
HostXInputSample pollHostXInput(bool focused);

struct RaylibGamepadSlotState {
    bool connected{};
    bool logged{};
    bool dsDirectInputLayout{};
    std::array<bool, 6> seenCentered{};
    std::array<bool, 6> seenLowRest{};
};

struct MappedRaylibGamepad {
    std::array<float, 4> axes{}; // RX, RY, LX, LY in [-1, 1], Y: -1=up, +1=down
    bool l2{};
    bool r2{};
};

inline MappedRaylibGamepad mapRaylibGamepadAxes(
    RaylibGamepadSlotState& state,
    int axisCount,
    const std::array<float, 6>& rawAxes) noexcept {
    MappedRaylibGamepad out{};
    const int n = std::clamp(axisCount, 0, 6);
    if (!state.connected && n > 0) {
        state.connected = true;
        // Unmapped Sony DualShock 4 / DualSense DirectInput layout:
        // raw 0=LX, 1=LY, 2=RX, 3=L2 (-1 at rest), 4=R2 (-1 at rest), 5=RY (0 at rest).
        state.dsDirectInputLayout =
            n >= 6 &&
            rawAxes[3] <= -0.85f &&
            rawAxes[4] <= -0.85f &&
            std::abs(rawAxes[5]) < 0.35f;
    }
    for (int i = 0; i < n; ++i) {
        if (std::abs(rawAxes[i]) < 0.35f) state.seenCentered[i] = true;
        if (rawAxes[i] <= -0.85f) state.seenLowRest[i] = true;
    }
    const auto readStick = [&](int rawIdx) -> float {
        if (rawIdx < 0 || rawIdx >= n) return 0.f;
        // Never let an unmapped trigger or phantom HID axis resting at +/-1.0
        // pin a DualShock stick before it has ever been observed near center.
        if (!state.seenCentered[rawIdx] && std::abs(rawAxes[rawIdx]) > 0.85f) return 0.f;
        const float v = rawAxes[rawIdx];
        return std::abs(v) < 0.15f ? 0.f : std::clamp(v, -1.f, 1.f);
    };
    out.axes[2] = readStick(0); // LX
    out.axes[3] = readStick(1); // LY
    out.axes[0] = readStick(2); // RX
    out.axes[1] = readStick(state.dsDirectInputLayout ? 5 : 3); // RY
    if (state.dsDirectInputLayout) {
        out.l2 = rawAxes[3] > -0.5f;
        out.r2 = rawAxes[4] > -0.5f;
    } else {
        if (n >= 5 && state.seenLowRest[4] && rawAxes[4] > -0.5f) out.l2 = true;
        if (n >= 6 && state.seenLowRest[5] && rawAxes[5] > -0.5f) out.r2 = true;
    }
    return out;
}

struct HostPadHudSnapshot {
    uint8_t source{}; // 0=KB, 1=XInput, 2=Raylib, 3=XI+RL
    uint8_t lx{127}, ly{127}, rx{127}, ry{127};
    uint16_t buttons{0xffff};
};
inline std::atomic<uint64_t> g_hostPadHudPacked{
    (uint64_t(127u) << 8) | (uint64_t(127u) << 16) |
    (uint64_t(127u) << 24) | (uint64_t(127u) << 32) |
    (uint64_t(0xffffu) << 40)};

inline void writeHostPadHudSnapshot(const HostPadHudSnapshot& snap) noexcept {
    const uint64_t packed =
        uint64_t(snap.source) |
        (uint64_t(snap.lx) << 8) |
        (uint64_t(snap.ly) << 16) |
        (uint64_t(snap.rx) << 24) |
        (uint64_t(snap.ry) << 32) |
        (uint64_t(snap.buttons) << 40);
    g_hostPadHudPacked.store(packed, std::memory_order_relaxed);
}

inline HostPadHudSnapshot readHostPadHudSnapshot() noexcept {
    const uint64_t packed = g_hostPadHudPacked.load(std::memory_order_relaxed);
    return HostPadHudSnapshot{
        uint8_t(packed & 0xffu),
        uint8_t((packed >> 8) & 0xffu),
        uint8_t((packed >> 16) & 0xffu),
        uint8_t((packed >> 24) & 0xffu),
        uint8_t((packed >> 32) & 0xffu),
        uint16_t((packed >> 40) & 0xffffu)
    };
}
