#include "gs_cpu_fastpath.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>

int main() {
    // All A/B/D RGB and C alpha selectors take values in [0,255].
    for (int value = -509; value <= 763; ++value) {
        if (drakengard::packGsBlendChannel(value, true) != std::clamp(value, 0, 255) ||
            drakengard::packGsBlendChannel(value, false) != (value & 255)) return 1;
    }
    for (const bool clampColor : {false, true}) {
        for (unsigned alpha = 0; alpha < 256; ++alpha) {
            for (unsigned src = 0; src < 256; ++src) {
                const unsigned dst = 255 - src;
                const auto channel = [&](int source, int destination) {
                    // Floor division in the signed GS blend precedes byte conversion.
                    const int product = (source - destination) * int(alpha);
                    const int scaled = product >= 0 ? product / 128 : -((-product + 127) / 128);
                    const int value = destination + scaled;
                    return uint8_t(clampColor ? std::clamp(value, 0, 255) : (value & 255));
                };
                std::array<uint8_t, 4> pixel{uint8_t(dst), uint8_t(src), 99, 61};
                const std::array<uint8_t, 4> expected{channel(src, dst), channel(dst, src),
                                                     channel(127, 99), uint8_t(alpha)};
                drakengard::blendGsCt32SourceAlpha(pixel.data(), uint8_t(src), uint8_t(dst),
                                                  127, uint8_t(alpha), clampColor);
                if (pixel != expected) return 2;
            }
        }
    }
    std::cout << "GS signed RGB wrap and saturation passed\n";
}
