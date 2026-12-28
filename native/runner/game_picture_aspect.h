#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace drakengard {

enum class GamePictureAspect { Pal4x3, Wide16x9 };

inline constexpr int gamePictureWidthUnits(GamePictureAspect aspect) {
    return aspect == GamePictureAspect::Wide16x9 ? 16 : 4;
}

inline constexpr int gamePictureHeightUnits(GamePictureAspect aspect) {
    return aspect == GamePictureAspect::Wide16x9 ? 9 : 3;
}

inline constexpr const char* gamePictureAspectName(GamePictureAspect aspect) {
    return aspect == GamePictureAspect::Wide16x9 ? "16:9" : "4:3";
}

inline std::atomic<bool> verifiedWideGamePicture{false};
inline std::atomic<const void*> gamePictureGs{nullptr};

// Called only after the boot ELF digest matches the supported European release.
inline void enableVerifiedGamePicture() {
    const char* option = std::getenv("DRAKENGARD_ASPECT");
    verifiedWideGamePicture.store(!option || std::string_view(option) == "16:9",
                                  std::memory_order_release);
}

inline bool wideGamePicture() {
    return verifiedWideGamePicture.load(std::memory_order_acquire);
}

inline void bindGamePictureGs(const void* gs) {
    if (wideGamePicture()) gamePictureGs.store(gs, std::memory_order_release);
}

inline bool ownsGamePicture(const void* gs) {
    return gs && gamePictureGs.load(std::memory_order_acquire) == gs;
}

// The serialized EE executor installs render matrices and submits its GIF/VIF
// draws. Updating the binding does not change images already drawn or scanned.
inline thread_local bool correctedFieldCameraBound = false;

inline void recordFieldCameraBinding(bool corrected) {
    correctedFieldCameraBound = corrected && wideGamePicture();
}

} // namespace drakengard
