#include "gs_frame_replay.h"
#include "capture/gs_replay_archive.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {
using Capture = drakengard::GsFrameReplayCapture;
using Frame = drakengard::GsReplayFrame;
using Interval = drakengard::GsVBlankInterval;
using Snapshot = drakengard::GsTextureSnapshot;

void require(bool pass, const char* message) {
    if (!pass) throw std::runtime_error(message);
}

GSPresentationRequest request(uint64_t tick, unsigned page) {
    GSPresentationRequest r{};
    r.vsyncTick = tick;
    r.pmode = 1;
    r.dispfb1 = page | (uint64_t{1} << 9);
    r.display1 = (uint64_t{63} << 32) | (uint64_t{31} << 44);
    r.contextFrames[0] = {page, 1, GS_PSM_CT32, 0};
    return r;
}

void draw(Capture& capture, const void* owner, uint8_t red, const std::vector<uint8_t>& vram) {
    GSPrimitiveBatch batch{};
    batch.vertexCount = 1;
    batch.state.prim.type = GS_PRIM_POINT;
    batch.vertices[0].r = red;
    capture.draw(owner, batch, [&] { return Snapshot{batch, Snapshot::Status::Untextured, {}}; }, vram);
    const auto cpuStart = Capture::Clock::now();
    capture.recordCpuDraw(owner, cpuStart, Capture::Clock::now());
}

void verifyInterval(const Interval& interval, uint64_t start, const GSPresentationRequest& last,
                    const std::vector<uint8_t>& seed, const std::vector<uint8_t>& final,
                    std::initializer_list<uint8_t> red) {
    const auto& frame = interval.frame;
    require(frame.status == Frame::Status::Complete && frame.startTick == start && frame.endTick == last.vsyncTick,
            "Incorrect interval bounds or status");
    require(interval.request.vsyncTick == last.vsyncTick && interval.request.dispfb1 == last.dispfb1 &&
            interval.request.contextFrames[0].fbp == last.contextFrames[0].fbp,
            "Scanout registers came from a different VBlank");
    require(std::ranges::equal(frame.initialVramBytes(), seed) && interval.finalVram &&
            std::ranges::equal(interval.finalVram->bytes(), final), "Incorrect start or end VRAM");
    require(frame.draws.size() == red.size(), "Wrong draw count in completed VBlank interval");
    auto expected = red.begin();
    for (const auto& entry : frame.draws)
        require(entry.batch.vertices[0].r == *expected++, "Commands crossed a VBlank or changed order");
}

