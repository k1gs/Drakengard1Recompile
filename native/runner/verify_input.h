#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <variant>

namespace drakengard {
class VerifiedDiscFile;
using VerifiedDisc = std::shared_ptr<const VerifiedDiscFile>;
using DiscInput = std::variant<std::filesystem::path, VerifiedDisc>;

// A digest belongs to this still-open file. Disc readers share the object even
// when the original pathname was a relative path or passed through a junction.
class VerifiedDiscFile final {
public:
    ~VerifiedDiscFile();
    const std::filesystem::path& path() const;
    uint64_t size() const;
    void readAt(uint64_t offset, std::span<uint8_t> destination) const;
    static VerifiedDisc acquire(const DiscInput& input, std::string_view expectedSha256);
private:
    struct Impl;
    explicit VerifiedDiscFile(std::unique_ptr<Impl> state);
    std::unique_ptr<Impl> state;
};

VerifiedDisc openEuropeDisc(const DiscInput& input);
}

bool verifyEuropeElf(const char* path);
bool verifyEuropeIso(const char* path);
bool verifyFileSha256(const char* path, const char* expected);
