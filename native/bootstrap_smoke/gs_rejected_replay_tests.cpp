#include "capture/gs_rejected_replay.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>

namespace {
namespace fs = std::filesystem;
using drakengard::GsReplayFrame;
using drakengard::retainRejectedGsReplay;

void require(bool pass, const char* message) {
    if (!pass) throw std::runtime_error(message);
}

void env(const char* name, const std::string& value) {
#ifdef _WIN32
    require(_putenv_s(name, value.c_str()) == 0, "Cannot set test environment");
#else
    require((value.empty() ? unsetenv(name) : setenv(name, value.c_str(), 1)) == 0, "Cannot set test environment");
#endif
}

std::string read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    require(file.is_open(), "Expected archive or sentinel file is absent");
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::string normal(const GsReplayFrame& frame) {
    std::ostringstream out(std::ios::binary);
    drakengard::writeGsReplayArchive(out, frame);
    return out.str();
}

void setOutput(const fs::path& directory) {
    env("DRAKENGARD_FRAME_OUTPUT", (directory / "frame.ppm").string());
}

void check(const fs::path& dir, bool failure) {
    GsReplayFrame frame;
    frame.startTick = 70; frame.endTick = 71;
    std::vector<uint8_t> vram(GSMem::MEMORY_SIZE, 0x71);
    frame.sharedInitialVram = std::make_shared<drakengard::GsVBlankVram>(vram);
    frame.uploadedPages.set(14);
    frame.scanout.kind = drakengard::GsReplayScanout::Kind::Direct;
    frame.scanout.width = 640; frame.scanout.readHeight = 256;
    frame.draws.resize(2);
    frame.draws[0].rgba = std::make_shared<const std::vector<uint8_t>>(16, 0xb5);
    frame.draws[1].rgba = frame.draws[0].rgba;
    GsReplayFrame::ColorUpload upload{};
    upload.beforeDraw=1; upload.firstPixel=1; upload.pixels={0x80,0x23,0x12,0xff};
    frame.colorUploads.push_back(upload);
    constexpr auto primitive = "Unsupported GS primitive or framebuffer state: FBP=32";
    constexpr auto otherPrimitive = "Unsupported GS primitive or framebuffer state: FBP=7";
    constexpr auto depth = "GS replay draw addresses an unsupported depth surface";
    setOutput(dir);
    env("DRAKENGARD_GS_REJECT_ARCHIVES", ""); retainRejectedGsReplay(frame, primitive);
    env("DRAKENGARD_GS_REJECT_ARCHIVES", "0"); retainRejectedGsReplay(frame, primitive);
    env("DRAKENGARD_GS_REJECT_ARCHIVES", "1");
    env("DRAKENGARD_FRAME_OUTPUT", ""); retainRejectedGsReplay(frame, primitive);
    setOutput(dir);
    frame.status = GsReplayFrame::Status::BudgetExceeded;
    retainRejectedGsReplay(frame, depth);
    require(fs::is_empty(dir), "Disabled or incomplete frame performed file I/O");
    frame.status = GsReplayFrame::Status::Complete;
    if (failure) {
        const auto blocked = dir/"regular-file";
        std::ofstream(blocked) << "existing";
        setOutput(blocked);
        retainRejectedGsReplay(frame, primitive);
        setOutput(dir);
        retainRejectedGsReplay(frame, otherPrimitive);
        retainRejectedGsReplay(frame, depth);
        require(read(blocked) == "existing" && read(dir/"gs-reject-2-70-71.bin") == normal(frame),
                "Failed capture damaged existing data or blocked subsequent CPU fallback sampling");
        require(std::distance(fs::directory_iterator(dir), {}) == 2, "A failed reason was attempted more than once");
        return;
    }
    const auto previous = dir/"gs-reject-1-70-71.bin";
    const auto abandoned = dir/"gs-reject-1-70-71.partial";
    std::ofstream(previous) << "previous capture";
    fs::create_directory(abandoned);
    std::ofstream(abandoned/"replay.bin") << "previous incomplete capture";
    retainRejectedGsReplay(frame, primitive);
    require(read(previous) == "previous capture" && read(abandoned/"replay.bin") == "previous incomplete capture",
            "Capture overwrote prior archive or staging data");
    require(read(dir/"gs-reject-1-70-71-1.bin") == normal(frame), "First archive differs from the original serializer");
    frame.startTick = 71; frame.endTick = 72;
    retainRejectedGsReplay(frame, otherPrimitive);
    frame.startTick = 80; frame.endTick = 81;
    retainRejectedGsReplay(frame, depth);
    require(read(dir/"gs-reject-2-80-81.bin") == normal(frame), "Second archive does not describe its own interval");
    frame.startTick=84; frame.endTick=85;
    retainRejectedGsReplay(frame, "GS perspective texture coordinates outside supported range: 19,-7,0");
    require(std::distance(fs::directory_iterator(dir), {}) == 4, "Unexpected third archive or staging residue");
    using drakengard::gsRejectedReplay::reasonClass;
    require(reasonClass("GS replay draw 1 samples written depth page 43") ==
            reasonClass("GS replay draw 52 samples written depth page 192"), "Draw indices split a single cause");
    require(reasonClass("GS image upload overlaps color page 37 (base=8)") !=
            reasonClass("GS image upload overlaps depth page 37 (base=8)"), "Different affected surfaces merged");
}
}

int main(int argc, char**) {
    try {
        const auto parent = fs::canonical(fs::current_path());
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        auto dir = parent / ("gs-rejected-replay-test-"+std::to_string(stamp));
        require(fs::create_directory(dir), "Could not reserve a fresh test directory");
        check(dir, argc > 1);
        require(fs::canonical(dir).parent_path() == parent, "Test output escaped its working directory");
        fs::remove_all(dir);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
