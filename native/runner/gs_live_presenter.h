#pragma once

#include "gs_opengl_triangles.h"
#include "gs_scanout.h"
#include "gs_vblank_capture.h"
#include "capture/gs_rejected_replay.h"
#include "host_frame_presenter.h"
#include "native_phase_time.h"
#include "vif1_phase_time.h"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string_view>

namespace drakengard {

// Runs on the window thread. The CPU GS remains authoritative for guest VRAM
// and provides the same scanout whenever a frame cannot be replayed.
class GsLivePresenter {
public:
    GsLivePresenter() {
        const auto* requested = std::getenv("DRAKENGARD_INTERNAL_SCALE");
        if (!requested || !*requested || std::string_view(requested) == "1") return;
        const std::string_view value(requested);
        if (value.size() != 1 || value.front() < '2' || value.front() > '4') {
            std::cerr << "[gs-live] expected DRAKENGARD_INTERNAL_SCALE=1..4\n";
            return;
        }
        if (std::getenv("DRAKENGARD_GS_REPLAY_TICK")) {
            std::cerr << "[gs-live] replay export already owns GS capture\n";
            return;
        }
        scale = value.front() - '0';
    }

    GsLivePresenter(const GsLivePresenter&) = delete;
    GsLivePresenter& operator=(const GsLivePresenter&) = delete;
    ~GsLivePresenter() { release(); }

    void beforeLatch() {
        activeRows = 0;
        if (!std::getenv("DRAKENGARD_GS_REPLAY_TICK") && ++checkTick % 5 == 0) {
            std::ifstream file("gs-live-scale.txt");
            if (!file.is_open()) file.open("../../gs-live-scale.txt");
            if (file.is_open()) {
                int newScale = 0;
                if (file >> newScale && newScale >= 1 && newScale <= 4) {
                    const int effectiveScale = (newScale == 1) ? 0 : newScale;
                    if (effectiveScale != scale) {
                        std::cerr << "[gs-live] dynamic scale changed from " << scale << "x to " << newScale << "x\n";
                        release();
                        scale = effectiveScale;
                    }
                }
            }
        }
        if (!scale || recording) return;
        cpuFifoAtArm = GsCpuDrawFifo::globalStats();
        if (GsCpuDrawFifo::tinyRequested()) tinyAtArm = GsCpuDrawFifo::tinyCounts();
        recording = gsFrameReplayCapture.armVBlank(64u * 1024 * 1024,scale);
        if (recording) {
            if (scale == 3 && Vif1WorkCapture::requested()) vif1Session = vif1WorkCapture.begin();
            measureNativePhases.store(true, std::memory_order_relaxed);
            std::cerr << "[gs-live] armed internal scale " << scale << "x\n";
        }
    }

