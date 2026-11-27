#pragma once

#include "gs_replay_archive.h"
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>

namespace drakengard {
namespace gsRejectedReplay {

inline std::string_view reasonClass(std::string_view message) noexcept {
    // These planner errors include the draw number before, or the page after, the cause.
    if (message.starts_with("GS replay draw ") && message.find(" samples written depth page ") != message.npos)
        return "GS replay draw samples written depth page";
    if (message.starts_with("GS color upload uses an incompatible layout at page "))
        return "GS color upload uses an incompatible layout";
    if (message.starts_with("GS image upload overlaps ") || message.starts_with("GS color upload overlaps depth page "))
        return message.substr(0, message.find(" page "));
    return message.substr(0, message.find(':'));
}

inline unsigned claim(std::string_view reason) {
    static std::mutex mutex;
    static std::array<std::string, 2> seen;
    static unsigned count = 0;
    const std::lock_guard lock(mutex);
    if (count == seen.size()) return 0;
    for (unsigned i = 0; i < count; ++i)
        if (seen[i] == reason) return 0;
    seen[count] = reason;
    return ++count;
}

inline std::string uniqueName(const std::string& stem, uint64_t collision, const char* extension) {
    return stem + (collision ? "-" + std::to_string(collision) : "") + extension;
}

inline std::string save(const std::filesystem::path& directory, const std::string& stem, const GsReplayFrame& frame) {
    namespace fs = std::filesystem;
    // Exclusive directory creation owns the staging file even if another run stopped mid-write.
    for (uint64_t i = 0;; ++i) {
        const auto stage = directory / uniqueName(stem, i, ".partial");
        const auto partial = stage / "replay.bin";
        std::error_code ec;
        if (!fs::create_directory(stage, ec)) {
            if (!ec || ec == std::errc::file_exists) continue;
            throw std::system_error(ec, "create GS archive staging directory");
        }
        struct Cleanup {
            const fs::path& partial;
            const fs::path& stage;
            ~Cleanup() {
                std::error_code ignored;
                fs::remove(partial, ignored);
                fs::remove(stage, ignored);
            }
        } cleanup{partial, stage};
        std::ofstream file(partial, std::ios::binary);
        if (!file) throw std::runtime_error("Could not open rejected GS archive");
        writeGsReplayArchive(file, frame);
        file.close();
        if (!file) throw std::runtime_error("Could not close rejected GS archive");
        for (uint64_t suffix = 0;; ++suffix) {
            auto name = uniqueName(stem, suffix, ".bin");
            const auto dest = directory / name;
            // Both operations publish the closed file atomically and refuse an existing name.
#ifdef _WIN32
            if (::_wrename(partial.c_str(), dest.c_str()) == 0) return name;
            ec = {errno, std::generic_category()};
#else
            fs::create_hard_link(partial, dest, ec);
            if (!ec) return name;
#endif
            if (ec != std::errc::file_exists) {
                std::error_code statusError;
                if (!fs::exists(fs::symlink_status(dest, statusError)))
                    throw std::system_error(ec, "publish rejected GS archive");
            }
        }
    }
}

} // namespace gsRejectedReplay

// Called on a renderer fallback with the immutable VBlank interval already taken by the window.
inline void retainRejectedGsReplay(const GsReplayFrame& frame, std::string_view message) noexcept {
    if (frame.status != GsReplayFrame::Status::Complete) return;
    const auto* enable = std::getenv("DRAKENGARD_GS_REJECT_ARCHIVES");
    if (!enable || std::string_view(enable) != "1") return;
    const auto* output = std::getenv("DRAKENGARD_FRAME_OUTPUT");
    if (!output || !*output) return;
    unsigned index = 0;
    try {
        const auto reason = gsRejectedReplay::reasonClass(message);
        index = gsRejectedReplay::claim(reason);
        if (!index) return;
        const auto stem = "gs-reject-" + std::to_string(index) + "-" + std::to_string(frame.startTick) +
                          "-" + std::to_string(frame.endTick);
        const auto name = gsRejectedReplay::save(std::filesystem::path(output).parent_path(), stem, frame);
        std::fprintf(stderr, "[gs-reject-archive] index=%u file=%s reason=%.*s\n", index, name.c_str(),
                     static_cast<int>(reason.size()), reason.empty() ? "" : reason.data());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[gs-reject-archive] could not save index=%u tick=%llu: %s\n", index,
                     static_cast<unsigned long long>(frame.endTick), error.what());
    } catch (...) {
        std::fprintf(stderr, "[gs-reject-archive] could not save index=%u tick=%llu\n", index,
                     static_cast<unsigned long long>(frame.endTick));
    }
}

} // namespace drakengard
