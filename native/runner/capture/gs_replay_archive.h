#pragma once

#include "gs_frame_replay.h"
#include <fstream>
#include <type_traits>

namespace drakengard {

inline constexpr std::array<uint32_t, 4> gsReplayArchiveHeader{
    0x31525347u, sizeof(GSPrimitiveBatch), sizeof(GSTransferCommand), sizeof(GsReplayScanout)
};

// Private capture for replay with the same native ABI. Pixel blocks are stored
// once, including when many consecutive draws share a texture snapshot.
enum class GsReplayArchiveStorage { Compatible, Compact };

inline void writeGsReplayArchive(std::ostream& file, const GsReplayFrame& frame,
                                 GsReplayArchiveStorage storage = GsReplayArchiveStorage::Compatible) {
    const auto write = [&file]<class T>(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        file.write(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    const auto bytes = [&](std::span<const uint8_t> pixels) {
        write(uint32_t(pixels.size()));
        if (!pixels.empty()) file.write(reinterpret_cast<const char*>(pixels.data()), pixels.size());
    };
    std::unordered_map<GsSnapshotStorageKey, uint32_t, GsSnapshotStorageHash> textures;
    bool encoded = false;
    if (std::any_of(frame.draws.begin(), frame.draws.end(), [](const auto& draw) {
            return draw.encoding != GsSnapshotEncoding::Rgba;
        })) {
        // GSR1 tools bound all decoded blocks together at 272 MiB and cap
        // the complete file at 320 MiB. Keep GSR1 whenever it remains readable.
        uint64_t decoded = frame.initialVramBytes().size();
        for (const auto& upload : frame.colorUploads) decoded += upload.pixels.size();
        for (const auto& draw : frame.draws) {
            if (draw.rgba && textures.try_emplace(draw.storageKey(), 0).second)
                decoded += draw.encoding == GsSnapshotEncoding::Rgba ? draw.storedBytes().size() :
                    uint64_t(draw.batch.state.textureWidth) * draw.batch.state.textureHeight * 4;
        }
        const uint64_t fileBytes = decoded + sizeof(gsReplayArchiveHeader) + 2 * sizeof(uint64_t) +
            sizeof(GsReplayScanout) + 3 * sizeof(uint32_t) + GsReplayFrame::PageCount +
            frame.draws.size() * (sizeof(GSPrimitiveBatch) + 2 + sizeof(uint32_t)) + textures.size() * sizeof(uint32_t) +
            frame.colorUploads.size() * (sizeof(GSTransferCommand) + 3 * sizeof(uint32_t));
        encoded = storage == GsReplayArchiveStorage::Compact || decoded > 272ull * 1024 * 1024 ||
                  fileBytes > 320ull * 1024 * 1024;
        textures.clear();
    }
    auto header = gsReplayArchiveHeader;
    if (encoded) header[0] = 0x32525347u; // GSR2 adds one storage encoding per draw.
    write(header);
    write(frame.startTick);
    write(frame.endTick);
    write(frame.scanout);
    bytes(frame.initialVramBytes());
    for (std::size_t page = 0; page < GsReplayFrame::PageCount; ++page) write(uint8_t(frame.uploadedPages[page]));

    write(uint32_t(frame.draws.size()));
    for (const auto& draw : frame.draws) {
        write(draw.batch);
        write(uint8_t(draw.status));
        write(uint8_t(draw.matchesVram));
        if (encoded) write(uint8_t(draw.encoding));
        if (draw.rgba) {
            const auto [entry, inserted] = textures.try_emplace(draw.storageKey(), uint32_t(textures.size()) + 1u);
            write(entry->second);
            if (inserted) {
                if (!encoded && draw.encoding != GsSnapshotEncoding::Rgba) {
                    std::vector<uint8_t> oneTexture;
                    bytes(draw.decodedPixels(oneTexture));
                } else {
                    bytes(draw.storedBytes());
                }
            }
        } else {
            write(uint32_t(0));
        }
    }
    write(uint32_t(frame.colorUploads.size()));
    for (const auto& upload : frame.colorUploads) {
        write(uint32_t(upload.beforeDraw));
        write(upload.transfer);
        write(upload.firstPixel);
        bytes(upload.pixels);
    }
    if (!file) throw std::runtime_error("Could not write GS replay archive");
}

}