    void afterLatch() {
        if (!recording) return;
        auto frame = gsFrameReplayCapture.take();
        if (!frame) return;
        if (frame->status != GsReplayFrame::Status::Complete) return;
        const auto start = std::chrono::steady_clock::now();
        try {
            const auto& scanout = frame->scanout;
            if (scanout.kind != GsReplayScanout::Kind::Direct ||
                !scanout.width || scanout.width > 640 || !scanout.readHeight || scanout.readHeight > 512)
                throw std::invalid_argument("Unsupported GS scanout");
            const auto width = int(scanout.width) * scale;
            const auto height = int(scanout.readHeight) * scale;
            const auto rows = int(scanout.displayHeight) * scale / int(hostScanoutRowStep(scanout.smode2));
            if (rows <= 0 || rows > height)
                throw std::invalid_argument("Invalid active GS scanout rows");
            if (!renderer) renderer = std::make_unique<GsOpenGlTriangles>();
            if (target.texture.width != width || target.texture.height != height) {
                if (target.id) UnloadRenderTexture(target);
                target = LoadRenderTexture(width, height);
                if (!target.id) {
                    target = {};
                    throw std::runtime_error("Could not allocate GS live output");
                }
                SetTextureFilter(target.texture, TEXTURE_FILTER_BILINEAR);
            }
            frameWideZ16Sprites = renderer->renderFrame(target, scale, *frame, false);
            tick = frame->endTick;
            drawCount = frame->draws.size();
            submitMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            cpuDrawMs = std::chrono::duration<double, std::milli>(frame->cpuDrawTime).count();
            currentOverlap = frame->drawOverlap;
            captureMs = std::chrono::duration<double, std::milli>(frame->captureTime).count();
            if (++dumpTick % 5 == 0) {
                std::filesystem::path dumpPath;
                if (std::filesystem::exists("gs-live-dump.txt")) dumpPath = "gs-live-dump.txt";
                else if (std::filesystem::exists("../../gs-live-dump.txt")) dumpPath = "../../gs-live-dump.txt";
                if (!dumpPath.empty()) {
                    std::error_code ec;
                    std::filesystem::remove(dumpPath, ec);
                    std::filesystem::create_directories("work", ec);
                    std::filesystem::create_directories("../../work", ec);
                    Image img = LoadImageFromTexture(target.texture);
                    if (img.data) {
                        ImageFlipVertical(&img);
                        ExportImage(img, "work/chapter1-live-3x.png");
                        ExportImage(img, "../../work/chapter1-live-3x.png");
                        UnloadImage(img);
                        std::cerr << "[gs-live] dumped frame tick=" << frame->endTick << " to work/chapter1-live-3x.png\n";
                    }
                }
            }
            activeRows = rows;
        } catch (const std::exception& error) {
            if (const auto* depth = dynamic_cast<const GsReplayDepthSurfaceError*>(&error); depth && !reportedDepth) {
                reportedDepth = true;
                const auto& z = depth->requested;
                const auto test = unsigned((depth->test >> 17) & 3u);
                const bool hasTest = depth->test & (1u << 16);
                const auto& rect = depth->raster;
                std::cerr << "[gs-live-depth] tick=" << frame->endTick << " draw=" << depth->draw
                          << " fbp=" << depth->fbp << " prim=" << depth->primitive << " test=" << depth->test
                          << " zbp=" << z.zbp << " psm=" << unsigned(z.psm) << " zmask=" << z.zmask
                          << " compare=" << (hasTest && test >= 2)
                          << " writeEnabled=" << (hasTest && test != 0 && !z.zmask)
                          << " alphaNever=" << ((depth->test & 15u) == 1u) << " alphaFail=" << ((depth->test >> 12) & 3u)
                          << " unsupportedFormat=" << (z.psm != GS_PSM_Z16 && z.psm != GS_PSM_Z16S)
                          << " changedBase=" << (depth->prior && depth->prior->zbp != z.zbp)
                          << " changedFormat=" << (depth->prior && depth->prior->psm != z.psm)
                          << " priorZbp=" << (depth->prior ? int(depth->prior->zbp) : -1)
                          << " priorPsm=" << (depth->prior ? int(depth->prior->psm) : -1)
                          << " bounds=" << rect.left << ',' << rect.top << ',' << rect.right << ',' << rect.bottom << '\n';
            }
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glDepthMask(GL_TRUE);
            retainRejectedGsReplay(*frame, error.what());
            if (error.what() != lastError) {
                lastError = error.what();
                std::cerr << "[gs-live] CPU fallback at tick " << frame->endTick << ": " << lastError << '\n';
            }
            ++renderRejected;
        }
    }

    bool draw(float width, float height) {
        if (!activeRows || width <= 0 || height <= 0) return false;
        const auto destination = fitGamePicture(width, height);
        const Rectangle source{0, float(target.texture.height - activeRows), float(target.texture.width), -float(activeRows)};
        // The GS alpha byte is internal state. The selected scanout is opaque.
        const bool blend = glIsEnabled(GL_BLEND);
        rlDrawRenderBatchActive();
        rlDisableColorBlend();
        DrawTexturePro(target.texture, source, destination, {}, 0, WHITE);
        rlDrawRenderBatchActive();
        if (blend) rlEnableColorBlend();
        if (tick != lastPresentedTick) {
            lastPresentedTick = tick;
            lastPresented = std::chrono::steady_clock::now();
            lastPhases = NativePhaseSnapshot{};
            if (vif1Session) lastVif1 = vif1WorkCapture.snapshot(vif1Session);
            if (presented == 0) {
                firstPresented = lastPresented;
                firstPhases = lastPhases;
                if (vif1Session) firstVif1 = lastVif1;
            }
            ++presented;
            presentedWideZ16Sprites += frameWideZ16Sprites;
            presentedDrawCommands += drawCount;
            totalOverlap.addCompletedFrame(currentOverlap);
            totalSubmitMs += submitMs;
            totalCpuDrawMs += cpuDrawMs;
            totalCaptureMs += captureMs;
            if (presented == 1 || presented == 10 || presented == 30 || presented % 60 == 0) {
                const auto snapStats = gsSnapshotCache.stats();
                const auto capture = gsFrameReplayCapture.vblankStats();
                std::cerr << "[gs-live] presented tick=" << tick << " raster=" << target.texture.width
                          << 'x' << target.texture.height << " activeRows=" << activeRows
                          << " commands=" << drawCount << " submitMs=" << submitMs
                          << " cpuDrawMs=" << cpuDrawMs << " captureMs=" << captureMs
                          << " meanSubmitMs=" << (totalSubmitMs / double(presented))
                          << " frames=" << presented << " rejected=" << renderRejected + capture.rejectionCount()
                          << " superseded=" << capture.superseded
                          << " snapHits=" << snapStats.hits << " snapMisses=" << snapStats.misses << '\n';
            }
        }
        return true;
    }

