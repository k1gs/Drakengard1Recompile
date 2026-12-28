#include "pal_world_camera.h"
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
void require(bool ok) { if (!ok) throw std::runtime_error("PAL field camera contract"); }
}

int main() {
    using namespace drakengard;
    const float depth = 80.0f, focal = 633.0f;
    const auto project = [&](float x, float y, float xScale) {
        return std::array<float,2>{x*focal*xScale/depth, y*focal/depth};
    };
    for (float x : {-48.0f, 0.0f, 48.0f}) {
        const auto original = project(x, 12, 1);
        const auto wide = project(x, 12, palWideProjectionScale);
        require(std::abs(wide[0] - original[0]*.75f) < .00005f && wide[1] == original[1]);
        if (x != 0) require(std::abs(original[0]) > 320 && std::abs(wide[0]) < 320);
    }
    require(std::abs(palWideCameraWidth * palWideProjectionScale - 640.0f) < .0001f);
    require(std::abs(palWideCameraHalfWidth * palWideProjectionScale - 320.0f) < .0001f);

    std::vector<uint8_t> ram(0x5def00);
    for (size_t i=0;i<64;++i) ram[palFieldProjection+i]=static_cast<uint8_t>(i+1);
    std::memcpy(ram.data()+0x5ded80,ram.data()+palFieldProjection,64);
    PalWorldCameraReceipt proof;
    const auto bound = [&] { return proof.bound(ram.data(),palFieldProjection,palFieldViewProjection,0x146584); };
    const auto begin = [&] { proof.begin(ram.data(),palFieldProjection,palFieldProjectionReturn,0x120000); };
    const auto finish = [&] { proof.finish(ram.data(),palFieldProjection,palFieldProjectionReturn,0x120000); };
    begin(); finish(); require(!bound());
    verifiedWideGamePicture.store(true);
    begin(); require(!bound());
    proof.finish(ram.data(),palFieldProjection,palFieldProjectionReturn,0x120100); require(!bound());
    finish(); require(bound());
    require(!proof.bound(ram.data(),palFieldProjection,palFieldViewProjection+64,0x146584));
    require(!proof.bound(ram.data(),palFieldProjection,palFieldViewProjection,0x123456));
    ram[0x5ded80+55] ^= 1; require(!bound());
    ram[0x5ded80+55] ^= 1; require(bound());
    proof.begin(ram.data(),palFieldProjection,0x23c294,0x120000); require(!bound());
    begin(); finish(); verifiedWideGamePicture.store(false); require(!bound());
}
