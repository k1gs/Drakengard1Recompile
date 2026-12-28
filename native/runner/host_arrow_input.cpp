#include "host_pad_input.h"
#include <cmath>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
#ifdef _WIN32
struct RawXInputGamepad {
    WORD wButtons;
    BYTE bLeftTrigger;
    BYTE bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
};
struct RawXInputState {
    DWORD dwPacketNumber;
    RawXInputGamepad Gamepad;
};
using XInputGetStateFn = DWORD(WINAPI*)(DWORD, RawXInputState*);

XInputGetStateFn resolveXInputGetState() noexcept {
    static const XInputGetStateFn fn = []() -> XInputGetStateFn {
        for (const char* dll : {"xinput1_4.dll", "xinput9_1_0.dll", "xinput1_3.dll"}) {
            if (HMODULE mod = LoadLibraryA(dll)) {
                if (auto p = reinterpret_cast<XInputGetStateFn>(GetProcAddress(mod, "XInputGetState")))
                    return p;
            }
        }
        return nullptr;
    }();
    return fn;
}

float normalizeStick(SHORT raw) noexcept {
    float v = raw >= 0 ? (float(raw) / 32767.0f) : (float(raw) / 32768.0f);
    return std::abs(v) < 0.15f ? 0.0f : v;
}
#endif
} // namespace

// Observe physical/OS virtual-key state, never inject events. This also handles
// arrow events whose scan code is not recognized by GLFW. Discard unfocused
// edges so switching to the game does not replay old desktop key presses.
uint16_t pollHostArrowInput(bool focused) {
    uint16_t mask=0;
#ifdef _WIN32
    static bool previouslyFocused=false;
    constexpr int keys[]{VK_UP,VK_RIGHT,VK_DOWN,VK_LEFT};
    for (unsigned i=0;i<4;++i) {
        const auto state=GetAsyncKeyState(keys[i]);
        if (focused && ((state&0x8000) || (previouslyFocused && (state&1))))
            mask|=uint16_t(1u<<(4+i));
    }
    previouslyFocused=focused;
#else
    (void)focused;
#endif
    return mask;
}

bool isHostVkDown(int vk, bool focused) {
#ifdef _WIN32
    return focused && ((GetAsyncKeyState(vk) & 0x8000) != 0);
#else
    (void)vk; (void)focused;
    return false;
#endif
}

HostXInputSample pollHostXInput(bool focused) {
    HostXInputSample out{};
#ifdef _WIN32
    if (!focused) return out;
    const auto getState = resolveXInputGetState();
    if (!getState) return out;
    for (DWORD i = 0; i < 4; ++i) {
        RawXInputState st{};
        if (getState(i, &st) != ERROR_SUCCESS) continue;
        out.connected = true;
        const WORD b = st.Gamepad.wButtons;
        if (b & 0x0020) out.pressedMask |= uint16_t(1u << 0);  // Back -> Select
        if (b & 0x0040) out.pressedMask |= uint16_t(1u << 1);  // LThumb -> L3
        if (b & 0x0080) out.pressedMask |= uint16_t(1u << 2);  // RThumb -> R3
        if (b & 0x0010) out.pressedMask |= uint16_t(1u << 3);  // Start -> Start
        if (b & 0x0001) out.pressedMask |= uint16_t(1u << 4);  // Dpad Up
        if (b & 0x0008) out.pressedMask |= uint16_t(1u << 5);  // Dpad Right
        if (b & 0x0002) out.pressedMask |= uint16_t(1u << 6);  // Dpad Down
        if (b & 0x0004) out.pressedMask |= uint16_t(1u << 7);  // Dpad Left
        if (st.Gamepad.bLeftTrigger > 30)  out.pressedMask |= uint16_t(1u << 8);  // LT -> L2
        if (st.Gamepad.bRightTrigger > 30) out.pressedMask |= uint16_t(1u << 9);  // RT -> R2
        if (b & 0x0100) out.pressedMask |= uint16_t(1u << 10); // LB -> L1
        if (b & 0x0200) out.pressedMask |= uint16_t(1u << 11); // RB -> R1
        if (b & 0x8000) out.pressedMask |= uint16_t(1u << 12); // Y -> Triangle
        if (b & 0x2000) out.pressedMask |= uint16_t(1u << 13); // B -> Circle
        if (b & 0x1000) out.pressedMask |= uint16_t(1u << 14); // A -> Cross
        if (b & 0x4000) out.pressedMask |= uint16_t(1u << 15); // X -> Square

        const std::array<float, 4> cand{
            normalizeStick(st.Gamepad.sThumbRX),
            -normalizeStick(st.Gamepad.sThumbRY),
            normalizeStick(st.Gamepad.sThumbLX),
            -normalizeStick(st.Gamepad.sThumbLY)
        };
        for (unsigned a = 0; a < 4; ++a) {
            if (std::abs(cand[a]) > std::abs(out.axes[a])) out.axes[a] = cand[a];
        }
    }
#else
    (void)focused;
#endif
    return out;
}