void delayedWindow() {
    int backend = 0, foreign = 0;
    Capture immediate, delayed;
    auto both = {&immediate, &delayed};
    std::vector<uint8_t> initial(GSMem::MEMORY_SIZE, 0xa5);
    auto firstEnd = initial;
    firstEnd[7] = 0xe1;
    auto secondEnd = firstEnd;
    secondEnd.back() = 0x4b;
    auto workingVram = initial;
    const auto req0 = request(40, 10), req1 = request(41, 11), req2 = request(42, 12);
    for (auto* capture : both) {
        require(capture->armVBlank(3 * sizeof(Snapshot)) && capture->vblankActive(), "VBlank capture did not arm");
        capture->closeVBlank(&backend, req0, workingVram, true);
        require(!capture->takeVBlank(&backend), "First VBlank prematurely published a frame");
        draw(*capture, &backend, 0xe1, workingVram);
        capture->guestFence(&backend, drakengard::GsDrawFence::Finish);
        capture->guestFence(&foreign, drakengard::GsDrawFence::Readback);
    }
    workingVram = firstEnd;
    for (auto* capture : both) {
        require(!capture->boundary(&backend, 777, workingVram, true), "Window polling closed the producer interval");
        capture->closeVBlank(&backend, req1, workingVram, true);
        require(!capture->takeVBlank(&foreign), "Foreign backend consumed a completed interval");
    }
    auto first = immediate.takeVBlank(&backend);
    require(first.has_value(), "Immediate window did not receive the first interval");
    const auto& timeline = first->frame.drawOverlap;
    require(timeline.commands == 1 && timeline.fences[0] == 1 && timeline.fences[1] == 1 &&
            timeline.fences[4] == 0, "Foreign readback or guest fence attributed to the wrong owner");
    {
        auto owned = first->frame;
        owned.sharedInitialVram.reset();
        owned.initialVram = initial;
        std::ostringstream archivedShared, archivedOwned;
        drakengard::writeGsReplayArchive(archivedShared, first->frame);
        drakengard::writeGsReplayArchive(archivedOwned, owned);
        require(archivedShared.str() == archivedOwned.str(), "Shared initial VRAM changed archive bytes");
    }
    for (auto* capture : both) {
        draw(*capture, &backend, 0x4b, workingVram);
        capture->closeVBlank(&backend, request(41, 99), workingVram, true); // Duplicate after the draw.
        capture->closeVBlank(&foreign, request(91, 99), workingVram, true);
        draw(*capture, &backend, 0x15, workingVram);
    }
    require(!immediate.takeVBlank(&backend), "Duplicate tick or foreign producer created a frame");
    workingVram = secondEnd;
    for (auto* capture : both) capture->closeVBlank(&backend, req2, workingVram, true);
    workingVram.front() ^= 0xff; // Neither published seed may refer to the producer's live storage.
    verifyInterval(*first, 40, req1, initial, firstEnd, {0xe1});
    for (auto* capture : both) {
        auto newest = capture->takeVBlank(&backend);
        require(newest.has_value(), "Missing second producer interval");
        verifyInterval(*newest, 41, req2, firstEnd, secondEnd, {0x4b, 0x15});
        const auto stats = capture->vblankStats();
        require(stats.boundaryVramBytes == 3 * initial.size() && stats.leadingVramBytes == 0,
                "A populated boundary read the same guest VRAM twice");
        require(stats.sharedBoundaries == 2, "Window polling changed snapshot sharing");
        if (capture == &immediate)
            require(first->finalVram == newest->frame.sharedInitialVram &&
                    first->finalVram->bytes().data() == newest->frame.initialVramBytes().data(),
                    "Previous end and next initial VRAM have different storage");
        require(stats.superseded == (capture == &delayed ? 1u : 0u), "Window lag counted as a producer failure");
        require(std::all_of(stats.rejected.begin(), stats.rejected.end(), [](uint64_t n) { return n == 0; }),
                "Valid, foreign or duplicate boundary reported a rejection");
        capture->closeVBlank(&backend, request(43, 13), workingVram, true);
        require(!capture->takeVBlank(&backend), "Empty interval published a replay");
    }
}

void leadingWritesAndEmptyIntervals() {
    int backend = 0;
    Capture capture;
    std::vector<uint8_t> vram(GSMem::MEMORY_SIZE);
    require(capture.armVBlank(2 * sizeof(Snapshot)), "Could not arm leading-write test");
    capture.closeVBlank(&backend, request(10, 0), vram, true);
    capture.closeVBlank(&backend, request(11, 1), vram, true);
    require(capture.vblankStats().boundaryVramBytes == vram.size() && !capture.takeVBlank(&backend),
            "Clean undrawn interval copied or published VRAM");
    capture.vramWrite(&backend);
    vram.front() = 1;
    capture.closeVBlank(&backend, request(12, 2), vram, true);
    auto initial = vram;
    draw(capture, &backend, 1, vram);
    vram.back() = 2;
    auto firstEnd = vram;
    capture.closeVBlank(&backend, request(13, 3), vram, true);

    GSTransferCommand leadingUpload{};
    leadingUpload.bitbltbuf.dpsm = GS_PSM_CT32;
    leadingUpload.bitbltbuf.dbw = 1;
    leadingUpload.trxreg.rrw = leadingUpload.trxreg.rrh = 1;
    const std::array<uint8_t, 4> pixels{3, 0, 0, 0};
    capture.imageUpload(&backend, leadingUpload, 0, pixels);
    vram.front() = 3;
    auto retained = capture.takeVBlank(&backend);
    require(retained.has_value(), "Leading upload dropped the previous interval");
    auto nextSeed = vram;
    draw(capture, &backend, 3, vram);
    vram.back() = 4;
    capture.closeVBlank(&backend, request(14, 4), vram, true);
    auto next = capture.takeVBlank(&backend);
    require(next.has_value(), "No interval after a leading upload");
    verifyInterval(*retained, 12, request(13, 3), initial, firstEnd, {1});
    verifyInterval(*next, 13, request(14, 4), nextSeed, vram, {3});
    const auto stats = capture.vblankStats();
    require(stats.boundaryVramBytes == 4 * vram.size() && stats.leadingVramBytes == vram.size() &&
            stats.unchangedEmptyIntervals == 1 && stats.sharedBoundaries == 2 &&
            next->frame.initialVramBytes().data() != retained->finalVram->bytes().data(),
            "Incorrect dirty empty or leading-write copy count");
    draw(capture, &backend, 4, vram);
    capture.vramWrite(&backend); // The current interval is rejected, but its final VRAM still exists.
    vram[17] = 6;
    capture.closeVBlank(&backend, request(15, 5), vram, true);
    auto afterFailure = vram;
    draw(capture, &backend, 7, vram);
    vram.back() = 8;
    capture.closeVBlank(&backend, request(16, 6), vram, true);
    auto recovered = capture.takeVBlank(&backend);
    require(recovered.has_value(), "Rejected predecessor suppressed a valid interval");
    verifyInterval(*recovered, 15, request(16, 6), afterFailure, vram, {7});
    require(capture.vblankStats().rejected[static_cast<size_t>(Frame::Status::VramWrite)] == 1,
            "Reusing rejected predecessor end VRAM hid the original failure");
}

