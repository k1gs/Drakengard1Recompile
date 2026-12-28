#pragma once

#include "gs_opengl_triangles.h"
#include "gs_scanout.h"
#include "gs_vblank_capture.h"
#include "capture/gs_rejected_replay.h"
#include "gs_display_image.h"
#include "host_pad_input.h"
#include "native_phase_time.h"
#include "ee_idle_vblank.h"
#include "vif1_phase_time.h"
#include <chrono>
#include <cstdio>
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
        if (const auto* ov = std::getenv("DRAKENGARD_DEBUG_OVERLAY"); ov && std::string_view(ov) == "0") {
            overlayVisible = false;
        }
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

    bool gpuPrimaryPresenting() const noexcept {
        return recording && gsGpuPrimaryRequested() &&
               target.texture.id != 0 && activeRows > 0;
    }

    void beforeLatch() {
        previousActiveRows = activeRows;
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
        if (gsLatchedPictureAspect == GamePictureAspect::Wide16x9) {
            nonWideStreak = 0;
        } else if (gsGpuPrimaryRequested()) {
            if (!recording) return;
            if (++nonWideStreak >= 30) {
                release();
                return;
            }
        }
        if (!scale || recording) return;
        cpuFifoAtArm = GsCpuDrawFifo::globalStats();
        if (GsCpuDrawFifo::tinyRequested()) tinyAtArm = GsCpuDrawFifo::tinyCounts();
        recording = gsFrameReplayCapture.armVBlank(256u * 1024 * 1024, scale);
        if (recording) {
            if (scale == 3 && Vif1WorkCapture::requested()) vif1Session = vif1WorkCapture.begin();
            measureNativePhases.store(true, std::memory_order_relaxed);
            std::cerr << "[gs-live] armed internal scale " << scale << "x\n";
        }
    }

    void afterLatch() {
        if (gsLatchedPictureAspect != cpuAspect) {
            std::cerr << "[gs-display] tick=" << gsLatchedHostTick << " aspect="
                      << gamePictureAspectName(gsLatchedPictureAspect) << '\n';
            if (gsLastPictureSelection.hasRequest && gsLastPictureSelection.tick == gsLatchedHostTick)
                gsLastPictureSelection.write(gsLatchedPictureAspect);
        }
        cpuAspect = gsLatchedPictureAspect;
        if (!recording) return;
        const bool wasGpuPrimary =
            gsGpuPrimaryRequested() && gsGpuPrimaryArmed.load(std::memory_order_acquire);
        auto frame = gsFrameReplayCapture.take();
        if (!frame) {
            if (wasGpuPrimary && target.texture.id != 0 && previousActiveRows > 0) {
                activeRows = previousActiveRows;
            }
            return;
        }
        if (frame->status != GsReplayFrame::Status::Complete) {
            gsGpuPrimaryArmed.store(false, std::memory_order_release);
            if ((frame->cpuDrawsSkipped || (wasGpuPrimary && ++consecutiveRejects < 12)) &&
                target.texture.id != 0 && previousActiveRows > 0) {
                activeRows = previousActiveRows;
            }
            return;
        }
        const auto start = std::chrono::steady_clock::now();
        try {
            const auto& scanout = frame->scanout;
            if (scanout.kind != GsReplayScanout::Kind::Direct ||
                !scanout.width || scanout.width > 640 || !scanout.readHeight || scanout.readHeight > 512)
                throw std::invalid_argument("Unsupported GS scanout");
            const bool wide = cpuAspect == GamePictureAspect::Wide16x9 ||
                              (lastWasWide && nonWideStreak < 30u &&
                               scanout.width == 640u && scanout.displayHeight == 511u &&
                               (scanout.smode2 & 3u) == 3u);
            const auto format = wide ? GamePictureAspect::Wide16x9 : GamePictureAspect::Pal4x3;
            const auto width = int(scanout.width) * scale;
            const auto height = wide ? width / 16 * 9 : int(scanout.readHeight) * scale;
            const auto rows = wide ? height : int(scanout.displayHeight) * scale / int(hostScanoutRowStep(scanout.smode2));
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
            frameWideZ16Sprites = renderer->renderFrame(target, scale, *frame, false, nullptr, wide);
            tick = frame->endTick;
            drawCount = frame->draws.size();
            submitMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            cpuDrawMs = std::chrono::duration<double, std::milli>(frame->cpuDrawTime).count();
            currentOverlap = frame->drawOverlap;
            captureMs = std::chrono::duration<double, std::milli>(frame->captureTime).count();
            if (++dumpTick % 5 == 0) {
                std::error_code ec;
                std::filesystem::path dumpPath;
                if (std::filesystem::exists("gs-live-dump.txt", ec)) dumpPath = "gs-live-dump.txt";
                else if (std::filesystem::exists("../../gs-live-dump.txt", ec)) dumpPath = "../../gs-live-dump.txt";
                if (!dumpPath.empty()) {
                    std::filesystem::remove(dumpPath, ec);
                    // A live geometry check can retain the commands that led
                    // to an unexpected picture format alongside its screenshot.
                    if (!wide && std::getenv("DRAKENGARD_GS_EXPECT_WIDE_DUMP"))
                        retainRejectedGsReplay(*frame, "Expected widescreen field dump selected PAL");
                    Image img = readGsDisplayImage(target.texture, rows, format);
                    if (img.data) {
                        bool saved = false;
                        for (const auto* path : {"work/chapter1-live-3x.png", "../../work/chapter1-live-3x.png"}) {
                            std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
                            if (!ec && ExportImage(img, path)) saved = true;
                        }
                        if (saved)
                            std::cerr << "[gs-live] dumped frame tick=" << frame->endTick
                                      << " to work/chapter1-live-3x.png display=" << img.width << 'x' << img.height
                                      << " raster=" << width << 'x' << height << " activeRows=" << rows
                                      << " aspect=" << gamePictureAspectName(format) << '\n';
                        UnloadImage(img);
                    }
                }
            }
            activeRows = rows;
            hdAspect = format;
            consecutiveRejects = 0;
            if (wide) {
                if (!lastWasWide) wideWarmupFrames = 0;
                ++wideWarmupFrames;
                lastWasWide = true;
            } else {
                wideWarmupFrames = 0;
                lastWasWide = false;
            }
            // Engage GPU-primary CPU-draw skipping on 3D widescreen frames after a
            // short warmup so CPU VRAM is never frozen at pitch-black fade-in frame 1.
            // Host-to-local colorUploads still execute on CPU VRAM and GPU replay.
            const bool allowGpuPrimary = wide && frame->draws.size() >= 2000u &&
                                         wideWarmupFrames >= 12u;
            lastColorUploads = frame->colorUploads.size();
            gsGpuPrimaryArmed.store(allowGpuPrimary, std::memory_order_release);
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
            gsGpuPrimaryArmed.store(false, std::memory_order_release);
            if ((frame->cpuDrawsSkipped || (wasGpuPrimary && ++consecutiveRejects < 12)) &&
                target.texture.id != 0 && previousActiveRows > 0) {
                activeRows = previousActiveRows;
            }
        }
    }

    bool draw(float width, float height) {
        if (!activeRows || width <= 0 || height <= 0) {
            if (gsLatchedHostTick != lastTitleTick) {
                lastTitleTick = gsLatchedHostTick;
                updateWindowTitle(0, 0, cpuAspect, false);
            }
            return false;
        }
        drawGsDisplayTexture(target.texture, activeRows, width, height, hdAspect);
        if (tick != lastPresentedTick) {
            lastPresentedTick = tick;
            lastTitleTick = tick;
            lastPresented = std::chrono::steady_clock::now();
            lastPhases = NativePhaseSnapshot{};
            if (vif1Session) lastVif1 = vif1WorkCapture.snapshot(vif1Session);
            if (presented == 0) {
                firstPresented = lastPresented;
                firstPhases = lastPhases;
                if (vif1Session) firstVif1 = lastVif1;
            }
            ++presented;
            if (hdAspect == GamePictureAspect::Wide16x9) ++presentedWideFrames;
            presentedWideZ16Sprites += frameWideZ16Sprites;
            presentedDrawCommands += drawCount;
            totalOverlap.addCompletedFrame(currentOverlap);
            totalSubmitMs += submitMs;
            totalCpuDrawMs += cpuDrawMs;
            totalCaptureMs += captureMs;
            updateWindowTitle(target.texture.width, target.texture.height, hdAspect, true);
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
                          << " snapHits=" << snapStats.hits << " snapMisses=" << snapStats.misses
                          << " gpuPrimary=" << (gsGpuPrimaryArmed.load(std::memory_order_relaxed) ? 1 : 0)
                          << " colorUploads=" << lastColorUploads
                          << " aspect=" << gamePictureAspectName(hdAspect) << '\n';
            }
        }
        return true;
    }

    GamePictureAspect cpuPictureAspect() const { return cpuAspect; }

    void drawDebugOverlay(float screenWidth, float screenHeight, uint32_t cpuWidth, uint32_t cpuHeight) {
        recordWindowFrame();
        if (IsWindowState(FLAG_WINDOW_HIDDEN) || screenWidth <= 0 || screenHeight <= 0) return;
        if (IsKeyPressed(KEY_F3)) overlayVisible = !overlayVisible;
        if (!overlayVisible) return;

        const bool hdActive = activeRows > 0 && target.texture.id != 0;
        const int rasterW = hdActive ? target.texture.width : static_cast<int>(cpuWidth);
        const int rasterH = hdActive ? target.texture.height : static_cast<int>(cpuHeight);
        const auto aspect = wideGamePicture() ? GamePictureAspect::Wide16x9 : (hdActive ? hdAspect : cpuAspect);
        const auto snapStats = gsSnapshotCache.stats();
        const auto captureStats = gsFrameReplayCapture.vblankStats();
        const auto fifoStats = GsCpuDrawFifo::globalStats();
        const uint64_t totalSnap = snapStats.hits + snapStats.misses;
        const double hitPct = totalSnap ? (100.0 * double(snapStats.hits) / double(totalSnap)) : 100.0;
        const uint64_t totalRej = renderRejected + captureStats.rejectionCount();

        const double palHz = overlayFps;

        const double speedPct = palHz * 2.0; // 50 Hz PAL = 100%

        char line1[160]{};
        char line2[160]{};
        char line3[160]{};
        char line4[160]{};
        if (hdActive) {
            std::snprintf(line1, sizeof(line1), "Presented: %.1f Hz (%.0f%% PAL) | %dx HD %dx%d (%s)%s",
                          palHz, speedPct, scale, rasterW, rasterH, gamePictureAspectName(aspect),
                          gsGpuPrimaryArmed.load(std::memory_order_relaxed) ? " [GPU]" : "");
            std::snprintf(line2, sizeof(line2), "GPU: %.1f ms | Cap: %.1f ms | CPU GS: %.1f ms | Draws: %zu",
                          submitMs, captureMs, cpuDrawMs, drawCount);
        } else {
            std::snprintf(line1, sizeof(line1), "Presented: %.1f Hz (%.0f%% PAL) | 1x CPU %dx%d (%s)",
                          palHz, speedPct, rasterW, rasterH, gamePictureAspectName(aspect));
            std::snprintf(line2, sizeof(line2), "CPU scanout");
        }
        std::snprintf(line3, sizeof(line3), "VU1: %.1f ms | IOP: %.1f ms | FIFO waits: %llu | Snap: %.1f%% (m:%llu)",
                      overlayVu1Ms, overlayIopMs,
                      static_cast<unsigned long long>(fifoStats.capacityWaits),
                      hitPct, static_cast<unsigned long long>(snapStats.misses));
        const auto padHud = readHostPadHudSnapshot();
        const char* padSrc = padHud.source == 3 ? "XI+RL" : padHud.source == 1 ? "XI" : padHud.source == 2 ? "RL" : "KB";
        std::snprintf(line4, sizeof(line4), "Tick: %llu | Rej: %llu | Pad:%s L:%u,%u R:%u,%u | [F3][F11]",
                      static_cast<unsigned long long>(hdActive ? tick : gsLatchedHostTick),
                      static_cast<unsigned long long>(totalRej),
                      padSrc, unsigned(padHud.lx), unsigned(padHud.ly),
                      unsigned(padHud.rx), unsigned(padHud.ry));

        constexpr int padX = 12;
        constexpr int padY = 12;
        constexpr int boxW = 548;
        constexpr int boxH = 88;
        DrawRectangle(padX, padY, boxW, boxH, Color{10, 14, 22, 205});
        DrawRectangleLines(padX, padY, boxW, boxH, Color{95, 150, 225, 220});
        const Color fpsColor = speedPct >= 90.0 ? Color{110, 245, 140, 255}
                             : speedPct >= 50.0 ? Color{250, 220, 95, 255}
                                                : Color{255, 130, 95, 255};
        DrawText(line1, padX + 10, padY + 8, 16, fpsColor);
        DrawText(line2, padX + 10, padY + 30, 14, Color{230, 236, 244, 255});
        DrawText(line3, padX + 10, padY + 48, 14, Color{210, 222, 236, 255});
        DrawText(line4, padX + 10, padY + 66, 13, Color{155, 185, 215, 255});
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
                      << " wideZ16Sprites=" << presentedWideZ16Sprites
                      << " wideFrames=" << presentedWideFrames << '\n';
            const auto [leadVramNs, snapNs] = gsFrameReplayCapture.takeCaptureSubNs();
            const auto auxStats = gsFrameReplayCapture.takeAuxCpuDrawStats();
            std::cerr << "[gs-capture-sub] leadVramMs=" << (leadVramNs / 1e6)
                      << " snapMs=" << (snapNs / 1e6)
                      << " mruHits=" << snapStats.mruHits
                      << " hintHits=" << snapStats.hintHits
                      << " missMs=" << (snapStats.missNs / 1e6)
                      << " auxDraws=" << auxStats.total
                      << " auxTris=" << auxStats.tris
                      << " auxSprites=" << auxStats.sprites
                      << " auxTme=" << auxStats.tme
                      << " auxZ24=" << auxStats.z24 << '\n';
            const auto milliseconds = [](auto time) { return std::chrono::duration<double, std::milli>(time).count(); };
            std::cerr << "[gs-draw-overlap] commands=" << totalOverlap.commands
                      << " overlapMs=" << milliseconds(totalOverlap.overlapped)
                      << " waitMs=" << milliseconds(totalOverlap.waited)
                      << " longestSpan=" << totalOverlap.longestSpan;
            for (const auto count : totalOverlap.fences) std::cerr << ' ' << count;
            std::cerr << " (fences: VBlank FINISH SIGNAL LABEL readback)\n";
            if (vif1Session) writeVif1Work(std::cerr, firstVif1, lastVif1);
            eeHotPcSampler.dumpAndReset(std::cerr, 12u);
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
        gsGpuPrimaryArmed.store(false, std::memory_order_release);
        reportedDepth = false;
        recording = false;
        vif1Session = 0;
        activeRows = 0;
        previousActiveRows = 0;
        nonWideStreak = 0;
        consecutiveRejects = 0;
        wideWarmupFrames = 0;
        lastWasWide = false;
        presented = 0;
        presentedWideFrames = 0;
        presentedDrawCommands = 0;
        presentedWideZ16Sprites = 0;
        totalOverlap = {};
        renderRejected = 0;
        totalSubmitMs = 0;
        totalCpuDrawMs = 0;
        totalCaptureMs = 0;
        lastPresentedTick = 0;
        lastTitleTick = 0;
        titleWindowStart = {};
        titleWindowFrames = 0;
        overlayFps = 0;
        overlayFrameMs = 0;
        overlayVu1Ms = 0;
        overlayIopMs = 0;
        overlayWindowPhases = {};
        lastError.clear();
        tick = 0;
        renderer.reset();
        if (target.id) UnloadRenderTexture(target);
        target = {};
    }

