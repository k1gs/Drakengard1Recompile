#include "host_pad_input.h"
#include "iop_bridge.h"
#include "raylib.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <array>
#include <iostream>
#include <chrono>
#include "pad_control_file.h"

// UI thread samples raylib; bridge serializes immutable snapshots to the IOP owner.
// Keyboard is an explicit virtual device, even without a physical gamepad.
bool configureHostPadWindow() {
    if (!std::getenv("DRAKENGARD_PAD_CONTROL")) return false;
    unsigned flags=FLAG_WINDOW_ALWAYS_RUN;
    if(hostPadWindowHiddenRequested())flags|=FLAG_WINDOW_HIDDEN|FLAG_WINDOW_UNFOCUSED;
    SetConfigFlags(flags);
    return true;
}
bool hostPadWindowRunsAlways() { return IsWindowState(FLAG_WINDOW_ALWAYS_RUN); }
bool hostPadWindowHiddenRequested() {
    const auto value=std::getenv("DRAKENGARD_DIAGNOSTIC_HIDDEN");
    return std::getenv("DRAKENGARD_PAD_CONTROL") && value && std::strcmp(value,"1")==0;
}
bool hostPadWindowIsHidden() { return IsWindowState(FLAG_WINDOW_HIDDEN); }
void finishHostPadWindowConfiguration() {
    // InitWindow installs its default Escape exit key. A hidden file-driven
    // diagnostic has no keyboard control; its process runner owns the stop cap.
    if(hostPadWindowHiddenRequested())SetExitKey(KEY_NULL);
}
void pollVirtualPadInput() {
    if (!std::getenv("DRAKENGARD_VIRTUAL_PAD")) return;
    if (const char* commandPath=std::getenv("DRAKENGARD_PAD_CONTROL")) {
        static bool wasMinimized=false;
        const bool minimized=IsWindowState(FLAG_WINDOW_MINIMIZED);
        if (minimized!=wasMinimized) {
            std::cerr << "[diagnostic-host] minimized=" << minimized
                      << " always_run=" << hostPadWindowRunsAlways() << '\n';
            wasMinimized=minimized;
        }
        // Explicit diagnostic controller source. This feeds the existing host
        // snapshot/SIO2 path, never guest memory or a Windows input API.
        drakengard::PadControlFileBuffer bytes;
        const auto size=drakengard::readPadControlFile(commandPath,bytes);
        static drakengard::PadControl controller;
        const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        VirtualPadInput input; input.connected=true;
        const auto command=controller.sampleInput({bytes.data(),size},now);
        input.buttons=command.buttons;input.axes=command.axes;
        constexpr unsigned pressureBits[]{5,7,4,6,12,13,14,15,10,11,8,9};
        for (unsigned i=0;i<12;++i) input.pressure[i]=(input.buttons&(1u<<pressureBits[i]))?0:255;
        static uint16_t previous=0xffff;
        if (input.buttons!=previous) {
            std::cerr << "[host-pad-control] buttons=0x" << std::hex << input.buttons << std::dec << '\n';
            previous=input.buttons;
        }
        drakengard::publishVirtualPadInput(input);
        return;
    }
    const bool focused=IsWindowFocused();
    VirtualPadInput input; input.connected=true; input.cancelPending=!focused;
    input.buttons&=uint16_t(~pollHostArrowInput(focused));
    // GLFW may deliver down and up between two rendered frames. Consume its
    // real key-down queue so a short host tap survives for one input snapshot.
    std::array<bool,512> pressed{};
    for (int key=GetKeyPressed();key;key=GetKeyPressed()) {
        if (key>0 && key<int(pressed.size())) pressed[key]=true;
        static unsigned traced=0;
        if (traced++<32) std::cerr << "[host-pad-key] raylib_key=" << key << '\n';
    }
    uint8_t padSource = 0;
    if (focused) {
        const HostXInputSample xi = pollHostXInput(focused);
        if (xi.connected) {
            padSource |= 1u;
            input.buttons &= uint16_t(~xi.pressedMask);
        }
        static std::array<RaylibGamepadSlotState, 4> rlSlots{};
        bool rlAny = false;
        std::array<MappedRaylibGamepad, 4> rlMapped{};
        for (int g = 0; g < 4; ++g) {
            if (!IsGamepadAvailable(g)) {
                rlSlots[g] = {};
                continue;
            }
            rlAny = true;
            const int axisCount = std::clamp(GetGamepadAxisCount(g), 0, 6);
            std::array<float, 6> raw{};
            for (int a = 0; a < axisCount; ++a) raw[a] = GetGamepadAxisMovement(g, a);
            rlMapped[g] = mapRaylibGamepadAxes(rlSlots[g], axisCount, raw);
            if (!rlSlots[g].logged) {
                rlSlots[g].logged = true;
                const char* name = GetGamepadName(g);
                std::cerr << "[host-pad-rl] slot=" << g << " name=\"" << (name ? name : "")
                          << "\" axes=" << axisCount << " dsDirectInput=" << rlSlots[g].dsDirectInputLayout
                          << " raw=[" << raw[0] << ',' << raw[1] << ',' << raw[2] << ','
                          << raw[3] << ',' << raw[4] << ',' << raw[5] << "]\n";
            }
            if (rlMapped[g].l2) input.buttons &= uint16_t(~(1u << 8));
            if (rlMapped[g].r2) input.buttons &= uint16_t(~(1u << 9));
        }
        if (rlAny) padSource |= 2u;
        const auto anyRlButton=[&](int pad) {
            if (!rlAny) return false;
            for (int g=0;g<4;++g) {
                if (IsGamepadAvailable(g) && IsGamepadButtonDown(g,pad)) return true;
            }
            return false;
        };
        const auto button=[&](unsigned bit,int key,int vk,int pad) {
            if (IsKeyDown(key) || pressed.at(key) || (vk && isHostVkDown(vk,focused)) || anyRlButton(pad))
                input.buttons&=uint16_t(~(1u<<bit));
        };
        button(0,KEY_BACKSPACE,0x08,GAMEPAD_BUTTON_MIDDLE_LEFT);
        button(1,KEY_TWO,'2',GAMEPAD_BUTTON_LEFT_THUMB); button(2,KEY_FOUR,'4',GAMEPAD_BUTTON_RIGHT_THUMB);
        button(3,KEY_ENTER,0x0D,GAMEPAD_BUTTON_MIDDLE_RIGHT);
        button(4,KEY_UP,0,GAMEPAD_BUTTON_LEFT_FACE_UP); button(5,KEY_RIGHT,0,GAMEPAD_BUTTON_LEFT_FACE_RIGHT);
        button(6,KEY_DOWN,0,GAMEPAD_BUTTON_LEFT_FACE_DOWN); button(7,KEY_LEFT,0,GAMEPAD_BUTTON_LEFT_FACE_LEFT);
        button(8,KEY_ONE,'1',GAMEPAD_BUTTON_LEFT_TRIGGER_2); button(9,KEY_THREE,'3',GAMEPAD_BUTTON_RIGHT_TRIGGER_2);
        button(10,KEY_Q,'Q',GAMEPAD_BUTTON_LEFT_TRIGGER_1); button(11,KEY_E,'E',GAMEPAD_BUTTON_RIGHT_TRIGGER_1);
        button(12,KEY_V,'V',GAMEPAD_BUTTON_RIGHT_FACE_UP); button(13,KEY_C,'C',GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
        button(14,KEY_X,'X',GAMEPAD_BUTTON_RIGHT_FACE_DOWN); button(15,KEY_Z,'Z',GAMEPAD_BUTTON_RIGHT_FACE_LEFT);
        const auto axis=[&](unsigned index,int negative,int negVk,int positive,int posVk) {
            float value = xi.connected ? xi.axes[index] : 0.f;
            if (rlAny) {
                for (int g=0;g<4;++g) {
                    if (!rlSlots[g].connected) continue;
                    const float rv = rlMapped[g].axes[index];
                    if (std::abs(rv) > std::abs(value)) value = rv;
                }
            }
            if (IsKeyDown(negative) || pressed.at(negative) || isHostVkDown(negVk,focused)) input.keyboardAxes[index]=0;
            if (IsKeyDown(positive) || pressed.at(positive) || isHostVkDown(posVk,focused)) input.keyboardAxes[index]=255;
            if (input.keyboardAxes[index]!=127) {
                input.axes[index]=input.keyboardAxes[index];
                return;
            }
            input.axes[index]=uint8_t(std::clamp(std::lround(127+(value>0?128:127)*value),0l,255l));
        };
        axis(0,KEY_J,'J',KEY_L,'L'); axis(1,KEY_I,'I',KEY_K,'K');
        axis(2,KEY_A,'A',KEY_D,'D'); axis(3,KEY_W,'W',KEY_S,'S');
        constexpr unsigned pressureBits[]{5,7,4,6,12,13,14,15,10,11,8,9};
        for (unsigned i=0;i<12;++i) input.pressure[i]=(input.buttons&(1u<<pressureBits[i]))?0:255;
    }
    writeHostPadHudSnapshot(HostPadHudSnapshot{padSource, input.axes[2], input.axes[3], input.axes[0], input.axes[1], input.buttons});
    static uint16_t previous=0xffff;
    if (input.buttons!=previous) {
        std::cerr << "[host-pad-input] buttons=0x" << std::hex << input.buttons << std::dec
                  << " focused=" << focused << '\n';
        previous=input.buttons;
    }
    drakengard::publishVirtualPadInput(input);
}
