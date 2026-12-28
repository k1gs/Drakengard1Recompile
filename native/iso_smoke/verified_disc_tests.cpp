#include "iso_media.h"
#include <windows.h>
#include <array>
#include <cstring>
#include <future>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void expect(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

uint64_t bytesRead() {
    IO_COUNTERS counters{};
    if (!GetProcessIoCounters(GetCurrentProcess(), &counters)) throw std::runtime_error("GetProcessIoCounters");
    return counters.ReadTransferCount;
}

void save(const std::filesystem::path& path, std::span<const uint8_t> bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!output) throw std::runtime_error("Cannot write synthetic image");
}
}

void checkVerifiedDisc(std::span<const uint8_t> fixture) {
    using namespace drakengard;
    namespace fs = std::filesystem;
    constexpr const char fixtureSha[] = "a2981f7ba85f6c59155124c96908202c72633e458fd1c063200c0f0018848b94";
    constexpr const char zerosSha[] = "7de585c3b3e612c693deffe7ec5b1b56d637cff0fa69ce3abfa0a5736cfa7580";
    const auto root = fs::absolute("verified-disc-" + std::to_string(GetCurrentProcessId()));
    expect(fs::create_directory(root), "Fixture directory exists");
    const auto directory = root / "disc", renamed = root / "renamed";
    expect(fs::create_directory(directory), "Cannot create fixture disc directory");
    const auto path = directory / "image.iso", other = root / "other.iso";
    save(path, fixture);
    std::vector<uint8_t> zeros(2 * 1024 * 1024 + 513);
    save(other, zeros);

    const auto start = bytesRead();
    auto launcher = VerifiedDiscFile::acquire(path, fixtureSha);
    const auto hashed = bytesRead() - start;
    expect(launcher && launcher->size() == fixture.size() && hashed >= fixture.size(), "Required full digest missing");
    const auto reuseStart = bytesRead();
    auto iop = VerifiedDiscFile::acquire(launcher, fixtureSha);
    expect(iop == launcher && !openEuropeDisc(launcher) && !VerifiedDiscFile::acquire(launcher, zerosSha),
           "Wrong digest admitted as verified ISO");
    const auto reused = bytesRead() - reuseStart;
    expect(reused == 0, "Digest handoff reread the file");
    auto media = std::make_unique<IsoMedia>(iop);
    launcher.reset();
    iop.reset();

    auto races = std::async(std::launch::async, [&] {
        for (int i = 0; i != 16; ++i) {
            const HANDLE writer = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                              nullptr, OPEN_EXISTING, 0, nullptr);
            if (writer != INVALID_HANDLE_VALUE) {
                CloseHandle(writer);
                throw std::runtime_error("Writer opened the verified object");
            }
            expect(GetLastError() == ERROR_SHARING_VIOLATION, "Unexpected write refusal");
            expect(!MoveFileExW(path.c_str(), (directory / "renamed.iso").c_str(), 0), "Verified object renamed");
            expect(!MoveFileExW(other.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING), "Verified object replaced");
            expect(!MoveFileExW(directory.c_str(), renamed.c_str(), 0), "Verified disc ancestor renamed");
        }
    });
    const auto entry = media->find("TEST.BIN");
    expect(entry && entry->lsn == 24 && entry->size == 6, "Invalid mounted file");
    for (int i = 0; i != 16; ++i) {
        std::array<uint8_t, 2048> sector{};
        expect(media->readSectors(24, 1, sector) && std::memcmp(sector.data(), "abc123", 6) == 0,
               "Mounted file changed during replacement attempt");
    }
    races.get();
    media.reset();
    expect(MoveFileExW(directory.c_str(), renamed.c_str(), 0) != 0 &&
           MoveFileExW(renamed.c_str(), directory.c_str(), 0) != 0, "Directory remained locked after dismount");
    expect(MoveFileExW(other.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0,
           "Image remained locked after dismount");
    const auto freshStart = bytesRead();
    expect(!openEuropeDisc(path) && bytesRead() - freshStart >= zeros.size(), "Standalone Europe pin bypassed");
    expect(!VerifiedDiscFile::acquire(path, fixtureSha), "Replaced path inherited its previous proof");
    expect(VerifiedDiscFile::acquire(path, zerosSha) != nullptr, "Multi-chunk digest incomplete");
    zeros.back() = 1;
    save(path, zeros);
    expect(!VerifiedDiscFile::acquire(path, zerosSha), "Changed last byte accepted");
    const HANDLE writer = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr, OPEN_EXISTING, 0, nullptr);
    expect(writer != INVALID_HANDLE_VALUE, "Cannot open writable fixture");
    const auto blockedStart = bytesRead();
    const auto refused = VerifiedDiscFile::acquire(path, zerosSha);
    CloseHandle(writer);
    expect(!refused && bytesRead() == blockedStart, "Verification proceeded with a live writer");
    fs::remove(path);
    fs::remove(directory);
    fs::remove(root);
    std::cout << "Verified disc full-read bytes=" << hashed << " typed-handoff bytes=" << reused
              << " mount, concurrent replacement, rename, writes, wrong tail and standalone digest passed\n";
}
