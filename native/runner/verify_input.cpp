#include "verify_input.h"
#include <algorithm>
#include <array>
#include <mutex>
#include <stdexcept>
#include <string>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#endif

namespace {
constexpr std::string_view EuropeIsoSha256 = "73d3a3e7261ecfb134efbcf84c1b47278817e927dc62b5982f9bf95802be4706";

bool validDigest(std::string_view expected) {
    return expected.size() == 64 && expected.find_first_not_of("0123456789abcdef") == expected.npos;
}

#ifdef _WIN32
struct InputHandle {
    HANDLE handle = INVALID_HANDLE_VALUE;
    explicit InputHandle(const std::filesystem::path& path) : handle(CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)) {}
    ~InputHandle() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    InputHandle(const InputHandle&) = delete;
    InputHandle& operator=(const InputHandle&) = delete;
};

struct HashHandles {
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    ~HashHandles() {
        if (hash) BCryptDestroyHash(hash);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    }
};

bool matchesDigest(HANDLE input, std::string_view expected, uint64_t& bytesHashed) {
    if (input == INVALID_HANDLE_VALUE || GetFileType(input) != FILE_TYPE_DISK) return false;
    HashHandles handles;
    if (BCryptOpenAlgorithmProvider(&handles.algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ||
        BCryptCreateHash(handles.algorithm, &handles.hash, nullptr, 0, nullptr, 0, 0) < 0) return false;
    constexpr DWORD chunk = 1024 * 1024;
    auto buffer = std::make_unique_for_overwrite<unsigned char[]>(chunk);
    for (;;) {
        DWORD count{};
        if (!ReadFile(input, buffer.get(), chunk, &count, nullptr)) return false;
        if (!count) break;
        if (BCryptHashData(handles.hash, buffer.get(), count, 0) < 0) return false;
        bytesHashed += count;
    }
    std::array<unsigned char, 32> digest{};
    if (BCryptFinishHash(handles.hash, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0) return false;
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < digest.size(); ++i) {
        if (hex[digest[i] >> 4] != expected[2*i] || hex[digest[i] & 15] != expected[2*i+1]) return false;
    }
    return true;
}

std::filesystem::path resolvedDiscPath(HANDLE handle) {
    // Resolve the complete original path on the opened object. Legacy EE
    // readers accepting only a pathname do not re-traverse caller-supplied links.
    constexpr DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_DOS;
    const DWORD length = GetFinalPathNameByHandleW(handle, nullptr, 0, flags);
    if (!length) return {};
    std::wstring name(length, L'\0');
    const DWORD count = GetFinalPathNameByHandleW(handle, name.data(), length, flags);
    if (!count || count >= length) return {};
    name.resize(count);
    return name;
}
#endif
}

namespace drakengard {
struct VerifiedDiscFile::Impl {
#ifdef _WIN32
    explicit Impl(const std::filesystem::path& input) : file(input) {}
    InputHandle file;
    mutable std::mutex readMutex;
#endif
    std::filesystem::path resolvedPath;
    std::string digest;
    uint64_t bytesHashed{};
};

VerifiedDiscFile::VerifiedDiscFile(std::unique_ptr<Impl> data) : state(std::move(data)) {}
VerifiedDiscFile::~VerifiedDiscFile() = default;
const std::filesystem::path& VerifiedDiscFile::path() const { return state->resolvedPath; }
uint64_t VerifiedDiscFile::size() const { return state->bytesHashed; }

VerifiedDisc VerifiedDiscFile::acquire(const DiscInput& input, std::string_view expectedSha256) {
    if (!validDigest(expectedSha256)) return {};
    if (const auto* proof = std::get_if<VerifiedDisc>(&input))
        return *proof && (*proof)->state->digest == expectedSha256 ? *proof : VerifiedDisc{};
#ifdef _WIN32
    auto file = std::make_unique<Impl>(std::get<std::filesystem::path>(input));
    if (!matchesDigest(file->file.handle, expectedSha256, file->bytesHashed)) return {};
    file->resolvedPath = resolvedDiscPath(file->file.handle);
    if (file->resolvedPath.empty()) return {};
    file->digest = expectedSha256;
    return VerifiedDisc(new VerifiedDiscFile(std::move(file)));
#else
    return {};
#endif
}

void VerifiedDiscFile::readAt(uint64_t offset, std::span<uint8_t> destination) const {
    if (offset > size() || destination.size() > size() - offset) throw std::runtime_error("Disc extent exceeds verified file");
#ifdef _WIN32
    if (destination.empty()) return;
    std::lock_guard lock(state->readMutex);
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(state->file.handle, position, nullptr, FILE_BEGIN))
        throw std::runtime_error("Cannot seek in verified disc");
    while (!destination.empty()) {
        const DWORD request = static_cast<DWORD>(std::min<size_t>(destination.size(), MAXDWORD));
        DWORD count{};
        if (!ReadFile(state->file.handle, destination.data(), request, &count, nullptr) || !count)
            throw std::runtime_error("Short verified disc read");
        destination = destination.subspan(count);
    }
#else
    throw std::runtime_error("Verified disc reads unsupported");
#endif
}

VerifiedDisc openEuropeDisc(const DiscInput& input) {
    return VerifiedDiscFile::acquire(input, EuropeIsoSha256);
}
}

bool verifyFileSha256(const char* path, const char* expected) {
    if (!path || !expected || !validDigest(expected)) return false;
#ifdef _WIN32
    InputHandle file(path);
    uint64_t count{};
    return matchesDigest(file.handle, expected, count);
#else
    return false;
#endif
}

bool verifyEuropeElf(const char* path) {
    return verifyFileSha256(path, "065a94591d295bb936a8dca92e722c3bd72cd05848c7274b26d572b0f782e918");
}

bool verifyEuropeIso(const char* path) {
    return path && drakengard::openEuropeDisc(std::filesystem::path(path)) != nullptr;
}