    void release() {
        GsVBlankStats capture;
        if (recording) {
            if (vif1Session) vif1WorkCapture.end(vif1Session);
            measureNativePhases.store(false, std::memory_order_relaxed);
            gsFrameReplayCapture.stop();
            if (GsCpuDrawFifo::requested()) {
                const auto fifo=GsCpuDrawFifo::globalStats();
                std::cerr<<"[gs-cpu-worker] submitted="<<fifo.submitted-cpuFifoAtArm.submitted
                         <<" completed="<<fifo.completed-cpuFifoAtArm.completed
                         <<" waits="<<fifo.drains-cpuFifoAtArm.drains
                         <<" capacityWaits="<<fifo.capacityWaits-cpuFifoAtArm.capacityWaits
                         <<" sessionHighWater="<<fifo.highWater<<'\n';
                if (scale == 3 && GsCpuDrawFifo::tinyRequested()) {
                    const auto counts = GsCpuDrawFifo::tinyCounts();
                    std::cerr << "[gs-cpu-tiny] begins=" << counts[0] - tinyAtArm[0]
                              << " uploads=" << counts[1] - tinyAtArm[1] << '\n';
                }
            }
            capture = gsFrameReplayCapture.vblankStats();
        }
        if (presented > 0) {
            const auto snapStats = gsSnapshotCache.stats();
            const auto wallSeconds = std::chrono::duration<double>(lastPresented - firstPresented).count();
            std::cerr << "[gs-live] summary frames=" << presented << " rejected=" << renderRejected + capture.rejectionCount()
                      << " meanSubmitMs=" << (totalSubmitMs / double(presented))
                      << " meanCpuDrawMs=" << (totalCpuDrawMs / double(presented))
                      << " meanCaptureMs=" << (totalCaptureMs / double(presented))
                      << " presentedDrawCommands=" << presentedDrawCommands
                      << " iopAdvanceWallMs=" << (lastPhases.iop - firstPhases.iop) / 1e6
                      << " vif1WallMs=" << (lastPhases.vif1 - firstPhases.vif1) / 1e6
                      << " vu1WallMs=" << (lastPhases.vu1 - firstPhases.vu1) / 1e6
                      << " xgkickSubmitWallMs=" << (lastPhases.xgkick - firstPhases.xgkick) / 1e6
                      << " latchWallMs=" << (lastPhases.latch - firstPhases.latch) / 1e6
                      << " presentedSpanSeconds=" << wallSeconds
                      << " snapHits=" << snapStats.hits << " snapMisses=" << snapStats.misses
                      << " snapBypass=" << snapStats.uncachedBypass
                      << " superseded=" << capture.superseded << " renderRejected=" << renderRejected
                      << " wideZ16Sprites=" << presentedWideZ16Sprites << '\n';
            const auto milliseconds = [](auto time) { return std::chrono::duration<double, std::milli>(time).count(); };
            std::cerr << "[gs-draw-overlap] commands=" << totalOverlap.commands
                      << " overlapMs=" << milliseconds(totalOverlap.overlapped)
                      << " waitMs=" << milliseconds(totalOverlap.waited)
                      << " longestSpan=" << totalOverlap.longestSpan;
            for (const auto count : totalOverlap.fences) std::cerr << ' ' << count;
            std::cerr << " (fences: VBlank FINISH SIGNAL LABEL readback)\n";
            if (vif1Session) writeVif1Work(std::cerr, firstVif1, lastVif1);
        } else if (recording) {
            std::cerr << "[gs-live] summary frames=0 rejected=" << renderRejected + capture.rejectionCount()
                      << " renderRejected=" << renderRejected << " superseded=" << capture.superseded << '\n';
        }
        for (std::size_t status = 1; status < capture.rejected.size(); ++status) {
            if (!capture.rejected[status]) continue;
            const auto [first, last] = capture.firstRejectedTicks[status];
            std::cerr << "[gs-live] capture dropped, status=" << status << " count=" << capture.rejected[status]
                      << " firstStart=" << first << " firstEnd=" << last << '\n';
        }
        if (capture.packedIntervals)
            std::cerr << "[gs-live-storage] completed=" << capture.packedIntervals << " indexedAssets=" << capture.compactImages
                      << " bytesSaved=" << capture.compactSavings << " expandedAboveBudget=" << capture.expandedAboveBudget
                      << " firstStart=" << capture.firstExpandedTick << " storedBytes=" << capture.firstStoredBytes
                      << " expandedBytes=" << capture.firstExpandedBytes << '\n';
        constexpr std::array budgetSources{"draw", "texture", "upload"};
        if (capture.clippedDraws)
            std::cerr << "[gs-live-clip] draws=" << capture.clippedDraws
                      << " textured=" << capture.clippedTexturedDraws << '\n';
        for (std::size_t i = 0; i < budgetSources.size(); ++i) {
            const auto& first = capture.firstBudgetFailures[i];
            if (!first) continue;
            std::cerr << "[gs-live-budget] source=" << budgetSources[i] << " count=" << capture.budgetFailures[i]
                      << " firstStart=" << first->tick << " required=" << first->required << " remaining=" << first->remaining
                      << " draws=" << first->draws << " textures=" << first->textures << " uploads=" << first->uploads
                      << " drawBytes=" << first->drawBytes << " textureBytes=" << first->textureBytes
                      << " uploadBytes=" << first->uploadBytes
                      << " requestPsm=" << first->requestedPsm << " requestTbp=" << first->requestedTbp
                      << " requestWidth=" << first->requestedWidth << " requestHeight=" << first->requestedHeight
                      << " ct32Bytes=" << first->bytesByPsm[0] << " t8Bytes=" << first->bytesByPsm[1]
                      << " t4Bytes=" << first->bytesByPsm[2] << " otherBytes=" << first->bytesByPsm[3]
                      << " compactBytes=" << first->compactBytes << " uniqueTextureCapacity=" << first->uniqueTextureCapacity << '\n';
        }
        reportedDepth = false;
        recording = false;
        vif1Session = 0;
        activeRows = 0;
        presented = 0;
        presentedDrawCommands = 0;
        presentedWideZ16Sprites = 0;
        totalOverlap = {};
        renderRejected = 0;
        totalSubmitMs = 0;
        totalCpuDrawMs = 0;
        totalCaptureMs = 0;
        lastPresentedTick = 0;
        lastError.clear();
        tick = 0;
        renderer.reset();
        if (target.id) UnloadRenderTexture(target);
        target = {};
    }

private:
    GsCpuDrawFifo::Stats cpuFifoAtArm{};
    std::array<uint64_t,2> tinyAtArm{};
    std::unique_ptr<GsOpenGlTriangles> renderer;
    RenderTexture2D target{};
    std::string lastError;
    int scale{}, activeRows{};
    bool recording{};
    bool reportedDepth{};
    uint64_t tick{}, lastPresentedTick{}, presented{}, renderRejected{}, checkTick{}, dumpTick{};
    std::size_t drawCount{};
    uint64_t presentedDrawCommands{};
    std::size_t frameWideZ16Sprites{};
    uint64_t presentedWideZ16Sprites{};
    GsDrawOverlap currentOverlap, totalOverlap;
    std::chrono::steady_clock::time_point firstPresented{}, lastPresented{};
    NativePhaseSnapshot firstPhases{}, lastPhases{};
    uint64_t vif1Session{};
    Vif1WorkTotals firstVif1{}, lastVif1{};
    double submitMs{}, cpuDrawMs{}, captureMs{};
    double totalSubmitMs{}, totalCpuDrawMs{}, totalCaptureMs{};
};

}