void scaleIndependentClip() {
    GSPrimitiveBatch b{};
    b.vertexCount = 3; b.state.prim.type = GS_PRIM_TRIANGLE; b.state.prim.tme = true;
    b.state.context.frame = {10, 1, GS_PSM_CT32, 0};
    b.state.context.scissor = {5, 7, 5, 7};
    b.state.context.xyoffset = {0x100f, 0x101f};
    const auto set = [&](unsigned i, float x, float y) {
        b.vertices[i].x = x + 256; b.vertices[i].y = y + 257;
    };
    set(0,-10,5); set(1,-2,8); set(2,3,7);
    require(drakengard::gsReplayOutsideScissor(b), "Negative projected X escaped clip");
    set(2,3.0625f,7);
    require(!drakengard::gsReplayOutsideScissor(b), "Rounded edge guard was discarded");
    set(0,5.0625f,5.0625f); set(1,5.4375f,5.0625f); set(2,5.0625f,5.4375f);
    require(!drakengard::gsReplayOutsideScissor(b), "Subpixel triangle visible at 3x was culled");
    const auto visible = b;
    set(0,6,9); set(1,7,10); set(2,5,11);
    require(drakengard::gsReplayOutsideScissor(b), "Fully separated triangle retained");
    b.state.prim.aa1 = 1;
    require(!drakengard::gsReplayOutsideScissor(b), "Unknown anti-aliased coverage was culled");
    b.state.prim.aa1 = 0;
    b.state.prim.type = GS_PRIM_SPRITE; b.vertexCount = 2;
    require(drakengard::gsReplayOutsideScissor(b), "Separated sprite retained");
    set(1,7,8.9375f);
    require(!drakengard::gsReplayOutsideScissor(b), "Sprite grazing the protected boundary band was culled");
    set(1,7,10);
    b.state.context.zbuf = {13, GS_PSM_Z32, false};
    b.state.context.test = 5u << 16;
    Capture cap;
    std::vector<uint8_t> vram(GSMem::MEMORY_SIZE);
    int owner{}, calls{};
    require(cap.armVBlank(8192), "Cannot arm clipped capture");
    cap.closeVBlank(&owner, request(3, 10), vram, true);
    cap.draw(&owner, b, [&] { ++calls; return Snapshot{b, Snapshot::Status::Unsupported, {}}; }, vram);
    GSTransferCommand t{}; t.bitbltbuf = {}; t.bitbltbuf.dbp = 400 * 32; t.bitbltbuf.dbw = 1;
    t.trxreg = {1, 1};
    const std::array<uint8_t,4> pixels{1,2,3,4};
    cap.imageUpload(&owner,t,0,pixels);
    cap.draw(&owner, visible, [&] { ++calls; return Snapshot{visible, Snapshot::Status::Decoded,
                                             std::make_shared<std::vector<uint8_t>>(4)}; }, vram);
    cap.closeVBlank(&owner, request(4, 10), vram, true);
    auto interval = cap.takeVBlank(&owner);
    require(interval && calls == 1 && interval->frame.draws.size() == 2 &&
            interval->frame.draws[0].status == Snapshot::Status::OutsideScissor &&
            interval->frame.draws[0].batch.state.context.zbuf.zbp == 13 &&
            interval->frame.colorUploads.size() == 1 && interval->frame.colorUploads[0].beforeDraw == 1 &&
            cap.vblankStats().clippedTexturedDraws == 1, "Culling lost the draw or reordered its following upload");
    auto& frame = interval->frame;
    frame.scanout.kind = drakengard::GsReplayScanout::Kind::Direct;
    frame.scanout.source = b.state.context.frame; frame.scanout.width = 64; frame.scanout.readHeight = 32;
    for (int scale : {1,2,3,4}) {
        const auto plan = drakengard::planGsReplay(frame,scale);
        require(plan.passes[0].clipped && !plan.passes[1].clipped, "Invalid draw survived only at some scales");
    }
    frame.draws[0].batch = visible;
    try { drakengard::planGsReplay(frame,3); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Accepted a forged visible outside-scissor marker");
}

void separatedAntialiasedLine() {
    GSPrimitiveBatch line{};
    line.vertexCount = 2;
    line.state.prim.type = GS_PRIM_LINESTRIP;
    line.state.prim.aa1 = true;
    auto& c = line.state.context;
    c.frame = {10, 1, GS_PSM_CT32, 0};
    c.scissor = {4, 12, 4, 12};
    c.xyoffset = {0x1007, 0x1005};
    line.vertices[0].x = line.vertices[1].x = 256.0f + 16.0f;
    line.vertices[0].y = line.vertices[1].y = 256.0f + 6.0f;
    require(drakengard::gsReplayOutsideScissor(line), "Separated AA1 line was retained");
    auto near = line;
    near.vertices[0].x = near.vertices[1].x = 256.0f + 15.375f;
    require(!drakengard::gsReplayOutsideScissor(near), "Fractional-offset guard discarded a near AA1 line");
    auto visible = line;
    visible.vertices[0].x = visible.vertices[1].x = 263.0f;
    require(!drakengard::gsReplayOutsideScissor(visible), "Visible zero-length CPU line was discarded");
    visible.vertices[1].x += 0.0625f;
    require(!drakengard::gsReplayOutsideScissor(visible), "Short visible AA1 line was discarded");

    Capture capture;
    int owner{}, snapshots{};
    std::vector<uint8_t> vram(GSMem::MEMORY_SIZE);
    require(capture.armVBlank(8192), "Cannot arm line capture");
    capture.closeVBlank(&owner, request(12,10), vram, true);
    const auto kick = [&](const GSPrimitiveBatch& b) {
        capture.draw(&owner, b, [&] { ++snapshots; return Snapshot{b, Snapshot::Status::Untextured, {}}; }, vram);
    };
    kick(line);
    GSTransferCommand t{};
    t.bitbltbuf.dbp = 400 * 32; t.bitbltbuf.dbw = 1; t.trxreg = {1,1};
    const std::array<uint8_t,4> pixel{1,2,3,4};
    capture.imageUpload(&owner, t, 0, pixel);
    kick(visible);
    capture.closeVBlank(&owner, request(13,10), vram, true);
    auto interval = capture.takeVBlank(&owner);
    require(interval && snapshots == 1 && interval->frame.draws.size() == 2 &&
            interval->frame.draws[0].status == Snapshot::Status::OutsideScissor &&
            interval->frame.colorUploads.size() == 1 && interval->frame.colorUploads[0].beforeDraw == 1,
            "AA1 culling lost a command or changed its upload ordinal");
    auto& frame = interval->frame;
    frame.scanout.kind = drakengard::GsReplayScanout::Kind::Direct;
    frame.scanout.source = c.frame; frame.scanout.width = 64; frame.scanout.readHeight = 32;
    frame.draws[0].status = Snapshot::Status::Untextured; // Archive captured before AA1 scissor certification.
    for (int scale : {1,2,3,4}) {
        const auto plan = drakengard::planGsReplay(frame,scale);
        require(plan.passes[0].clipped && !plan.passes[1].clipped, "Legacy or visible AA1 draw misclassified");
    }
}


void compactIndexedSnapshots() {
    using drakengard::GsSnapshotEncoding;
    namespace indexed = drakengard::gsIndexedSnapshot;
    for (const auto bits : {indexed::Bits::Four, indexed::Bits::Eight}) {
        const unsigned count = bits == indexed::Bits::Four ? 16 : 256;
        constexpr unsigned pixels = 1024;
        // Two distinct GS indices share RGBA. Other entries differ only in alpha.
        const auto color = [count](unsigned i) { return 0x00112233u | ((i % (count - 1)) << 24); };
        const auto packed = indexed::capture(pixels, bits, [count](unsigned i) { return i % count; }, color);
        const auto permuted = indexed::capture(pixels, bits, [count](unsigned i) { return count - 1 - i % count; },
            [&](unsigned i) { return color(count - 1 - i); });
        require(packed && packed == permuted, "Equal indexed colors with permuted CLUTs produced different storage");
        GSPrimitiveBatch batch{};
        batch.state.prim.tme = true;
        batch.state.context.tex0.psm = bits == indexed::Bits::Four ? GS_PSM_T4 : GS_PSM_T8;
        batch.state.textureWidth = batch.state.textureHeight = 32;
        auto bytes = std::make_shared<const std::vector<uint8_t>>(*packed);
        Snapshot snapshot{batch, Snapshot::Status::Decoded, bytes, false, drakengard::gsLiveTextureEncoding(batch.state, true)};
        std::vector<uint8_t> scratch;
        const auto rgba = snapshot.decodedPixels(scratch);
        for (unsigned i = 0; i < pixels; ++i) {
            const uint32_t expected = color(i % count);
            require(!std::memcmp(&expected, rgba.data() + i * 4, 4), "Compact texture lost a GS color channel");
        }
        const auto key = snapshot.storageKey();
        snapshot.encoding = GsSnapshotEncoding::Rgba;
        require(snapshot.storageKey() != key && !snapshot.validTexturePayload(), "Texture storage type was discarded");
        Frame compact, raw;
        snapshot.encoding = key.encoding;
        compact.draws.push_back(snapshot);
        raw.draws.push_back({batch, Snapshot::Status::Decoded, std::make_shared<const std::vector<uint8_t>>(scratch)});
        std::ostringstream fromCompact(std::ios::binary), fromRaw(std::ios::binary);
        drakengard::writeGsReplayArchive(fromCompact, compact);
        drakengard::writeGsReplayArchive(fromRaw, raw);
        require(fromCompact.str() == fromRaw.str(), "Default compact export changed the GSR1 bytes");
    }
}

void budgetInputsAndDepthState() {
    int backend{};
    std::vector<uint8_t> vram(GSMem::MEMORY_SIZE);
    Capture capture;
    const std::size_t budget = 3 * sizeof(Snapshot) + 128;
    require(capture.armVBlank(budget), "Cannot arm budget attribution");
    capture.closeVBlank(&backend, request(1, 10), vram, true);
    GSPrimitiveBatch batch{};
    batch.vertexCount = 3;
    batch.state.prim.type = GS_PRIM_TRIANGLE;
    batch.state.context.frame = {10, 1, GS_PSM_CT32, 0};
    batch.state.context.scissor = {0, 63, 0, 31};
    batch.vertices[1].x = batch.vertices[2].y = 4;
    auto pixels = [&](unsigned length) {
        batch.state.prim.tme = true;
        batch.state.textureWidth = batch.state.textureHeight = length == 16 ? 2 : 32;
        const auto rgba = std::make_shared<std::vector<uint8_t>>(length);
        capture.draw(&backend, batch, [&] { return Snapshot{batch, Snapshot::Status::Decoded, rgba}; }, vram);
    };
    GSTransferCommand upload{};
    upload.bitbltbuf.dpsm = GS_PSM_CT32;
    upload.trxreg = {1024, 1};
    std::vector<uint8_t> payload(4096);
    pixels(16);
    capture.imageUpload(&backend, upload, 0, std::span(payload).first(4));
    pixels(4096);
    capture.closeVBlank(&backend, request(2, 10), vram, true);
    draw(capture, &backend, 1, vram);
    capture.imageUpload(&backend, upload, 0, payload);
    capture.closeVBlank(&backend, request(3, 10), vram, true);
    const auto counters = capture.vblankStats();
    require(counters.budgetFailures == std::array<uint64_t, 3>{0, 1, 1}, "Wrong budget refusal source");
    const auto& t = counters.firstBudgetFailures[1].value();
    const auto& u = counters.firstBudgetFailures[2].value();
    require(t.tick == 1 && t.required == sizeof(Snapshot) + 4096 && t.drawBytes == sizeof(Snapshot) &&
            t.requestedPsm == GS_PSM_CT32 && t.requestedWidth == 32 && t.requestedHeight == 32 &&
            t.bytesByPsm == std::array<uint64_t, 4>{16, 0, 0, 0} && t.uniqueTextureCapacity >= 16 && !t.compactBytes &&
            t.textureBytes == 16 && t.uploadBytes == sizeof(Frame::ColorUpload) + 4 &&
            t.remaining + t.drawBytes + t.textureBytes + t.uploadBytes == budget, "Incorrect decoded texture budget");
    require(u.tick == 2 && u.required == sizeof(Frame::ColorUpload) + 4096 && u.draws == 1 && !u.uploadBytes,
            "Incorrect upload budget");
    Frame f;
    f.scanout.kind = drakengard::GsReplayScanout::Kind::Direct;
    f.scanout.source = batch.state.context.frame;
    f.scanout.width = 64; f.scanout.readHeight = 32;
    f.initialVram = vram;
    batch.state.prim.tme = false;
    batch.state.context.test = 5u << 16;
    batch.state.context.zbuf = {12, GS_PSM_Z16S, false};
    f.draws.push_back({batch, Snapshot::Status::Untextured, {}});
    batch.state.context.zbuf = {13, GS_PSM_Z32, true};
    f.draws.push_back({batch, Snapshot::Status::Untextured, {}});
    try { drakengard::planGsReplay(f); }
    catch (const drakengard::GsReplayDepthSurfaceError& e) {
        require(e.draw == 1 && e.fbp == 10 && e.requested.zbp == 13 && e.requested.psm == GS_PSM_Z32 &&
                e.prior && e.prior->zbp == 12 && e.prior->psm == GS_PSM_Z16S &&
                e.raster.right > e.raster.left, "Depth surface witness lost its prior binding or bounds");
        return;
    }
    throw std::runtime_error("Unsupported nonempty depth surface was accepted");
}

void cpuBackedAuxiliaryZ24() {
    Frame frame;
    frame.scanout.kind = drakengard::GsReplayScanout::Kind::Direct;
    frame.scanout.source = {0, 1, GS_PSM_CT32, 0};
    frame.scanout.width = 64;
    frame.scanout.readHeight = 32;
    frame.initialVram.resize(GSMem::MEMORY_SIZE);
    const auto sprite = [](uint32_t page, uint32_t stride, uint16_t height) {
        GSPrimitiveBatch b{};
        b.vertexCount = 2;
        b.state.prim.type = GS_PRIM_SPRITE;
        b.vertices[1].x = float(stride * 64);
        b.vertices[1].y = float(height);
        auto& ctx = b.state.context;
        ctx.frame = {page, stride, GS_PSM_CT32, 0};
        ctx.scissor = {0, uint16_t(stride * 64 - 1), 0, uint16_t(height - 1)};
        ctx.test = 3u << 16;
        ctx.zbuf.zmask = true;
        return Snapshot{b, Snapshot::Status::Untextured, {}};
    };
    frame.draws.push_back(sprite(18, 4, 192));
    auto z24 = sprite(20, 2, 128);
    z24.batch.state.context.zbuf = {32, GS_PSM_Z24, false};
    frame.draws.push_back(z24);
    auto screen = sprite(0, 1, 32);
    screen.batch.state.prim.tme = screen.batch.state.prim.fst = true;
    screen.batch.state.context.tex0.tbp0 = 20 * GSMem::BLOCKS_PER_PAGE;
    screen.batch.state.context.tex0.tbw = 2;
    screen.rgba = std::make_shared<const std::vector<uint8_t>>(4, 0x73);
    screen.status = Snapshot::Status::Decoded;
    frame.draws.push_back(screen);
    // This is the final physical page of the packed 128x128 depth attachment.
    frame.uploadedPages.set(39);
    const auto plan = drakengard::planGsReplay(frame);
    require(plan.surfaces.size() == 3 && !plan.surfaces[0].sampledFromCpu && plan.surfaces[1].sampledFromCpu &&
            plan.surfaces[2].sampledFromCpu && plan.surfaces[2].depthEnd() == 40 && !plan.passes[2].textureSurface,
            "CPU-backed Z24 alias did not retain its draw-time texture or page geometry");
    for (bool readOnly : {false, true}) {
        auto primary = frame;
        auto& ctx = primary.draws.back().batch.state.context;
        ctx.zbuf = {32, GS_PSM_Z24, readOnly};
        ctx.test = readOnly ? 5u << 16 : 3u << 16;
        try { (void)drakengard::planGsReplay(primary); }
        catch (const drakengard::GsReplayDepthSurfaceError& e) {
            require(e.draw == 2 && e.fbp == 0 && !e.prior, "Incorrect primary Z24 diagnostic");
            continue;
        }
        throw std::runtime_error("Primary Z24 read/write was treated as CPU-backed");
    }
    frame.draws.erase(frame.draws.begin());
    for (bool depthAlias : {false, true}) {
        auto mixed = frame;
        auto live = sprite(depthAlias ? 4 : 38, 1, 32);
        if (depthAlias) live.batch.state.context.zbuf = {38, GS_PSM_Z16, false};
        mixed.draws.push_back(live);
        try { (void)drakengard::planGsReplay(mixed); }
        catch (const std::invalid_argument& e) {
            require(std::string_view(e.what()) == "GS replay surfaces overlap in VRAM", "Incorrect live alias diagnostic");
            continue;
        }
        throw std::runtime_error("Live color/depth alias overlapped CPU-backed Z24");
    }
    frame.uploadedPages.reset();
    try { (void)drakengard::planGsReplay(frame); }
    catch (const drakengard::GsReplayDepthSurfaceError& e) {
        require(e.draw == 0 && e.fbp == 20 && e.requested.zbp == 32, "Incorrect live Z24 diagnostic");
        return;
    }
    throw std::runtime_error("Unowned auxiliary Z24 was admitted to the GL rasterizer");
}

void producerFailures() {
    int backend = 0;
    std::vector<uint8_t> vram(GSMem::MEMORY_SIZE);
    Capture capture;
    require(capture.armVBlank(sizeof(Snapshot)), "Could not arm rejection test");
    uint64_t tick = 60;
    capture.closeVBlank(&backend, request(tick, 0), vram, true);
    draw(capture, &backend, 1, vram);
    capture.closeVBlank(&backend, request(tick + 3, 0), vram, true);
    auto gap = capture.takeVBlank(&backend);
    require(gap && gap->frame.status == Frame::Status::Discontinuous && gap->frame.startTick == tick &&
            gap->frame.endTick == tick + 3 && gap->frame.draws.empty() && gap->frame.initialVramBytes().empty(),
            "Producer gap was replayed or lost its bounds");
    tick += 3;
    constexpr unsigned repeats = 5;
    for (unsigned i = 0; i < repeats; ++i) {
        draw(capture, &backend, 2, vram);
        capture.vramWrite(&backend);
        capture.closeVBlank(&backend, request(++tick, 0), vram, true);
        draw(capture, &backend, 3, vram);
        draw(capture, &backend, 4, vram); // Second draw exceeds the one-draw budget.
        capture.closeVBlank(&backend, request(++tick, 0), vram, true);
    }
    const auto stats = capture.vblankStats();
    require(stats.budgetFailures == std::array<uint64_t, 3>{repeats, 0, 0} &&
            stats.firstBudgetFailures[0] && stats.firstBudgetFailures[0]->required == sizeof(Snapshot) &&
            stats.firstBudgetFailures[0]->remaining == 0, "Draw metadata quota was attributed incorrectly");
    require(stats.rejected[static_cast<size_t>(Frame::Status::VramWrite)] == repeats &&
            stats.rejected[static_cast<size_t>(Frame::Status::BudgetExceeded)] == repeats &&
            stats.rejected[static_cast<size_t>(Frame::Status::Discontinuous)] == 1 &&
            stats.rejectionCount() == 2 * repeats + 1,
            "Bounded reason counters lost or repeated an unread producer failure");
    using Ticks = std::pair<uint64_t, uint64_t>;
    require(stats.firstRejectedTicks[static_cast<size_t>(Frame::Status::Discontinuous)] == Ticks{60, 63} &&
            stats.firstRejectedTicks[static_cast<size_t>(Frame::Status::VramWrite)] == Ticks{63, 64} &&
            stats.firstRejectedTicks[static_cast<size_t>(Frame::Status::BudgetExceeded)] == Ticks{64, 65} &&
            stats.superseded == 2 * repeats - 1, "First rejection bounds or superseded count changed");
    auto last = capture.takeVBlank(&backend);
    require(last && last->frame.status == Frame::Status::BudgetExceeded && last->frame.endTick == tick &&
            !capture.takeVBlank(&backend), "Delayed consumer replayed a backlog of stale failures");
    draw(capture, &backend, 5, vram);
    capture.closeVBlank(&backend, request(++tick, 0), vram, true);
    capture.stop();
    require(!capture.vblankActive() && !capture.takeVBlank(&backend), "Stopped session retained a frame");
    require(capture.vblankStats().rejected == stats.rejected, "Stop discarded the session's diagnostic counters");
    require(capture.armVBlank(sizeof(Snapshot)), "Could not rearm a stopped capture");
    capture.publishVBlankScanout(last->session, std::move(last->frame));
    require(!capture.take(), "Late consumer from a stopped generation published into the rearmed session");
    const auto fresh = capture.vblankStats();
    require(fresh.superseded == 0 && std::all_of(fresh.rejected.begin(), fresh.rejected.end(), [](uint64_t n) {
        return n == 0;
    }), "Rearmed capture inherited prior drop counters");
    capture.closeVBlank(&backend, request(90, 0), vram, true);
    draw(capture, &backend, 6, vram);
    capture.closeVBlank(&backend, request(91, 0), vram, true);
    capture.closeVBlank(&backend, request(92, 1), vram, true); // Registers changed without intervening draws.
    require(!capture.takeVBlank(&backend) && capture.vblankStats().superseded == 1,
            "An undrawn interval exposed stale scanout");

    capture.stop();
    require(capture.arm(sizeof(Snapshot)) && !capture.vblankActive(), "One-shot export changed producer");
    require(!capture.boundary(&backend, 100, vram, true), "One-shot export closed at its first tick");
    draw(capture, &backend, 7, vram);
    capture.closeVBlank(&backend, request(101, 0), vram, true);
    require(!capture.takeVBlank(&backend) && !capture.take(), "VBlank producer stole a one-shot export");
    auto oneShot = capture.boundary(&backend, 101, vram, true);
    require(oneShot && oneShot->draws.size() == 1, "One-shot export lost its recorded draw");
    capture.publish(std::move(*oneShot));
    require(capture.take().has_value() && !capture.active(), "One-shot export did not finish normally");
}
} // namespace

