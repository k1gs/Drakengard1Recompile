#pragma once

#include "host_frame_presenter.h"
#include "external/glad.h"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>

namespace drakengard {

// Render targets have their origin at the bottom. Both the window and the
// screenshot sample precisely the rectangle selected by the active GS scanout.
inline void drawGsDisplayTexture(Texture2D texture, int activeRows, float width, float height,
                                 GamePictureAspect format = GamePictureAspect::Pal4x3) {
    const Rectangle source{0, float(texture.height - activeRows), float(texture.width), -float(activeRows)};
    const bool blend = glIsEnabled(GL_BLEND);
    rlDrawRenderBatchActive();
    rlDisableColorBlend();
    DrawTexturePro(texture, source, fitGamePicture(width, height, format), {}, 0, WHITE);
    rlDrawRenderBatchActive();
    if (blend) rlEnableColorBlend();
}

// The capture uses the same canvas as the game window. Original menu art
// keeps its proportions inside that canvas. The caller owns the RGB image.
inline Image readGsDisplayImage(Texture2D texture, int activeRows,
                                GamePictureAspect format = GamePictureAspect::Pal4x3) {
    if (!texture.id || texture.width <= 0 || activeRows <= 0 || activeRows > texture.height) return {};
    const auto canvas = wideGamePicture() ? GamePictureAspect::Wide16x9 : format;
    const int widthUnits = gamePictureWidthUnits(canvas);
    const int units = 1 + (texture.width - 1) / widthUnits;
    if (units > std::numeric_limits<int>::max() / widthUnits) return {};
    const int width = units * widthUnits, height = units * gamePictureHeightUnits(canvas);
    if (width > std::numeric_limits<int>::max() / height / 4) return {};
    const auto target = LoadRenderTexture(width, height);
    if (!target.id || !rlFramebufferComplete(target.id)) {
        if (target.id) UnloadRenderTexture(target);
        return {};
    }
    BeginTextureMode(target);
    ClearBackground(BLACK);
    drawGsDisplayTexture(texture, activeRows, float(width), float(height), format);
    EndTextureMode();
    Image image = LoadImageFromTexture(target.texture);
    UnloadRenderTexture(target);
    if (!image.data) return {};
    if (image.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8) {
        UnloadImage(image);
        return {};
    }
    // The displayed GS RGB is opaque. Pack away the guest alpha byte without
    // mixing it into RGB, then turn the readback into top-down PNG rows.
    auto* bytes = static_cast<unsigned char*>(image.data);
    for (std::size_t pixel = 0; pixel < std::size_t(width) * height; ++pixel)
        std::memmove(bytes + pixel * 3, bytes + pixel * 4, 3);
    image.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8;
    const auto stride = std::size_t(width) * 3;
    for (int y = 0; y < height / 2; ++y)
        std::swap_ranges(bytes + y * stride, bytes + (y + 1) * stride, bytes + (height - 1 - y) * stride);
    return image;
}

} // namespace drakengard