private:
    // Opt-in review of the composed back buffer, before debug text and swap.
    // Sampling only new guest presentations keeps repeated UI refreshes out.
    void recordWindowFrame() {
        static const char* directory = std::getenv("DRAKENGARD_WINDOW_REVIEW");
        if (!directory || !*directory || reviewTick == gsLatchedHostTick || reviewCount >= 6000) return;
        reviewTick = gsLatchedHostTick;
        rlDrawRenderBatchActive();
        Image image = LoadImageFromScreen();
        if (!image.data) return;
        const int width = image.width, height = image.height;
        ImageResizeNN(&image, 256, std::max(1, 256 * height / width));
        char name[80];
        std::snprintf(name, sizeof(name), "%06u-%llu.png", ++reviewCount,
                      static_cast<unsigned long long>(reviewTick));
        const auto path = std::filesystem::path(directory) / name;
        if (!ExportImage(image, path.string().c_str()))
            std::fprintf(stderr, "[window-review] export failed at %u\n", reviewCount);
        UnloadImage(image);
        if (reviewCount == 1)
            std::fprintf(stderr, "[window-review] framebuffer=%dx%d\n", width, height);
    }
    uint64_t reviewTick{};
    unsigned reviewCount{};

    void updateWindowTitle(int rasterW, int rasterH, GamePictureAspect aspect, bool hdActive) {
        if (IsWindowState(FLAG_WINDOW_HIDDEN)) return;
        const auto now = std::chrono::steady_clock::now();
        if (titleWindowStart == std::chrono::steady_clock::time_point{}) {
            titleWindowStart = now;
            titleWindowFrames = 0;
            overlayWindowPhases = NativePhaseSnapshot{};
            return;
        }
        ++titleWindowFrames;
        const double elapsed = std::chrono::duration<double>(now - titleWindowStart).count();
        if (elapsed < 0.4) return;
        const double fps = double(titleWindowFrames) / elapsed;
        const double frameMs = (elapsed * 1000.0) / double(titleWindowFrames);
        const NativePhaseSnapshot nowPhases{};
        overlayFps = fps;
        overlayFrameMs = frameMs;
        overlayVu1Ms = double(nowPhases.vu1 - overlayWindowPhases.vu1) / (1e6 * double(titleWindowFrames));
        overlayIopMs = double(nowPhases.iop - overlayWindowPhases.iop) / (1e6 * double(titleWindowFrames));
        overlayWindowPhases = nowPhases;
        char title[192]{};
        if (wideGamePicture()) aspect = GamePictureAspect::Wide16x9;
        const double speedPct = fps * 2.0;
        if (hdActive) {
            std::snprintf(title, sizeof(title),
                          "Drakengard Europe | %.1f Hz presented (%.0f%% PAL) | %dx %dx%d %s",
                          fps, speedPct, scale, rasterW, rasterH, gamePictureAspectName(aspect));
        } else {
            std::snprintf(title, sizeof(title),
                          "Drakengard Europe | %.1f Hz presented (%.0f%% PAL) | 1x CPU %s",
                          fps, speedPct, gamePictureAspectName(aspect));
        }
        SetWindowTitle(title);
        titleWindowStart = now;
        titleWindowFrames = 0;
    }

    GsCpuDrawFifo::Stats cpuFifoAtArm{};
    std::array<uint64_t,2> tinyAtArm{};
    std::unique_ptr<GsOpenGlTriangles> renderer;
    RenderTexture2D target{};
    std::string lastError;
    int scale{}, activeRows{}, previousActiveRows{};
    GamePictureAspect cpuAspect = GamePictureAspect::Pal4x3, hdAspect = GamePictureAspect::Pal4x3;
    bool recording{};
    bool reportedDepth{};
    uint64_t tick{}, lastPresentedTick{}, lastTitleTick{}, presented{}, renderRejected{}, checkTick{}, dumpTick{};
    uint64_t nonWideStreak{}, consecutiveRejects{}, wideWarmupFrames{};
    bool lastWasWide{};
    std::chrono::steady_clock::time_point titleWindowStart{};
    uint64_t titleWindowFrames{};
    bool overlayVisible{true};
    double overlayFps{}, overlayFrameMs{}, overlayVu1Ms{}, overlayIopMs{};
    NativePhaseSnapshot overlayWindowPhases{};
    std::size_t drawCount{}, lastColorUploads{};
    uint64_t presentedDrawCommands{};
    std::size_t frameWideZ16Sprites{};
    uint64_t presentedWideZ16Sprites{};
    uint64_t presentedWideFrames{};
    GsDrawOverlap currentOverlap, totalOverlap;
    std::chrono::steady_clock::time_point firstPresented{}, lastPresented{};
    NativePhaseSnapshot firstPhases{}, lastPhases{};
    uint64_t vif1Session{};
    Vif1WorkTotals firstVif1{}, lastVif1{};
    double submitMs{}, cpuDrawMs{}, captureMs{};
    double totalSubmitMs{}, totalCpuDrawMs{}, totalCaptureMs{};
};

}