int main() {
    try {
        using namespace std::chrono_literals;
        using drakengard::GsDrawOverlap;
        using drakengard::GsDrawFence;
        GsDrawOverlap model;
        const GsDrawOverlap::Clock::time_point t{};
        model.submit(t, t + 10ms);
        model.submit(t + 12ms, t + 15ms);
        model.fence(GsDrawFence::Finish, t + 17ms);
        model.fence(GsDrawFence::Readback, t + 18ms);
        model.submit(t + 22ms, t + 27ms);
        model.fence(GsDrawFence::VBlank, t + 40ms);
        GsDrawOverlap totals;
        totals.addCompletedFrame(model);
        totals.addCompletedFrame(model);
        require(model.overlapped == 9ms && model.waited == 9ms && model.backlog == 0ms &&
                totals.commands == 6 && totals.longestSpan == 2 && totals.overlapped == 18ms &&
                totals.waited == 18ms && totals.fences[0] == 2 && totals.fences[1] == 2 &&
                totals.fences[4] == 2, "Overlapping draws crossed an observed guest fence");
        delayedWindow();
        leadingWritesAndEmptyIntervals();
        cpuBackedAuxiliaryZ24();
        producerFailures();
        scaleIndependentClip();
        separatedAntialiasedLine();
        compactIndexedSnapshots();
        budgetInputsAndDepthState();
        std::cout << "VBlank replay ownership, VRAM, command order and rejection accounting passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
