#include "gs_p8_page_sprite.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace {

constexpr std::uint8_t destinationDifference = 0x41;
constexpr std::uint8_t sourceProduct = 0x88;

constexpr int floorDiv128(int value) {
    const int quotient = value / 128;
    return value < 0 && value % 128 != 0 ? quotient - 1 : quotient;
}

constexpr std::uint8_t reference(std::uint8_t mode, int src, int dst, int alpha, bool clamp) {
    // Decoded GS ALPHA selectors, independently of the optimized helper.
    // 0x41 is (Cd-Cs)*As/128+Cd. 0x88 is (Cs-0)*As/128+0.
    const int value = mode == destinationDifference ? dst + floorDiv128((dst - src) * alpha)
                                                    : floorDiv128(src * alpha);
    if (clamp) return static_cast<std::uint8_t>(value < 0 ? 0 : value > 255 ? 255 : value);
    const int residue = value % 256;
    return static_cast<std::uint8_t>(residue < 0 ? residue + 256 : residue);
}

static_assert(reference(destinationDifference, 129, 128, 1, true) == 127);
static_assert(reference(destinationDifference, 255, 0, 1, false) == 254);
static_assert(reference(sourceProduct, 255, 0, 255, true) == 255);
static_assert(reference(sourceProduct, 255, 0, 255, false) == 252);

bool check(std::uint8_t mode, bool clamp, unsigned s, unsigned d, unsigned a, unsigned oldAlpha) {
    const std::array<std::uint8_t, 3> src{std::uint8_t(s), std::uint8_t(255u - s), std::uint8_t(29u*s + 91u)};
    const std::array<std::uint8_t, 3> dst{std::uint8_t(d), std::uint8_t(19u*d + 73u), std::uint8_t(255u - d)};
    // Keep a complete neighboring CT32 pixel on both sides at every host alignment.
    std::array<std::uint8_t, 16> bytes{0xda,0x61,0x22,0xc9, 0x4b,0xad,0xd3,0x39,
                                      0x16,0xa8,0x03,0x5c, 0x82,0xe5,0xb9,0x42};
    const unsigned offset = 4u + ((a + s + d) & 3u);
    for (unsigned c=0; c<3; ++c) bytes[offset+c] = dst[c];
    bytes[offset+3] = std::uint8_t(oldAlpha);
    auto expected = bytes;
    for (unsigned c=0; c<3; ++c) expected[offset+c] = reference(mode,src[c],dst[c],a,clamp);
    expected[offset+3] = std::uint8_t(a);

    drakengard::blendGsP8SpriteCt32(bytes.data()+offset,src[0],src[1],src[2],std::uint8_t(a),mode,clamp);
    if (bytes == expected) return true;
    for (std::size_t i=0; i<bytes.size(); ++i) {
        if (bytes[i] == expected[i]) continue;
        std::fprintf(stderr,"mode=%02x clamp=%d Cs=%u Cd=%u As=%u Ad=%u pixelOffset=%u byte=%zu expected=%02x got=%02x\n",
                     unsigned(mode),int(clamp),s,d,a,oldAlpha,offset,i,unsigned(expected[i]),unsigned(bytes[i]));
        break;
    }
    return false;
}

} // namespace

int main() {
    constexpr std::array<std::uint8_t, 2> modes{destinationDifference,sourceProduct};
    constexpr std::array<unsigned, 10> edges{0,1,2,63,127,128,129,192,254,255};
    std::uint64_t count = 0;
    for (auto mode : modes) {
        for (bool clamp : {false,true}) {
            for (unsigned a=0; a<256; ++a)
                for (unsigned s=0; s<256; ++s)
                    for (unsigned d=0; d<256; ++d) {
                        const unsigned oldAlpha = (s + 3u*d + 11u*a + 0xa5u) & 255u;
                        if (!check(mode,clamp,s,d,a,oldAlpha)) return 1;
                        ++count;
                    }
            // Destination alpha is independent of all three operands. Vary it
            // over its entire range at the rounding, clamp, and overflow edges.
            for (unsigned a : edges)
                for (unsigned s : edges)
                    for (unsigned d : edges)
                        for (unsigned oldAlpha=0; oldAlpha<256; ++oldAlpha) {
                            if (!check(mode,clamp,s,d,a,oldAlpha)) return 1;
                            ++count;
                        }
        }
    }
    std::printf("%llu CT32 ALPHA pixel comparisons passed\n",static_cast<unsigned long long>(count));
    return 0;
}
