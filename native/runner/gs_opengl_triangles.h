#pragma once

#include "raylib.h"
#include "rlgl.h"
#include "external/glad.h"
#include "gs_frame_replay.h"
#include "gs_scanout.h"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <string_view>

// The desktop runner uses raylib's bundled GLFW loader.
extern "C" void (*glfwGetProcAddress(const char* name))();

namespace drakengard {

// One CT32 color target. Texture handles must reference a decoded RGBA snapshot
// of the guest texture at submission, with GS (0,0) in the first uploaded row.
struct GsOpenGlTriangle {
    GSPrimitiveBatch batch;
    Texture2D texture{};
    Texture2D colorSource{};
    uint32_t colorSourcePage{};
    uint8_t textureMinAlpha = 0;
    uint8_t textureMaxAlpha = 255;
};

struct GsOpenGlProfile {
    double planMs{};
    double targetAllocMs{};
    double textureUploadMs{};
    double seedMs{};
    double submitMs{};
    double cleanupMs{};
    double gpuRenderMs{};
    std::size_t passes{};
    std::size_t drawCalls{};
    std::size_t destinationCopies{};
    std::size_t destinationBarriers{};
    uint64_t destinationCopyPixels{};
    std::size_t texturesUploaded{};
};

class GsOpenGlTriangles {
public:
    GsOpenGlTriangles() {
        textureBarrier = loadTextureBarrier();
        const Shader compiled = LoadShaderFromMemory(nullptr, FragmentShader);
        if (!compiled.id || compiled.id == rlGetShaderIdDefault())
            throw std::runtime_error("GS triangle shader did not link");
        shader = compiled;
        positionsLocation = GetShaderLocation(shader, "positions[0]");
        colorsLocation = GetShaderLocation(shader, "colors[0]");
        textureCoordinatesLocation = GetShaderLocation(shader, "coordinates[0]");
        depthsLocation = GetShaderLocation(shader, "depths");
        outputLocation = GetShaderLocation(shader, "outputGrid");
        modesLocation = GetShaderLocation(shader, "modes");
        spriteLocation = GetShaderLocation(shader, "sprite");
        wrapLocation = GetShaderLocation(shader, "wrapMode");
        samplerLocation = GetShaderLocation(shader, "gsTexture");
        blendLocation = GetShaderLocation(shader, "blendState");
        alphaTestLocation = GetShaderLocation(shader, "alphaTestState");
        destinationLocation = GetShaderLocation(shader, "gsDestination");
        seedModeLocation = GetShaderLocation(shader, "seedMode");
        uploadOriginLocation = GetShaderLocation(shader, "uploadOrigin");
        colorSourceLocation = GetShaderLocation(shader, "gsColorSource");
        colorSourceLayoutLocation = GetShaderLocation(shader, "colorSourceLayout");
        fogFactorsLocation = GetShaderLocation(shader, "fogFactors");
        fogColorLocation = GetShaderLocation(shader, "fogColor");

        const Shader compiledBatch = LoadShaderFromMemory(BatchVertexShader, BatchFragmentShader);
        if (!compiledBatch.id || compiledBatch.id == rlGetShaderIdDefault()) {
            UnloadShader(shader);
            throw std::runtime_error("GS batched triangle shader did not link");
        }
        batchShader = compiledBatch;
        batchOutputLocation = glGetUniformLocation(batchShader.id, "outputGrid");
        batchOutputWidthLocation = glGetUniformLocation(batchShader.id, "outputWidth");
        glUseProgram(batchShader.id);
        if (const GLint loc = glGetUniformLocation(batchShader.id, "gsTexture"); loc >= 0) glUniform1i(loc, 0);
        if (const GLint loc = glGetUniformLocation(batchShader.id, "gsColorSource"); loc >= 0) glUniform1i(loc, 1);
        if (const GLint loc = glGetUniformLocation(batchShader.id, "gsDestination"); loc >= 0) glUniform1i(loc, 2);
        if (const GLint loc = glGetUniformLocation(batchShader.id, "gsPrimData"); loc >= 0) glUniform1i(loc, 3);
        glUseProgram(0);
        glGenVertexArrays(1, &batchVao);
        glGenBuffers(1, &batchTboBuffer);
        glGenTextures(1, &batchTboTexture);
        if (!batchVao || !batchTboBuffer || !batchTboTexture) {
            if (batchTboTexture) glDeleteTextures(1, &batchTboTexture);
            if (batchTboBuffer) glDeleteBuffers(1, &batchTboBuffer);
            if (batchVao) glDeleteVertexArrays(1, &batchVao);
            UnloadShader(batchShader);
            UnloadShader(shader);
            throw std::runtime_error("Could not allocate GS batched OpenGL buffers");
        }
    }

    GsOpenGlTriangles(const GsOpenGlTriangles&) = delete;
    GsOpenGlTriangles& operator=(const GsOpenGlTriangles&) = delete;
    ~GsOpenGlTriangles() {
        for (auto& entry : snapshotTextureCache) destroyRgbaTexture(entry.texture);
        for (auto& tex : seedPool) destroyRgbaTexture(tex);
        for (auto& tex : destinationPool) destroyRgbaTexture(tex);
        for (auto& rt : targetPool) if (rt.id) UnloadRenderTexture(rt);
        if (batchTboTexture) glDeleteTextures(1, &batchTboTexture);
        if (batchTboBuffer) glDeleteBuffers(1, &batchTboBuffer);
        if (batchVao) glDeleteVertexArrays(1, &batchVao);
        UnloadShader(batchShader);
        UnloadShader(shader);
    }

    // Returns the number of full-width sprite Z inputs submitted to Z16 targets on this frame.
    std::size_t renderFrame(RenderTexture2D target, int scale, const GsReplayFrame& frame, bool diagnostics = true,
                            GsOpenGlProfile* profile = nullptr, bool nativeWide = false) const {
        using Clock = std::chrono::steady_clock;
        const auto ms = [](Clock::time_point a, Clock::time_point b) {
            return std::chrono::duration<double, std::milli>(b - a).count();
        };
        if (profile) *profile = {};
        const auto tPlan0 = Clock::now();
        const auto plan = planGsReplay(frame, scale);
        if (profile) profile->planMs += ms(tPlan0, Clock::now());
        const int widthOut = int(frame.scanout.width) * scale;
        const int heightOut = nativeWide ? widthOut * 9 / 16 : int(frame.scanout.readHeight) * scale;
        const int rowStep = int(hostScanoutRowStep(frame.scanout.smode2));
        if (nativeWide && (!frame.scanout.displayHeight || widthOut % 16 ||
            gsScanoutReadHeight(frame.scanout.displayHeight, frame.scanout.smode2) != frame.scanout.readHeight))
            throw std::invalid_argument("Invalid widescreen scanout geometry");
        const auto grid = nativeWide ? GsRasterGrid(scale, heightOut * rowStep, int(frame.scanout.displayHeight))
                                     : GsRasterGrid(scale);
        if (grid.yNumerator < grid.yDenominator || !target.id || target.texture.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 ||
            target.texture.width != widthOut || target.texture.height != heightOut)
            throw std::invalid_argument("GS replay output does not match scanout");
        struct Targets {
            const GsOpenGlTriangles* owner{};
            std::vector<RenderTexture2D> items;
            GsOpenGlProfile* profile{};
            ~Targets() {
                const auto t0 = Clock::now();
                if (owner) {
                    for (const auto& item : items) if (item.id) owner->releaseTarget(item);
                }
                if (profile) profile->cleanupMs += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            }
        } targets{this, {}, profile};
        targets.items.reserve(plan.surfaces.size());
        std::size_t gpuTriangles = 0;
        std::size_t wideZ16Sprites = 0;
        const auto tAlloc0 = Clock::now();
        for (const auto& surface : plan.surfaces) {
            if (surface.sampledFromCpu) {
                targets.items.emplace_back();
                continue;
            }
            const auto item = acquireTarget(int(surface.width() * scale), grid.edge(surface.height));
            targets.items.push_back(item);
        }
        if (profile) profile->targetAllocMs += ms(tAlloc0, Clock::now());

        struct CacheTrim {
            const GsOpenGlTriangles* owner{};
            ~CacheTrim() { if (owner) owner->trimSnapshotCache(); }
        } cacheTrim{this};
        gpuDrawsScratch.clear();
        gpuDrawsScratch.reserve(frame.draws.size());
        gpuOffsetsScratch.clear();
        gpuOffsetsScratch.reserve(frame.draws.size() + 1);
        auto& gpuDraws = gpuDrawsScratch;
        auto& gpuOffsets = gpuOffsetsScratch;
        const uint64_t frameBatchTick = glCacheTick + 1;
        std::size_t uploadedCount = 0;
        const auto tTex0 = Clock::now();
        const std::vector<uint8_t>* mruSnapPtr = nullptr;
        GsSnapshotEncoding mruSnapEnc = GsSnapshotEncoding::Rgba;
        int mruSnapW = 0, mruSnapH = 0;
        SnapshotTextureInfo mruSnapInfo{};
        for (std::size_t i = 0; i < frame.draws.size(); ++i) {
            gpuOffsets.push_back(gpuDraws.size());
            if (!plan.passes[i].clipped && !plan.surfaces[plan.passes[i].target].sampledFromCpu) {
                const auto& snapshot = frame.draws[i];
                auto& out = gpuDraws.emplace_back(GsOpenGlTriangle{snapshot.batch, {}});
                SnapshotTextureInfo texInfo{};
                const auto& st = snapshot.batch.state;
                if (st.prim.tme && snapshot.rgba && snapshot.rgba.get() == mruSnapPtr &&
                    snapshot.encoding == mruSnapEnc && st.textureWidth == mruSnapW && st.textureHeight == mruSnapH) {
                    texInfo = mruSnapInfo;
                } else {
                    texInfo = acquireSnapshotTexture(snapshot, frameBatchTick, uploadedCount);
                    if (st.prim.tme && snapshot.rgba) {
                        mruSnapPtr = snapshot.rgba.get();
                        mruSnapEnc = snapshot.encoding;
                        mruSnapW = st.textureWidth;
                        mruSnapH = st.textureHeight;
                        mruSnapInfo = texInfo;
                    }
                }
                out.texture = texInfo.texture;
                out.textureMinAlpha = texInfo.minAlpha;
                out.textureMaxAlpha = texInfo.maxAlpha;
                wideZ16Sprites += usesWideSpriteZ(snapshot.batch);
                const auto type = snapshot.batch.state.prim.type;
                if (diagnostics)
                    gpuTriangles += type == GS_PRIM_TRIANGLE || type == GS_PRIM_TRISTRIP || type == GS_PRIM_TRIFAN;
            }
        }
        gpuOffsets.push_back(gpuDraws.size());
        if (profile) {
            profile->textureUploadMs += ms(tTex0, Clock::now());
            profile->texturesUploaded = uploadedCount;
        }
        if (diagnostics) {
            for (const auto& surface : plan.surfaces)
                if (surface.sampledFromCpu)
                    std::cerr << "[gs-replay] auxiliary FBP " << surface.frame.fbp << " uses captured CPU texture values\n";
            std::cerr << "[gs-replay] GPU triangle commands=" << gpuTriangles << '\n';
        }
        GLuint gpuQuery = 0;
        if (profile && glGenQueries && glBeginQuery && glEndQuery) {
            glGenQueries(1, &gpuQuery);
            glBeginQuery(GL_TIME_ELAPSED, gpuQuery);
        }
        std::vector<bool> initialized(plan.surfaces.size());
        std::size_t nextUpload = 0;
        const auto advanceRelevantUpload = [&] {
            while (nextUpload < frame.colorUploads.size() && !plan.uploadTargets[nextUpload]) ++nextUpload;
        };
        advanceRelevantUpload();
        for (std::size_t begin = 0;;) {
            while (nextUpload < frame.colorUploads.size() && frame.colorUploads[nextUpload].beforeDraw == begin) {
                if (const auto index = plan.uploadTargets[nextUpload]) {
                    if (!initialized[*index]) {
                        const auto tSeed0 = Clock::now();
                        const auto seed = makeGsReplaySeed(frame.initialVramBytes(), plan.surfaces[*index]);
                        if (profile) profile->seedMs += ms(tSeed0, Clock::now());
                        render(targets.items[*index], grid, {}, BLANK, &seed, false, profile);
                        initialized[*index] = true;
                    }
                    const auto tUp0 = Clock::now();
                    applyColorUpload(targets.items[*index], grid, frame.colorUploads[nextUpload]);
                    if (profile) profile->submitMs += ms(tUp0, Clock::now());
                }
                ++nextUpload;
                advanceRelevantUpload();
            }
            if (begin == plan.passes.size()) break;
            const auto index = plan.passes[begin].target;
            if (plan.passes[begin].clipped || plan.surfaces[index].sampledFromCpu) {
                ++begin;
                continue;
            }
            std::size_t end = begin;
            do {
                if (const auto producer = plan.passes[end].textureSurface) {
                    auto& dstDraw = gpuDraws[gpuOffsets[end]];
                    dstDraw.colorSource = targets.items[*producer].texture;
                    dstDraw.colorSourcePage = plan.surfaces[*producer].frame.fbp;
                    if (index == 0 && dstDraw.colorSourcePage == 80u) {
                        auto& batch = dstDraw.batch;
                        if (batch.state.prim.type == GS_PRIM_SPRITE && batch.state.prim.fst &&
                            batch.vertexCount == 2 &&
                            batch.vertices[0].v == 24 && batch.vertices[1].v == 24 + 480 * 16) {
                            batch.vertices[0].v = 8;
                            batch.vertices[1].v = 8 + 480 * 16;
                        }
                    }
                }
                ++end;
            } while (end < plan.passes.size() && (plan.passes[end].clipped || plan.passes[end].target == index) &&
                     (nextUpload == frame.colorUploads.size() || frame.colorUploads[nextUpload].beforeDraw != end));
            const auto batchSpan = std::span(gpuDraws).subspan(gpuOffsets[begin], gpuOffsets[end] - gpuOffsets[begin]);
            auto firstDrawClearsSurface = [&](const GsReplaySurface& surf) -> bool {
                if (batchSpan.empty()) return false;
                const auto& b = batchSpan.front().batch;
                const auto& st = b.state;
                const auto& ctx = st.context;
                if (st.prim.type != GS_PRIM_SPRITE || b.vertexCount != 2 || st.prim.tme || st.prim.abe) return false;
                if (ctx.frame.fbmsk != 0u) return false;
                const uint64_t test = ctx.test;
                if ((test & 1u) != 0u && ((test >> 1u) & 7u) != 1u) return false;
                if ((test & (1ull << 14u)) != 0u) return false;
                if (ctx.scissor.x0 != 0u || ctx.scissor.y0 != 0u ||
                    ctx.scissor.x1 + 1u < surf.width() || ctx.scissor.y1 + 1u < surf.height) return false;
                const float ofx = float(ctx.xyoffset.ofx) / 16.0f;
                const float ofy = float(ctx.xyoffset.ofy) / 16.0f;
                const float x0 = std::min(b.vertices[0].x, b.vertices[1].x) - ofx;
                const float x1 = std::max(b.vertices[0].x, b.vertices[1].x) - ofx;
                const float y0 = std::min(b.vertices[0].y, b.vertices[1].y) - ofy;
                const float y1 = std::max(b.vertices[0].y, b.vertices[1].y) - ofy;
                if (x0 > 0.0f || y0 > 0.0f || x1 < float(surf.width()) || y1 < float(surf.height)) return false;
                if (surf.depth) {
                    const bool zte = (test & (1ull << 16u)) != 0u;
                    const unsigned ztst = unsigned((test >> 17u) & 3u);
                    if (!zte || ztst != 1u || ctx.zbuf.zmask) return false;
                }
                return true;
            };
            std::optional<GsReplaySeed> seed;
            if (!initialized[index] && !firstDrawClearsSurface(plan.surfaces[index])) {
                const auto tSeed0 = Clock::now();
                seed = makeGsReplaySeed(frame.initialVramBytes(), plan.surfaces[index]);
                if (profile) profile->seedMs += ms(tSeed0, Clock::now());
            }
            render(targets.items[index], grid, batchSpan,
                   BLANK, seed ? &*seed : nullptr, initialized[index], profile);
            initialized[index] = true;
            begin = end;
        }
        if (!initialized.front()) {
            const auto tSeed0 = Clock::now();
            const auto seed = makeGsReplaySeed(frame.initialVramBytes(), plan.surfaces.front());
            if (profile) profile->seedMs += ms(tSeed0, Clock::now());
            render(targets.items.front(), grid, {}, BLANK, &seed, false, profile);
        }

        // Copy the visible rectangle only after all passes succeeded. GL's
        // framebuffer origin is bottom-left and the GS scanout starts at top-left.
        const auto tBlit0 = Clock::now();
        const auto& scanout = targets.items.front();
        const int width = target.texture.width, height = target.texture.height;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, scanout.id);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target.id);
        glBlitFramebuffer(0, scanout.texture.height - height, width, scanout.texture.height,
                          0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (profile) profile->submitMs += ms(tBlit0, Clock::now());
        if (gpuQuery) {
            glEndQuery(GL_TIME_ELAPSED);
            GLuint64 elapsedNs = 0;
            glGetQueryObjectui64v(gpuQuery, GL_QUERY_RESULT, &elapsedNs);
            glDeleteQueries(1, &gpuQuery);
            profile->gpuRenderMs = double(elapsedNs) * 1e-6;
        }
        if (diagnostics && wideZ16Sprites) std::cerr << "[gs-replay] wideZ16Sprites=" << wideZ16Sprites << '\n';
        return wideZ16Sprites;
    }

    // CPU-owned snapshots cross to the GL thread before any texture upload.
    void renderSnapshots(RenderTexture2D target, int scale, std::span<const GsTextureSnapshot> snapshots,
                         Color clear, const GsReplaySeed* seed = nullptr) const {
        const UploadedDraws uploaded(snapshots);
        render(target, scale, uploaded.draws, clear, seed);
    }

private:
    void applyColorUpload(RenderTexture2D target, GsRasterGrid raster, const GsReplayFrame::ColorUpload& upload) const {
        const int scale = raster.x;
        const auto& transfer = upload.transfer;
        const unsigned rowWidth = transfer.trxreg.rrw;
        const auto channels = upload.channels();
        const auto count = upload.pixels.size() / channels;
        if (channels == 3) {
            // CT24 shares CT32's RGB layout and leaves the high byte intact.
            const bool blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST);
            std::array<GLboolean, 4> mask{};
            glGetBooleanv(GL_COLOR_WRITEMASK, mask.data());
            BeginTextureMode(target);
            rlDisableColorBlend();
            rlDisableDepthTest();
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
            for (std::size_t offset = 0; offset < count;) {
                const auto pixel = upload.firstPixel + offset;
                const auto length = std::min(count - offset, rowWidth - pixel % rowWidth);
                const int x = int(transfer.trxpos.dsax + pixel % rowWidth);
                const int y = int(transfer.trxpos.dsay + pixel / rowWidth);
                const auto id = rlLoadTexture(upload.pixels.data() + offset * 3, int(length), 1,
                                              PIXELFORMAT_UNCOMPRESSED_R8G8B8, 1);
                if (!id) {
                    EndTextureMode();
                    glColorMask(mask[0], mask[1], mask[2], mask[3]);
                    if (blend) rlEnableColorBlend();
                    if (depth) rlEnableDepthTest();
                    throw std::runtime_error("Could not upload GS CT24 row");
                }
                const Texture2D row{id, int(length), 1, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8};
                const int mode = 3;
                const float grid[] = {float(target.texture.height), float(scale), raster.yScale()};
                const int origin[] = {x, y};
                BeginShaderMode(shader);
                SetShaderValue(shader, seedModeLocation, &mode, SHADER_UNIFORM_INT);
                SetShaderValue(shader, outputLocation, grid, SHADER_UNIFORM_VEC3);
                SetShaderValue(shader, uploadOriginLocation, origin, SHADER_UNIFORM_IVEC2);
                SetShaderValueTexture(shader, samplerLocation, row);
                DrawRectangle(x * scale, raster.edge(y), int(length) * scale, raster.edge(y + 1) - raster.edge(y), WHITE);
                EndShaderMode();
                UnloadTexture(row);
                offset += length;
            }
            EndTextureMode();
            glColorMask(mask[0], mask[1], mask[2], mask[3]);
            if (blend) rlEnableColorBlend();
            if (depth) rlEnableDepthTest();
            return;
        }
        std::vector<uint8_t> row;
        row.reserve(std::size_t(rowWidth) * scale * 4);
        rlActiveTextureSlot(0);
        glBindTexture(GL_TEXTURE_2D, target.texture.id);
        for (std::size_t offset = 0; offset < count;) {
            const auto pixel = upload.firstPixel + offset;
            const auto length = std::min(count - offset, rowWidth - pixel % rowWidth);
            const int x = int(transfer.trxpos.dsax + pixel % rowWidth) * scale;
            const int guestY = int(transfer.trxpos.dsay + pixel / rowWidth);
            const int y = target.texture.height - raster.edge(guestY + 1);
            row.clear();
            for (std::size_t i = offset; i < offset + length; ++i) {
                const auto first = upload.pixels.begin() + i * 4;
                for (int repeat = 0; repeat < scale; ++repeat) row.insert(row.end(), first, first + 4);
            }
            for (int repeat = 0; repeat < raster.edge(guestY + 1) - raster.edge(guestY); ++repeat)
                glTexSubImage2D(GL_TEXTURE_2D, 0, x, y + repeat, int(length) * scale, 1,
                                GL_RGBA, GL_UNSIGNED_BYTE, row.data());
            offset += length;
        }
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    struct UploadedDraws {
        std::vector<GsOpenGlTriangle> draws;
        std::unordered_map<GsSnapshotStorageKey, Texture2D, GsSnapshotStorageHash> textures;
        GsOpenGlProfile* profile{};
        ~UploadedDraws() { release(); }
        UploadedDraws() = default;
        void release() {
            const auto t0 = std::chrono::steady_clock::now();
            for (auto& entry : textures) destroyRgbaTexture(entry.second);
            textures.clear();
            if (profile)
                profile->cleanupMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
        explicit UploadedDraws(std::span<const GsTextureSnapshot> snapshots) {
            try {
                draws.reserve(snapshots.size());
                for (const auto& snapshot : snapshots) upload(snapshot);
            } catch (...) {
                release();
                throw;
            }
        }
        void upload(const GsTextureSnapshot& snapshot) {
            using Status = GsTextureSnapshot::Status;
            const auto& state = snapshot.batch.state;
            const auto width = state.textureWidth;
            const auto height = state.textureHeight;
            if (!snapshot.validTexturePayload())
                throw std::invalid_argument(
                    "Missing or invalid decoded GS texture snapshot: status=" + std::to_string(int(snapshot.status)) +
                    " psm=" + std::to_string(state.context.tex0.psm) +
                    " cpsm=" + std::to_string(state.context.tex0.cpsm) +
                    " mxl=" + std::to_string((state.context.tex1 >> 2) & 7u) +
                    " w=" + std::to_string(width) + " h=" + std::to_string(height) +
                    " tbp0=" + std::to_string(state.context.tex0.tbp0) +
                    " enc=" + std::to_string(int(snapshot.encoding)) +
                    " bytes=" + std::to_string(snapshot.storedBytes().size()));
            auto& draw = draws.emplace_back(GsOpenGlTriangle{snapshot.batch, {}});
            if (state.prim.tme) {
                auto& texture = textures[snapshot.storageKey()];
                if (!texture.id) {
                    std::vector<uint8_t> scratch;
                    texture = createRgbaTexture(width, height, snapshot.decodedPixels(scratch).data());
                }
                draw.texture = texture;
            }
        }
    };

public:
    // Call on the GL thread outside a drawing pass. Validate the whole batch
    // before touching the output so an unsupported draw cannot disappear.
    // The pass owns one depth surface and defaults to guest depth zero.
    void render(RenderTexture2D target, GsRasterGrid raster, std::span<const GsOpenGlTriangle> draws, Color clear,
                const GsReplaySeed* seed = nullptr, bool resume = false, GsOpenGlProfile* profile = nullptr) const {
        using Clock = std::chrono::steady_clock;
        const auto ms = [](Clock::time_point a, Clock::time_point b) {
            return std::chrono::duration<double, std::milli>(b - a).count();
        };
        const int scale = raster.x;
        if (profile) ++profile->passes;
        if (!target.id || target.texture.width <= 0 || target.texture.height <= 0 ||
            target.texture.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 ||
            scale < 1 || scale > 4 || target.texture.width % scale || raster.yDenominator <= 0 ||
            raster.yNumerator < raster.yDenominator || raster.edge(raster.guestRows(target.texture.height)) != target.texture.height)
            throw std::invalid_argument("Invalid GS raster target or scale");
        const GSZbufReg* depth = nullptr;
        bool needsDestination = false;
        const auto tVal0 = Clock::now();
        for (const auto& draw : draws) {
            validate(draw, target, draws.front().batch.state.context.frame);
            if (draw.colorSource.id == target.texture.id)
                throw std::invalid_argument("GS replay samples the active color attachment");
            const auto& context = draw.batch.state.context;
            needsDestination |= readsDestination(draw.batch.state) && !canReadAttachment(context);
            if (!usesDepth(context)) continue;
            if (depth && (context.zbuf.zbp != depth->zbp || context.zbuf.psm != depth->psm))
                throw std::invalid_argument("GS triangles require a single depth surface");
            depth = &context.zbuf;
        }
        if (profile) profile->planMs += ms(tVal0, Clock::now());

        struct SeedTextures {
            const GsOpenGlTriangles* owner{};
            Texture2D color{}, depth{};
            GsOpenGlProfile* profile{};
            ~SeedTextures() {
                const auto t0 = Clock::now();
                if (owner) {
                    owner->releaseSeedTexture(color);
                    owner->releaseSeedTexture(depth);
                }
                if (profile) profile->cleanupMs += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            }
        } initial{this, {}, {}, profile};
        const bool seedDepth = seed && !seed->depth.empty();
        if (seed) {
            const auto tSeedUp0 = Clock::now();
            const auto width = target.texture.width / scale;
            const auto height = raster.guestRows(target.texture.height);
            const auto bytes = std::size_t(width) * height * 4;
            if (seed->width != width || seed->height != height || seed->color.size() != bytes ||
                (seedDepth && seed->depth.size() != bytes) || (depth && !seedDepth) || resume)
                throw std::invalid_argument("GS replay seed dimensions or depth do not match the target");
            initial.color = acquireSeedTexture(width, height, seed->color.data());
            if (seedDepth) initial.depth = acquireSeedTexture(width, height, seed->depth.data());
            if (profile) profile->seedMs += ms(tSeedUp0, Clock::now());
        }

        const auto tDest0 = Clock::now();
        Texture2D destination{};
        if (needsDestination) {
            destination = getDestination(target.texture.width, target.texture.height);
        }
        if (profile) profile->targetAllocMs += ms(tDest0, Clock::now());

        const auto tSub0 = Clock::now();
        struct RenderScope {
            bool inTextureMode{false};
            bool restored{false};
            bool blendEnabled{false};
            bool depthEnabled{false};
            bool cullEnabled{false};
            GLboolean oldDepthMask{GL_TRUE};
            std::array<GLboolean, 4> oldColorMask{GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
            GLint oldDepthFunc{GL_LESS};
            GLdouble oldDepthClear{1.0};

            explicit RenderScope(RenderTexture2D target) {
                BeginTextureMode(target);
                inTextureMode = true;
                blendEnabled = glIsEnabled(GL_BLEND);
                depthEnabled = glIsEnabled(GL_DEPTH_TEST);
                cullEnabled = glIsEnabled(GL_CULL_FACE);
                glGetBooleanv(GL_DEPTH_WRITEMASK, &oldDepthMask);
                glGetBooleanv(GL_COLOR_WRITEMASK, oldColorMask.data());
                glGetIntegerv(GL_DEPTH_FUNC, &oldDepthFunc);
                glGetDoublev(GL_DEPTH_CLEAR_VALUE, &oldDepthClear);
                glClearDepth(1.0);
                glDepthMask(GL_TRUE);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            }

            void finish() {
                if (inTextureMode) {
                    EndTextureMode();
                    inTextureMode = false;
                }
                restore();
            }

            void restore() {
                if (restored) return;
                restored = true;
                glDepthFunc(static_cast<GLenum>(oldDepthFunc));
                glDepthMask(oldDepthMask);
                glColorMask(oldColorMask[0], oldColorMask[1], oldColorMask[2], oldColorMask[3]);
                glClearDepth(oldDepthClear);
                if (cullEnabled) glEnable(GL_CULL_FACE);
                else glDisable(GL_CULL_FACE);
                if (depthEnabled) rlEnableDepthTest();
                else rlDisableDepthTest();
                if (blendEnabled) rlEnableColorBlend();
            }

            ~RenderScope() {
                if (inTextureMode) EndTextureMode();
                restore();
            }
        } renderScope(target);

        if (!resume && (depth || seedDepth)) {
            GLint bits = 0;
            if (target.depth.id)
                glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                                       GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &bits);
            if (bits < 16) {
                throw std::invalid_argument("GS target requires a depth attachment of at least 16 bits");
            }
        }
        if (!resume) ClearBackground(clear);
        rlDisableColorBlend();
        if (depth || seedDepth) rlEnableDepthTest();
        else rlDisableDepthTest();
        if (seed) {
            const float grid[] = {float(target.texture.height), float(scale), raster.yScale()};
            const int seedMode = seedDepth ? 2 : 1;
            glDepthFunc(GL_ALWAYS);
            BeginShaderMode(shader);
            SetShaderValue(shader, seedModeLocation, &seedMode, SHADER_UNIFORM_INT);
            SetShaderValue(shader, outputLocation, grid, SHADER_UNIFORM_VEC3);
            SetShaderValueTexture(shader, samplerLocation, initial.color);
            if (seedDepth) SetShaderValueTexture(shader, destinationLocation, initial.depth);
            DrawRectangle(0, 0, target.texture.width, target.texture.height, WHITE);
            EndShaderMode();
            if (profile) ++profile->drawCalls;
        }
        if (!draws.empty()) {
            rlDrawRenderBatchActive();
            renderBatchedDraws(draws, target.texture, raster, destination, profile);
        }
        renderScope.finish();
        if (profile) profile->submitMs += ms(tSub0, Clock::now());
    }

private:
    using TextureBarrier = void (GLAD_API_PTR*)();

    static TextureBarrier loadTextureBarrier() {
        if (std::getenv("DRAKENGARD_GS_COPY_DESTINATION")) return nullptr;
        GLint major = 0, minor = 0, count = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        bool supported = major > 4 || (major == 4 && minor >= 5);
        if (!supported && glGetStringi) {
            glGetIntegerv(GL_NUM_EXTENSIONS, &count);
            for (GLint i = 0; i < count; ++i) {
                const auto* extension = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, i));
                if (extension && std::string_view(extension) == "GL_ARB_texture_barrier") {
                    supported = true;
                    break;
                }
            }
        }
        return supported ? reinterpret_cast<TextureBarrier>(glfwGetProcAddress("glTextureBarrier")) : nullptr;
    }

    static int gsAlphaComparison(const GSContext& context) {
        return (context.test & 1) ? int((context.test >> 1) & 7) : 1;
    }

    bool canReadAttachment(const GSContext&) const {
        // Each primitive pass covers every output pixel at most once, and the
        // two AFAIL passes operate on disjoint alpha-test pixel sets.
        return textureBarrier != nullptr;
    }

    static bool passesAlphaTestCpu(int alpha, int reference, int comparison) noexcept {
        switch (comparison) {
        case 0: return false;
        case 1: return true;
        case 2: return alpha < reference;
        case 3: return alpha <= reference;
        case 4: return alpha == reference;
        case 5: return alpha >= reference;
        case 6: return alpha > reference;
        case 7: return alpha != reference;
        default: return false;
        }
    }

    static bool readsDestination(const GSDrawState& state) {
        return state.prim.abe || (state.context.test & (1u << 14));
    }

    static unsigned depthTest(const GSContext& context) { return gsReplayDepthTest(context); }

    static bool usesDepth(const GSContext& context) {
        return gsReplayUsesDepth(context);
    }

    static bool usesWideSpriteZ(const GSPrimitiveBatch& batch) {
        return batch.state.prim.type == GS_PRIM_SPRITE && batch.vertices[1].z > 65535 &&
               usesDepth(batch.state.context);
    }

    static void validate(const GsOpenGlTriangle& draw, RenderTexture2D target, const GSFrameReg& frame) {
        const auto& state = draw.batch.state;
        const auto& context = state.context;
        const auto type = state.prim.type;
        const bool sprite = type == GS_PRIM_SPRITE;
        constexpr uint64_t testBits = (1u << 19) - 1;
        if (draw.batch.vertexCount != (sprite ? 2 : 3) ||
            (!sprite && type != GS_PRIM_TRIANGLE && type != GS_PRIM_TRISTRIP && type != GS_PRIM_TRIFAN) ||
            context.frame.psm != GS_PSM_CT32 || context.frame.fbp != frame.fbp || context.frame.fbw != frame.fbw ||
            context.frame.fbmsk || context.fba || (context.test & ~testBits) ||
            state.prim.aa1 || state.scanmsk || state.dthe)
            throw std::invalid_argument("Unsupported GS primitive or framebuffer state: FBP=" + std::to_string(context.frame.fbp) +
                " primitive=" + std::to_string(type) + " vertices=" + std::to_string(draw.batch.vertexCount) +
                " FBMSK=" + std::to_string(context.frame.fbmsk) + " TEST=" + std::to_string(context.test) +
                " FBA=" + std::to_string(context.fba) + " FGE=" + std::to_string(state.prim.fge) +
                " AA1=" + std::to_string(state.prim.aa1) + " SCANMSK=" + std::to_string(state.scanmsk) +
                " DTHE=" + std::to_string(state.dthe) + " ZMSK=" + std::to_string(context.zbuf.zmask));
        const uint64_t alpha = context.alpha;
        if (state.prim.abe && ((alpha & ~0xff000000ffull) || (alpha & 3) == 3 || ((alpha >> 2) & 3) == 3 ||
                               ((alpha >> 4) & 3) == 3 || ((alpha >> 6) & 3) == 3 || state.colclamp > 1))
            throw std::invalid_argument("Unsupported GS blend selectors or COLCLAMP");
        if (usesDepth(context) && ((context.zbuf.psm != GS_PSM_Z16 && context.zbuf.psm != GS_PSM_Z16S) ||
                                   context.frame.fbp == context.zbuf.zbp))
            throw std::invalid_argument("Unsupported GS depth format or overlapping surface base");
        if (state.prim.tme) {
            const auto format = context.tex0.psm;
            if ((format != GS_PSM_CT32 && format != GS_PSM_CT24 && format != GS_PSM_T8 && format != GS_PSM_T4) || context.tex0.tfx > 1 ||
                ((context.tex1 >> 2) & 7) || !std::has_single_bit(state.textureWidth) ||
                !std::has_single_bit(state.textureHeight) || state.textureWidth > 1024 || state.textureHeight > 1024 ||
                !draw.texture.id || draw.texture.id == target.texture.id || draw.texture.width != state.textureWidth ||
                draw.texture.height != state.textureHeight || draw.texture.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8)
                throw std::invalid_argument("Unsupported GS texture snapshot or feedback");
            for (unsigned axis = 0; axis < 2; ++axis) {
                const auto mode = (context.clamp >> (2 * axis)) & 3;
                const auto low = (context.clamp >> (4 + 20 * axis)) & 1023;
                const auto high = (context.clamp >> (14 + 20 * axis)) & 1023;
                const auto size = axis == 0 ? state.textureWidth : state.textureHeight;
                if (mode == 3 || (mode == 2 && (low > high || high >= size)))
                    throw std::invalid_argument("GS texture addressing outside the decoded snapshot");
            }
        }
        const double maxDepth = std::numeric_limits<uint32_t>::max();
        for (const auto& vertex : std::span(draw.batch.vertices).first(draw.batch.vertexCount)) {
            if (!std::isfinite(vertex.x) || !std::isfinite(vertex.y) || vertex.x < 0 || vertex.y < 0 ||
                vertex.x >= 4096 || vertex.y >= 4096)
                throw std::invalid_argument("Invalid GS triangle coordinates");
            if (usesDepth(context) && (!(vertex.z >= 0 && vertex.z <= maxDepth) || vertex.z != std::floor(vertex.z)))
                throw std::invalid_argument(sprite ? "GS sprite depth outside unsigned 32-bit integer range" :
                                                     "GS triangle depth outside unsigned 32-bit integer range");
            if (state.prim.tme && !state.prim.fst &&
                (!(vertex.q > 1e-8f && vertex.q <= 64) ||
                 !(std::abs(vertex.s) <= 4096.0f * vertex.q) || !(std::abs(vertex.t) <= 4096.0f * vertex.q)))
                throw std::invalid_argument("GS perspective texture coordinates outside supported range: " +
                    std::to_string(vertex.s) + "," + std::to_string(vertex.t) + "," + std::to_string(vertex.q));
        }
    }

    struct BatchCommand {
        uint32_t primIndex{};
        uint32_t drawIndex{};
        GLenum depthFunc{GL_ALWAYS};
        bool rgbMask{true};
        bool alphaMask{true};
        bool depthMask{false};
        uint8_t hwBlendMode{0};
        GLuint texId{};
        GLuint colorSrcId{};
        bool readsDst{false};
        bool samePrimSecondPass{false};
        int left{}, top{}, right{}, bottom{};
    };

    void renderBatchedDraws(std::span<const GsOpenGlTriangle> draws, Texture2D attachment, GsRasterGrid raster,
                            Texture2D destination, GsOpenGlProfile* profile) const {
        const int width = attachment.width, height = attachment.height, scale = raster.x;
        constexpr std::array<GLenum, 4> comparisons{GL_NEVER, GL_ALWAYS, GL_LEQUAL, GL_LESS};

        primDataScratch.clear();
        batchCmdScratch.clear();
        primDataScratch.reserve(draws.size() * 36);
        batchCmdScratch.reserve(draws.size());

        const auto f2u = [](float value) noexcept -> uint32_t { return std::bit_cast<uint32_t>(value); };
        const auto packRgba = [](uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept -> uint32_t {
            return uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16) | (uint32_t(a) << 24);
        };

        uint32_t currentDrawIndex = 0;
        for (const auto& draw : draws) {
            const uint32_t drawIdx = currentDrawIndex++;
            const auto& state = draw.batch.state;
            const auto& context = state.context;
            const auto zTest = depthTest(context);
            if (zTest == 0) continue;

            std::array<Vector2, 3> positions{};
            std::array<uint32_t, 3> packedColors{};
            std::array<Vector3, 3> coordinates{};
            std::array<float, 3> depths{};
            std::array<uint8_t, 3> fogFactors{};
            const bool interpolateDepth = usesDepth(context);
            const int sprite = state.prim.type == GS_PRIM_SPRITE;
            for (size_t index = 0; index < positions.size(); ++index) {
                const auto& vertex = draw.batch.vertices[sprite && index == 2 ? 1 : index];
                positions[index] = {vertex.x - (context.xyoffset.ofx >> 4), vertex.y - (context.xyoffset.ofy >> 4)};
                packedColors[index] = packRgba(vertex.r, vertex.g, vertex.b, vertex.a);
                coordinates[index] = state.prim.fst ? Vector3{float(vertex.u), float(vertex.v), 1.0f}
                                                  : Vector3{vertex.s, vertex.t, vertex.q};
                if (interpolateDepth) {
                    depths[index] = sprite ? float(uint32_t(draw.batch.vertices[1].z) & 0xffffu)
                                           : float(uint32_t(vertex.z) & 0xffffu);
                }
                fogFactors[index] = vertex.fog;
            }
            const auto& scissor = context.scissor;
            const auto [a, b, c] = positions;
            const int left = std::max(int(scissor.x0), int(std::floor(std::min({a.x, b.x, c.x}))));
            const int right = std::min({int(scissor.x1) + 1, width / scale, int(std::ceil(std::max({a.x, b.x, c.x}))) + 1});
            const int top = std::max(int(scissor.y0), int(std::floor(std::min({a.y, b.y, c.y}))));
            const int bottom = std::min({int(scissor.y1) + 1, raster.guestRows(height), int(std::ceil(std::max({a.y, b.y, c.y}))) + 1});
            if (left >= right || top >= bottom) continue;

            bool useTriGeom = false;
            if (!sprite) {
                const float ax = a.x - c.x, ay = a.y - c.y;
                const float bx = b.x - c.x, by = b.y - c.y;
                const float absDet = std::abs(by * ax - bx * ay);
                if (absDet < 0.001f) continue;
                const int bboxArea = (right - left) * (bottom - top);
                if (bboxArea >= 1024) {
                    const float d0x = b.x - c.x, d0y = b.y - c.y;
                    const float d1x = c.x - a.x, d1y = c.y - a.y;
                    const float d2x = a.x - b.x, d2y = a.y - b.y;
                    const float e0 = std::sqrt(d0x * d0x + d0y * d0y);
                    const float e1 = std::sqrt(d1x * d1x + d1y * d1y);
                    const float e2 = std::sqrt(d2x * d2x + d2y * d2y);
                    const float minAlt = absDet / std::max({e0, e1, e2, 1.0f});
                    useTriGeom = minAlt >= 4.0f;
                }
            }

            // Compute exact integer range of rgba.a before alpha test / blend.
            int vMinA = 0, vMaxA = 255;
            if (!state.prim.iip || sprite) {
                const int va = int(draw.batch.vertices[sprite ? 1 : 2].a);
                vMinA = vMaxA = va;
            } else {
                const int va0 = int(draw.batch.vertices[0].a);
                const int va1 = int(draw.batch.vertices[1].a);
                const int va2 = int(draw.batch.vertices[2].a);
                if (va0 == va1 && va1 == va2) {
                    vMinA = vMaxA = va2;
                } else {
                    const int mn = std::min({va0, va1, va2});
                    const int mx = std::max({va0, va1, va2});
                    vMinA = std::max(0, mn - 1);
                    vMaxA = std::min(255, mx + 1);
                }
            }
            int alphaMin = vMinA, alphaMax = vMaxA;
            if (state.prim.tme && context.tex0.tcc != 0) {
                const int texMinA = draw.colorSource.id ? 0 : int(draw.textureMinAlpha);
                const int texMaxA = draw.colorSource.id ? 255 : int(draw.textureMaxAlpha);
                if (context.tex0.tfx == 1) {
                    alphaMin = texMinA;
                    alphaMax = texMaxA;
                } else {
                    alphaMin = std::min(255, (texMinA * vMinA) >> 7);
                    alphaMax = std::min(255, (texMaxA * vMaxA) >> 7);
                }
            }

            const bool writeDepth = gsReplayWritesDepth(context);
            int alphaComparison = gsAlphaComparison(context);
            const int alphaReference = int((context.test >> 4) & 255);
            const unsigned failAction = (context.test >> 12) & 3u;
            const int destinationAlpha = context.test & (1u << 14) ? int((context.test >> 15) & 1) : -1;
            const bool hasDate = destinationAlpha >= 0;

            bool emitPass1 = false;
            bool emitPass2 = false;
            if (alphaComparison > 1 && failAction == 1 && !writeDepth) {
                // Pass 1 and Pass 2 both write (T, T, F) on complementary pixel sets.
                alphaComparison = 1;
                emitPass1 = true;
            } else {
                bool anyPass = false, anyFail = false;
                switch (alphaComparison) {
                case 0: anyPass = false; anyFail = true; break;
                case 1: anyPass = true; anyFail = false; break;
                case 2: anyPass = alphaMin < alphaReference; anyFail = alphaMax >= alphaReference; break;
                case 3: anyPass = alphaMin <= alphaReference; anyFail = alphaMax > alphaReference; break;
                case 4: anyPass = (alphaMin <= alphaReference && alphaReference <= alphaMax);
                        anyFail = (alphaMin != alphaReference || alphaMax != alphaReference); break;
                case 5: anyPass = alphaMax >= alphaReference; anyFail = alphaMin < alphaReference; break;
                case 6: anyPass = alphaMax > alphaReference; anyFail = alphaMin <= alphaReference; break;
                case 7: anyPass = (alphaMin != alphaReference || alphaMax != alphaReference);
                        anyFail = (alphaMin <= alphaReference && alphaReference <= alphaMax); break;
                default: anyPass = false; anyFail = true; break;
                }
                emitPass1 = (alphaComparison != 0) && anyPass;
                emitPass2 = (alphaComparison != 1) && anyFail &&
                            (failAction == 1 || (failAction == 2 && writeDepth) || failAction == 3);
            }
            if (!emitPass1 && !emitPass2) continue;

            // Determine whether blending actually depends on destination pixels.
            bool effectiveAbe = state.prim.abe && (!state.pabe || alphaMax >= 128);
            bool blendKeepsDstRgb = false;
            if (effectiveAbe && !state.pabe) {
                const unsigned sel = unsigned(context.alpha & 255u);
                const unsigned fix = unsigned((context.alpha >> 32) & 255u);
                if ((state.colclamp & 1u) != 0 &&
                    ((sel == 0x44u && alphaMin == 128 && alphaMax == 128) || (sel == 0x64u && fix == 128u))) {
                    effectiveAbe = false;
                } else if ((sel == 0x44u || sel == 0x48u) && alphaMin == 0 && alphaMax == 0) {
                    effectiveAbe = false;
                    blendKeepsDstRgb = true;
                }
            }

            const GLenum depthFunc = usesWideSpriteZ(draw.batch) ? GL_ALWAYS : comparisons[zTest];
            const uint32_t packedFogFactors = uint32_t(fogFactors[0]) | (uint32_t(fogFactors[1]) << 8) |
                                              (uint32_t(fogFactors[2]) << 16);
            const uint32_t packedFogColor = uint32_t(state.fogR) | (uint32_t(state.fogG) << 8) |
                                            (uint32_t(state.fogB) << 16);
            const uint32_t packedModes =
                (state.prim.iip ? 1u : 0u) | (state.prim.tme ? 2u : 0u) | (state.prim.fst ? 4u : 0u) |
                ((context.tex0.tfx & 1u) << 3) | ((context.tex0.tcc != 0 ? 1u : 0u) << 4) |
                ((state.linearFilter ? 1u : 0u) << 5) | ((state.prim.fge ? 1u : 0u) << 6) |
                ((sprite ? 1u : 0u) << 7) | ((useTriGeom ? 1u : 0u) << 8);
            const uint32_t packedWrapU = uint32_t(context.clamp & 3u) |
                                         (uint32_t((context.clamp >> 4) & 0xfffffu) << 2);
            const uint32_t packedWrapV = uint32_t((context.clamp >> 2) & 3u) |
                                         (uint32_t((context.clamp >> 24) & 0xfffffu) << 2);
            const uint32_t packedColorSrc =
                (uint32_t(context.tex0.tbp0 / GSMem::BLOCKS_PER_PAGE) & 511u) |
                ((uint32_t(context.tex0.tbw) & 255u) << 9) |
                ((draw.colorSourcePage & 511u) << 17) |
                ((uint32_t(draw.colorSource.id ? scale : 0) & 7u) << 26);
            const float px0 = float(left * scale);
            const float px1 = float(right * scale);
            const float py0 = float(height - raster.edge(bottom));
            const float py1 = float(height - raster.edge(top));

            bool emittedFirst = false;
            const auto appendSubpass = [&](bool failedAlpha, bool rgb, bool alpha, bool depth, bool isSecondPass) {
                if (blendKeepsDstRgb) rgb = false;
                if (!rgb && !alpha && !depth) return;
                const bool passUsesBlend = effectiveAbe && rgb;
                uint8_t hwBlendMode = 0u;
                if (passUsesBlend && !hasDate && !state.pabe && (state.colclamp & 1u) != 0u) {
                    const unsigned sel = unsigned(context.alpha & 255u);
                    const unsigned fix = unsigned((context.alpha >> 32) & 255u);
                    if ((sel == 0x44u && alphaMax <= 128) || (sel == 0x64u && fix <= 128u)) {
                        hwBlendMode = 1u;
                    } else if ((sel == 0x48u && alphaMax <= 128) || (sel == 0x68u && fix <= 128u)) {
                        hwBlendMode = 2u;
                    }
                }
                const bool passReadsDst = (passUsesBlend && hwBlendMode == 0u) || hasDate;
                const uint32_t packedBlend =
                    (passUsesBlend ? 1u : 0u) | (uint32_t(context.alpha & 255u) << 1) |
                    (uint32_t((context.alpha >> 32) & 255u) << 9) |
                    (uint32_t(state.colclamp & 1u) << 17) | ((state.pabe ? 1u : 0u) << 18) |
                    ((hwBlendMode != 0u ? 1u : 0u) << 19);
                const uint32_t packedAlphaTest =
                    (uint32_t(alphaComparison) & 15u) | ((uint32_t(alphaReference) & 255u) << 4) |
                    ((failedAlpha ? 1u : 0u) << 12) | (uint32_t(destinationAlpha + 1) << 13);

                const std::size_t oldSize = primDataScratch.size();
                const uint32_t primIndex = static_cast<uint32_t>(oldSize / 36);
                primDataScratch.resize(oldSize + 36);
                uint32_t* dst = primDataScratch.data() + oldSize;
                dst[0] = f2u(positions[0].x); dst[1] = f2u(positions[0].y); dst[2] = f2u(positions[1].x); dst[3] = f2u(positions[1].y);
                dst[4] = f2u(positions[2].x); dst[5] = f2u(positions[2].y); dst[6] = f2u(depths[0]); dst[7] = f2u(depths[1]);
                dst[8] = f2u(depths[2]); dst[9] = f2u(coordinates[0].x); dst[10] = f2u(coordinates[0].y); dst[11] = f2u(coordinates[0].z);
                dst[12] = f2u(coordinates[1].x); dst[13] = f2u(coordinates[1].y); dst[14] = f2u(coordinates[1].z); dst[15] = f2u(coordinates[2].x);
                dst[16] = f2u(coordinates[2].y); dst[17] = f2u(coordinates[2].z); dst[18] = 0u; dst[19] = 0u;
                dst[20] = packedColors[0]; dst[21] = packedColors[1]; dst[22] = packedColors[2]; dst[23] = packedFogFactors;
                dst[24] = packedFogColor; dst[25] = packedModes; dst[26] = packedBlend; dst[27] = packedAlphaTest;
                dst[28] = packedWrapU; dst[29] = packedWrapV; dst[30] = packedColorSrc; dst[31] = 0u;
                dst[32] = f2u(px0); dst[33] = f2u(py0); dst[34] = f2u(px1); dst[35] = f2u(py1);
                batchCmdScratch.push_back(BatchCommand{
                    primIndex, drawIdx, depthFunc, rgb, alpha, depth, hwBlendMode,
                    state.prim.tme ? draw.texture.id : 0u,
                    draw.colorSource.id,
                    passReadsDst,
                    isSecondPass && emittedFirst,
                    left, top, right, bottom,
                });
                emittedFirst = true;
            };

            if (emitPass1) appendSubpass(false, true, true, writeDepth, false);
            if (emitPass2) {
                switch (failAction) {
                case 1: appendSubpass(true, true, true, false, true); break;   // FB_ONLY
                case 2: appendSubpass(true, false, false, true, true); break;  // ZB_ONLY
                case 3: appendSubpass(true, true, false, false, true); break;  // RGB_ONLY
                }
            }
        }

        if (batchCmdScratch.empty()) return;

        // Upload all primitive records for this pass in a single orphaned TBO transfer.
        glDisable(GL_CULL_FACE);
        glUseProgram(batchShader.id);
        glUniform3f(batchOutputLocation, float(height), float(scale), raster.yScale());
        glUniform1f(batchOutputWidthLocation, float(width));
        glBindVertexArray(batchVao);
        glBindBuffer(GL_TEXTURE_BUFFER, batchTboBuffer);
        glBufferData(GL_TEXTURE_BUFFER, static_cast<GLsizeiptr>(primDataScratch.size() * sizeof(uint32_t)),
                     primDataScratch.data(), GL_STREAM_DRAW);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_BUFFER, batchTboTexture);
        glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32UI, batchTboBuffer);

        GLenum curDepthFunc = 0;
        bool curRgb = true, curAlpha = true, curDepth = true;
        uint8_t curHwBlend = 0u;
        bool maskInitialized = false;
        GLuint curTex0 = 0, curTex1 = 0, curTex2 = 0;
        bool targetColorDirty = true; // ClearBackground / seed / resumed surface preceded this pass.
        uint32_t singleDirtyDraw = std::numeric_limits<uint32_t>::max();

        const auto applyState = [&](GLenum depthFunc, bool rgb, bool alpha, bool depth, uint8_t hwBlend,
                                    GLuint tex0, GLuint tex1, GLuint tex2) {
            if (depthFunc != curDepthFunc) {
                glDepthFunc(depthFunc);
                curDepthFunc = depthFunc;
            }
            if (!maskInitialized || rgb != curRgb || alpha != curAlpha) {
                glColorMask(rgb, rgb, rgb, alpha);
                curRgb = rgb;
                curAlpha = alpha;
            }
            if (!maskInitialized || depth != curDepth) {
                glDepthMask(depth);
                curDepth = depth;
            }
            if (!maskInitialized || hwBlend != curHwBlend) {
                if (hwBlend == 0u) {
                    glDisable(GL_BLEND);
                } else {
                    if (curHwBlend == 0u || !maskInitialized) {
                        glEnable(GL_BLEND);
                        glBlendEquation(GL_FUNC_ADD);
                    }
                    if (hwBlend == 1u) {
                        glBlendFuncSeparate(GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, GL_ONE, GL_ZERO);
                    } else {
                        glBlendFuncSeparate(GL_SRC1_ALPHA, GL_ONE, GL_ONE, GL_ZERO);
                    }
                }
                curHwBlend = hwBlend;
            }
            maskInitialized = true;
            if (tex0 && tex0 != curTex0) {
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, tex0);
                curTex0 = tex0;
            }
            if (tex1 && tex1 != curTex1) {
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, tex1);
                curTex1 = tex1;
            }
            if (tex2 && tex2 != curTex2) {
                glActiveTexture(GL_TEXTURE2);
                glBindTexture(GL_TEXTURE_2D, tex2);
                curTex2 = tex2;
            }
        };

        struct GuestRect { int left, top, right, bottom; };
        std::vector<GuestRect> activeRects;
        std::array<uint64_t, 8> tileMask{};
        const auto computeTileMask = [](int left, int top, int right, int bottom) noexcept {
            std::array<uint64_t, 8> bits{};
            const int tx0 = std::clamp(left >> 5, 0, 31);
            const int tx1 = std::clamp((right - 1) >> 5, 0, 31);
            const int ty0 = std::clamp(top >> 5, 0, 15);
            const int ty1 = std::clamp((bottom - 1) >> 5, 0, 15);
            const uint32_t rowBits = (tx1 - tx0 >= 31) ? 0xffffffffu : (((1u << (tx1 - tx0 + 1)) - 1u) << tx0);
            for (int ty = ty0; ty <= ty1; ++ty) {
                bits[ty >> 1] |= uint64_t(rowBits) << ((ty & 1) * 32);
            }
            return bits;
        };

        const std::size_t cmdCount = batchCmdScratch.size();
        for (std::size_t i = 0; i < cmdCount;) {
            const auto& first = batchCmdScratch[i];
            const bool readsDst = first.readsDst;
            GLuint tex0 = first.texId;
            GLuint tex1 = first.colorSrcId;
            std::size_t end = i + 1;

            if (!readsDst) {
                while (end < cmdCount) {
                    const auto& next = batchCmdScratch[end];
                    if (next.readsDst || next.hwBlendMode != first.hwBlendMode || next.depthFunc != first.depthFunc ||
                        next.rgbMask != first.rgbMask || next.alphaMask != first.alphaMask ||
                        next.depthMask != first.depthMask) break;
                    if (next.texId && tex0 && next.texId != tex0) break;
                    if (next.colorSrcId && tex1 && next.colorSrcId != tex1) break;
                    if (next.texId) tex0 = next.texId;
                    if (next.colorSrcId) tex1 = next.colorSrcId;
                    ++end;
                }
            } else if (textureBarrier) {
                const bool writesColor = first.rgbMask || first.alphaMask;
                activeRects.clear();
                tileMask.fill(0);
                if (writesColor) {
                    activeRects.push_back({first.left, first.top, first.right, first.bottom});
                    tileMask = computeTileMask(first.left, first.top, first.right, first.bottom);
                }
                while (end < cmdCount) {
                    const auto& next = batchCmdScratch[end];
                    if (!next.readsDst || next.depthFunc != first.depthFunc ||
                        next.rgbMask != first.rgbMask || next.alphaMask != first.alphaMask ||
                        next.depthMask != first.depthMask) break;
                    if (next.texId && tex0 && next.texId != tex0) break;
                    if (next.colorSrcId && tex1 && next.colorSrcId != tex1) break;
                    if (writesColor) {
                        const auto nextMask = computeTileMask(next.left, next.top, next.right, next.bottom);
                        bool mayOverlap = false;
                        for (std::size_t w = 0; w < tileMask.size(); ++w) {
                            if (tileMask[w] & nextMask[w]) { mayOverlap = true; break; }
                        }
                        if (mayOverlap) {
                            bool overlaps = false;
                            for (const auto& r : activeRects) {
                                if (next.left < r.right && r.left < next.right &&
                                    next.top < r.bottom && r.top < next.bottom) {
                                    overlaps = true;
                                    break;
                                }
                            }
                            if (overlaps) break;
                        }
                        for (std::size_t w = 0; w < tileMask.size(); ++w) tileMask[w] |= nextMask[w];
                        activeRects.push_back({next.left, next.top, next.right, next.bottom});
                    }
                    if (next.texId) tex0 = next.texId;
                    if (next.colorSrcId) tex1 = next.colorSrcId;
                    ++end;
                }
            }

            GLuint tex2 = 0;
            if (readsDst) {
                if (textureBarrier) {
                    // Pass 2 of the same primitive discards all pixels written by Pass 1,
                    // so if only Pass 1 of this exact primitive wrote since the last barrier,
                    // every pixel read by Pass 2 is still untouched.
                    const bool skipSamePrimBarrier = (end == i + 1) && first.samePrimSecondPass &&
                                                     singleDirtyDraw == first.drawIndex;
                    if (targetColorDirty && !skipSamePrimBarrier) {
                        textureBarrier();
                        targetColorDirty = false;
                        singleDirtyDraw = std::numeric_limits<uint32_t>::max();
                        if (profile) ++profile->destinationBarriers;
                    }
                    tex2 = attachment.id;
                } else {
                    tex2 = destination.id;
                    if (!first.samePrimSecondPass) {
                        glActiveTexture(GL_TEXTURE2);
                        glBindTexture(GL_TEXTURE_2D, destination.id);
                        curTex2 = destination.id;
                        const int bottomY = height - raster.edge(first.bottom);
                        const int copyW = (first.right - first.left) * scale;
                        const int copyH = raster.edge(first.bottom) - raster.edge(first.top);
                        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, first.left * scale, bottomY,
                                            first.left * scale, bottomY, copyW, copyH);
                        if (profile) {
                            ++profile->destinationCopies;
                            profile->destinationCopyPixels += uint64_t(copyW) * uint64_t(copyH);
                        }
                    }
                }
            }

            applyState(first.depthFunc, first.rgbMask, first.alphaMask, first.depthMask, first.hwBlendMode, tex0, tex1, tex2);
            glDrawArrays(GL_TRIANGLES, static_cast<GLint>(first.primIndex * 6),
                         static_cast<GLsizei>((end - i) * 6));
            if (first.rgbMask || first.alphaMask) {
                if (!targetColorDirty && (end == i + 1) && !first.samePrimSecondPass) {
                    singleDirtyDraw = first.drawIndex;
                } else {
                    singleDirtyDraw = std::numeric_limits<uint32_t>::max();
                }
                targetColorDirty = true;
            }
            if (profile) ++profile->drawCalls;
            i = end;
        }

        if (curHwBlend != 0u) {
            glDisable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_BUFFER, 0);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindBuffer(GL_TEXTURE_BUFFER, 0);
        glBindVertexArray(0);
        glUseProgram(0);
    }

    static constexpr const char* BatchVertexShader = R"GLSL(#version 330
uniform usamplerBuffer gsPrimData;
uniform vec3 outputGrid;
uniform float outputWidth;

flat out vec4 vPos01;
flat out vec4 vPos2Z01;
flat out vec4 vZ2Coord0;
flat out vec4 vCoord12a;
flat out vec2 vCoord2bc;
flat out uvec4 vColorsFog;
flat out uvec4 vState0;
flat out uvec4 vState1;
flat out vec4 vScissorGl;

void main() {
    int primId = gl_VertexID / 6;
    int corner = gl_VertexID - primId * 6;
    int base = primId * 9;

    vPos01 = uintBitsToFloat(texelFetch(gsPrimData, base + 0));
    vPos2Z01 = uintBitsToFloat(texelFetch(gsPrimData, base + 1));
    vZ2Coord0 = uintBitsToFloat(texelFetch(gsPrimData, base + 2));
    vCoord12a = uintBitsToFloat(texelFetch(gsPrimData, base + 3));
    vCoord2bc = uintBitsToFloat(texelFetch(gsPrimData, base + 4)).xy;
    vColorsFog = texelFetch(gsPrimData, base + 5);
    vState0 = texelFetch(gsPrimData, base + 6);
    vState1 = texelFetch(gsPrimData, base + 7);
    vScissorGl = uintBitsToFloat(texelFetch(gsPrimData, base + 8));

    bool useTriGeom = (vState0.y & 256u) != 0u;
    if (useTriGeom) {
        if (corner >= 3) {
            gl_Position = vec4(2.0, 2.0, 0.0, 1.0);
            return;
        }
        vec2 p0 = vPos01.xy;
        vec2 p1 = vPos01.zw;
        vec2 p2 = vPos2Z01.xy;
        vec2 a = p0 - p2;
        vec2 b = p1 - p2;
        float absDet = abs(b.y * a.x - b.x * a.y);
        float h0 = absDet / max(length(p1 - p2), 1e-4);
        float h1 = absDet / max(length(p2 - p0), 1e-4);
        float h2 = absDet / max(length(p0 - p1), 1e-4);
        float e0 = max(0.0005, 1.5 / max(h0, 1.0));
        float e1 = max(0.0005, 1.5 / max(h1, 1.0));
        float e2 = max(0.0005, 1.5 / max(h2, 1.0));
        vec2 gp;
        if (corner == 0) gp = (1.0 + e1 + e2) * p0 - e1 * p1 - e2 * p2;
        else if (corner == 1) gp = -e0 * p0 + (1.0 + e0 + e2) * p1 - e2 * p2;
        else gp = -e0 * p0 - e1 * p1 + (1.0 + e0 + e1) * p2;
        float glX = gp.x * outputGrid.y;
        float glY = outputGrid.x - gp.y * outputGrid.z;
        gl_Position = vec4((2.0 * glX / outputWidth) - 1.0, (2.0 * glY / outputGrid.x) - 1.0, 0.0, 1.0);
        return;
    }

    bool right = (corner == 1 || corner == 2 || corner == 4);
    bool top = (corner == 2 || corner == 4 || corner == 5);
    float px = right ? vScissorGl.z : vScissorGl.x;
    float py = top ? vScissorGl.w : vScissorGl.y;
    gl_Position = vec4((2.0 * px / outputWidth) - 1.0, (2.0 * py / outputGrid.x) - 1.0, 0.0, 1.0);
}
)GLSL";

    static constexpr const char* BatchFragmentShader = R"GLSL(#version 330
flat in vec4 vPos01;
flat in vec4 vPos2Z01;
flat in vec4 vZ2Coord0;
flat in vec4 vCoord12a;
flat in vec2 vCoord2bc;
flat in uvec4 vColorsFog;
flat in uvec4 vState0;
flat in uvec4 vState1;
flat in vec4 vScissorGl;

layout(location = 0, index = 0) out vec4 finalColor;
layout(location = 0, index = 1) out vec4 blendFactor;
uniform vec3 outputGrid; // Attachment height and host samples per GS pixel in X and Y.
uniform sampler2D gsTexture;
uniform sampler2D gsDestination;
uniform sampler2D gsColorSource;

int wrapTexel(int coord, int size, int mode, int region) {
    if (mode == 0) return coord & (size - 1);
    if (mode == 2) return clamp(coord, region & 1023, region >> 10);
    return clamp(coord, 0, size - 1);
}

ivec4 readTexelColorSource(ivec2 address, ivec2 size, ivec4 wrapMode, ivec4 colorSourceLayout) {
    int scale = colorSourceLayout.w;
    vec2 sampling = outputGrid.yz;
    vec2 guestPoint = (vec2(address) + 0.5) / sampling;
    ivec2 guest = ivec2(floor(guestPoint));
    ivec2 wrapped = ivec2(wrapTexel(guest.x, size.x, wrapMode.x, wrapMode.z),
                          wrapTexel(guest.y, size.y, wrapMode.y, wrapMode.w));
    int page = (colorSourceLayout.x + (wrapped.y / 32) * colorSourceLayout.y + wrapped.x / 64) & 511;
    int relative = page - colorSourceLayout.z;
    ivec2 producerSize = textureSize(gsColorSource, 0);
    int stride = producerSize.x / (64 * scale);
    int producerRows = int(round(float(producerSize.y) / sampling.y));
    if (relative >= 0 && relative < stride * (producerRows / 32)) {
        ivec2 producer = ivec2((relative % stride) * 64 + wrapped.x % 64,
                              (relative / stride) * 32 + wrapped.y % 32);
        ivec2 pixel = ivec2(floor((vec2(producer) + fract(guestPoint)) * sampling));
        int first = int(ceil(float(producer.y) * sampling.y - 0.5));
        int end = int(ceil(float(producer.y + 1) * sampling.y - 0.5));
        pixel.y = clamp(pixel.y, first, end - 1);
        pixel.y = producerSize.y - 1 - pixel.y;
        return ivec4(round(texelFetch(gsColorSource, pixel, 0) * 255.0));
    }
    return ivec4(round(texelFetch(gsTexture, wrapped, 0) * 255.0));
}

ivec4 lerpTexels(ivec4 first, ivec4 last, int weight) {
    return first + (((last - first) * weight) >> 4);
}

ivec4 sampleTexture(vec2 position, ivec2 size, bool linearFilter, ivec4 wrapMode, ivec4 colorSourceLayout) {
    if (colorSourceLayout.w == 0) {
        if (!linearFilter) {
            ivec2 g = ivec2(position);
            ivec2 wrapped = ivec2(wrapTexel(g.x, size.x, wrapMode.x, wrapMode.z),
                                  wrapTexel(g.y, size.y, wrapMode.y, wrapMode.w));
            return ivec4(round(texelFetch(gsTexture, wrapped, 0) * 255.0));
        }
        vec2 centered = position - 0.5;
        ivec2 origin = ivec2(floor(centered));
        ivec2 weight = ivec2(fract(centered) * 16.0);
        int x0 = wrapTexel(origin.x, size.x, wrapMode.x, wrapMode.z);
        int x1 = wrapTexel(origin.x + 1, size.x, wrapMode.x, wrapMode.z);
        int y0 = wrapTexel(origin.y, size.y, wrapMode.y, wrapMode.w);
        int y1 = wrapTexel(origin.y + 1, size.y, wrapMode.y, wrapMode.w);
        ivec4 c00 = ivec4(round(texelFetch(gsTexture, ivec2(x0, y0), 0) * 255.0));
        ivec4 c10 = ivec4(round(texelFetch(gsTexture, ivec2(x1, y0), 0) * 255.0));
        ivec4 c01 = ivec4(round(texelFetch(gsTexture, ivec2(x0, y1), 0) * 255.0));
        ivec4 c11 = ivec4(round(texelFetch(gsTexture, ivec2(x1, y1), 0) * 255.0));
        ivec4 top = lerpTexels(c00, c10, weight.x);
        ivec4 bottom = lerpTexels(c01, c11, weight.x);
        return lerpTexels(top, bottom, weight.y);
    }
    position *= outputGrid.yz;
    if (!linearFilter)
        return readTexelColorSource(ivec2(floor(position)), size, wrapMode, colorSourceLayout);
    vec2 centered = position - 0.5;
    ivec2 origin = ivec2(floor(centered));
    ivec2 weight = ivec2(fract(centered) * 16.0);
    ivec4 top = lerpTexels(readTexelColorSource(origin, size, wrapMode, colorSourceLayout),
                           readTexelColorSource(origin + ivec2(1, 0), size, wrapMode, colorSourceLayout), weight.x);
    ivec4 bottom = lerpTexels(readTexelColorSource(origin + ivec2(0, 1), size, wrapMode, colorSourceLayout),
                              readTexelColorSource(origin + ivec2(1, 1), size, wrapMode, colorSourceLayout), weight.x);
    return lerpTexels(top, bottom, weight.y);
}

ivec3 selectColor(int selector, ivec3 source, ivec3 destination) {
    if (selector == 0) return source;
    if (selector == 1) return destination;
    return ivec3(0);
}

bool passesAlphaTest(int alpha, int reference, int comparison) {
    switch (comparison) {
        case 0: return false;
        case 1: return true;
        case 2: return alpha < reference;
        case 3: return alpha <= reference;
        case 4: return alpha == reference;
        case 5: return alpha >= reference;
        case 6: return alpha > reference;
        case 7: return alpha != reference;
    }
    return false;
}

vec4 unpackColor(uint p) {
    return vec4(float(p & 255u), float((p >> 8) & 255u), float((p >> 16) & 255u), float(p >> 24));
}

void main() {
    if (gl_FragCoord.x < vScissorGl.x || gl_FragCoord.x > vScissorGl.z ||
        gl_FragCoord.y < vScissorGl.y || gl_FragCoord.y > vScissorGl.w) discard;

    uint modesBits = vState0.y;
    bool sprite = (modesBits & 128u) != 0u;
    vec2 point = vec2(gl_FragCoord.x, outputGrid.x - gl_FragCoord.y) / outputGrid.yz;
    vec3 weights;
    vec2 spriteUV;
    if (sprite) {
        vec2 first = vPos01.xy;
        vec2 last = vPos01.zw;
        if (any(lessThan(point, min(first, last))) || any(greaterThanEqual(point, max(first, last)))) discard;
        spriteUV = (point - first) / (last - first);
        weights = vec3(0, 0, 1);
    } else {
        vec2 a = vPos01.xy - vPos2Z01.xy;
        vec2 b = vPos01.zw - vPos2Z01.xy;
        vec2 p = point - vPos2Z01.xy;
        float denominator = b.y*a.x - b.x*a.y;
        if (abs(denominator) < 0.001) discard;
        float w0 = (b.y*p.x - b.x*p.y) / denominator;
        float w1 = (a.x*p.y - a.y*p.x) / denominator;
        weights = vec3(w0, w1, 1.0 - w0 - w1);
        if (any(lessThan(weights, vec3(-0.0001)))) discard;
    }

    vec3 depths = vec3(vPos2Z01.z, vPos2Z01.w, vZ2Coord0.x);
    float z = depths.z + dot(depths.xy - depths.zz, weights.xy);
    gl_FragDepth = (65535.0 - floor(clamp(z, 0.0, 65535.0))) / 65535.0;

    vec4 c2 = unpackColor(vColorsFog.z);
    vec4 shade = c2;
    if ((modesBits & 1u) != 0u) {
        vec4 c0 = unpackColor(vColorsFog.x);
        vec4 c1 = unpackColor(vColorsFog.y);
        shade.rgb = c0.rgb*weights.x + c1.rgb*weights.y + c2.rgb*weights.z;
        shade.a = c2.a + (c0.a - c2.a)*weights.x + (c1.a - c2.a)*weights.y;
    }
    ivec4 rgba = ivec4(clamp(shade, 0.0, 255.0));

    if ((modesBits & 2u) != 0u) {
        vec3 coord0 = vZ2Coord0.yzw;
        vec3 coord1 = vCoord12a.xyz;
        vec3 coord2 = vec3(vCoord12a.w, vCoord2bc);
        ivec2 size = textureSize(gsTexture, 0);
        bool fst = (modesBits & 4u) != 0u;
        vec3 uvq = coord0*weights.x + coord1*weights.y + coord2*weights.z;
        vec2 texelPosition = fst ? vec2(ivec2(uvq.xy) & 65535) / 16.0
            : uvq.xy * (1.0 / (abs(uvq.z) > 1e-8 ? uvq.z : 1.0)) * vec2(size);
        if (sprite) {
            vec2 first = coord0.xy;
            vec2 last = coord1.xy;
            texelPosition = fst ? mix(first, last, spriteUV) / 16.0
                : mix(first / coord0.z, last / coord1.z, spriteUV) * vec2(size);
        }
        ivec4 wrapMode = ivec4(int(vState1.x & 3u), int(vState1.y & 3u),
                               int(vState1.x >> 2), int(vState1.y >> 2));
        uint csrc = vState1.z;
        ivec4 colorSourceLayout = ivec4(int(csrc & 511u), int((csrc >> 9) & 255u),
                                        int((csrc >> 17) & 511u), int((csrc >> 26) & 7u));
        ivec4 texel = sampleTexture(texelPosition, size, (modesBits & 32u) != 0u, wrapMode, colorSourceLayout);
        bool decal = (modesBits & 8u) != 0u;
        bool useAlpha = (modesBits & 16u) != 0u;
        rgba.rgb = decal ? texel.rgb : min(ivec3(255), (texel.rgb * rgba.rgb) >> 7);
        if (useAlpha) rgba.a = decal ? texel.a : min(255, (texel.a * rgba.a) >> 7);
    }

    if ((modesBits & 64u) != 0u) {
        uint fc = vState0.x;
        ivec3 fogColor = ivec3(int(fc & 255u), int((fc >> 8) & 255u), int((fc >> 16) & 255u));
        uint ff = vColorsFog.w;
        vec3 fogFactors = vec3(float(ff & 255u), float((ff >> 8) & 255u), float((ff >> 16) & 255u));
        int fog = int(clamp(dot(weights, fogFactors), 0.0, 255.0));
        rgba.rgb = ((rgba.rgb * fog) >> 8) + ((fogColor * (255 - fog)) >> 8);
    }

    uint at = vState0.w;
    int acmp = int(at & 15u);
    int aref = int((at >> 4) & 255u);
    bool failedAlpha = (at & 4096u) != 0u;
    int destAlpha = int((at >> 13) & 3u) - 1;
    if (passesAlphaTest(rgba.a, aref, acmp) == failedAlpha) discard;

    uint bl = vState0.z;
    bool abe = (bl & 1u) != 0u;
    bool hwBlend = (bl & (1u << 19)) != 0u;
    bool pabe = (bl & (1u << 18)) != 0u;
    bool blend = abe && !hwBlend && (!pabe || (rgba.a & 128) != 0);
    ivec4 dst;
    if (blend || destAlpha >= 0)
        dst = ivec4(round(texelFetch(gsDestination, ivec2(gl_FragCoord.xy), 0) * 255.0));
    if (destAlpha >= 0 && (dst.a >> 7) != destAlpha) discard;
    if (blend) {
        int selectors = int((bl >> 1) & 255u);
        int fix = int((bl >> 9) & 255u);
        bool colclamp = (bl & (1u << 17)) != 0u;
        ivec3 a = selectColor(selectors & 3, rgba.rgb, dst.rgb);
        ivec3 b = selectColor((selectors >> 2) & 3, rgba.rgb, dst.rgb);
        int factor = (selectors >> 4) & 3;
        int c = factor == 0 ? rgba.a : (factor == 1 ? dst.a : fix);
        ivec3 d = selectColor((selectors >> 6) & 3, rgba.rgb, dst.rgb);
        ivec3 result = (((a - b) * c) >> 7) + d;
        rgba.rgb = colclamp ? clamp(result, 0, 255) : result & 255;
    }
    finalColor = vec4(rgba) / 255.0;
    if (hwBlend) {
        int factor = int((bl >> 5) & 3u);
        int c = factor == 0 ? rgba.a : int((bl >> 9) & 255u);
        blendFactor = vec4(0.0, 0.0, 0.0, float(c) / 128.0);
    } else {
        blendFactor = vec4(1.0);
    }
}
)GLSL";

    static constexpr const char* FragmentShader = R"GLSL(#version 330
out vec4 finalColor;
uniform vec2 positions[3];
uniform vec4 colors[3];
uniform vec3 coordinates[3];
uniform vec3 depths;
uniform vec3 fogFactors;
uniform ivec3 fogColor;
uniform vec3 outputGrid; // Attachment height and host samples per GS pixel in X and Y.
uniform ivec4 modes;
uniform int sprite;
uniform ivec4 wrapMode;
uniform sampler2D gsTexture;
uniform ivec4 blendState;
uniform ivec4 alphaTestState;
uniform sampler2D gsDestination;
uniform sampler2D gsColorSource;
uniform ivec4 colorSourceLayout; // TBP page, TBW, producer FBP, producer scale.
uniform int seedMode;
uniform ivec2 uploadOrigin;

int wrapTexel(int coord, int size, int mode, int region) {
    if (mode == 0) return coord & (size - 1);
    if (mode == 2) return clamp(coord, region & 1023, region >> 10);
    return clamp(coord, 0, size - 1);
}

ivec4 readTexel(ivec2 address, ivec2 size) {
    int scale = max(colorSourceLayout.w, 1);
    vec2 sampling = colorSourceLayout.w != 0 ? outputGrid.yz : vec2(1);
    vec2 guestPoint = (vec2(address) + 0.5) / sampling;
    ivec2 guest = ivec2(floor(guestPoint));
    ivec2 wrapped = ivec2(wrapTexel(guest.x, size.x, wrapMode.x, wrapMode.z),
                          wrapTexel(guest.y, size.y, wrapMode.y, wrapMode.w));
    if (colorSourceLayout.w != 0) {
        int page = (colorSourceLayout.x + (wrapped.y / 32) * colorSourceLayout.y + wrapped.x / 64) & 511;
        int relative = page - colorSourceLayout.z;
        ivec2 producerSize = textureSize(gsColorSource, 0);
        int stride = producerSize.x / (64 * scale);
        int producerRows = int(round(float(producerSize.y) / sampling.y));
        if (relative >= 0 && relative < stride * (producerRows / 32)) {
            ivec2 producer = ivec2((relative % stride) * 64 + wrapped.x % 64,
                                  (relative / stride) * 32 + wrapped.y % 32);
            ivec2 pixel = ivec2(floor((vec2(producer) + fract(guestPoint)) * sampling));
            int first = int(ceil(float(producer.y) * sampling.y - 0.5));
            int end = int(ceil(float(producer.y + 1) * sampling.y - 0.5));
            pixel.y = clamp(pixel.y, first, end - 1);
            pixel.y = producerSize.y - 1 - pixel.y;
            return ivec4(round(texelFetch(gsColorSource, pixel, 0) * 255.0));
        }
    }
    return ivec4(round(texelFetch(gsTexture, wrapped, 0) * 255.0));
}

ivec4 lerpTexels(ivec4 first, ivec4 last, int weight) {
    return first + (((last - first) * weight) >> 4);
}

ivec4 sampleTexture(vec2 position, ivec2 size) {
    if (colorSourceLayout.w != 0) position *= outputGrid.yz;
    if ((modes.w & 4) == 0)
        return readTexel(ivec2(colorSourceLayout.w != 0 ? floor(position) : position), size);
    vec2 centered = position - 0.5;
    ivec2 origin = ivec2(floor(centered));
    ivec2 weight = ivec2(fract(centered) * 16.0);
    ivec4 top = lerpTexels(readTexel(origin, size), readTexel(origin + ivec2(1, 0), size), weight.x);
    ivec4 bottom = lerpTexels(readTexel(origin + ivec2(0, 1), size), readTexel(origin + ivec2(1), size), weight.x);
    return lerpTexels(top, bottom, weight.y);
}

ivec3 selectColor(int selector, ivec3 source, ivec3 destination) {
    if (selector == 0) return source;
    if (selector == 1) return destination;
    return ivec3(0);
}

bool passesAlphaTest(int alpha, int reference, int comparison) {
    switch (comparison) {
        case 0: return false;
        case 1: return true;
        case 2: return alpha < reference;
        case 3: return alpha <= reference;
        case 4: return alpha == reference;
        case 5: return alpha >= reference;
        case 6: return alpha > reference;
        case 7: return alpha != reference;
    }
    return false;
}

void main() {
    vec2 point = vec2(gl_FragCoord.x, outputGrid.x - gl_FragCoord.y) / outputGrid.yz;
    if (seedMode != 0) {
        ivec2 texel = ivec2(point);
        if (seedMode == 3) texel -= uploadOrigin;
        finalColor = texelFetch(gsTexture, texel, 0);
        gl_FragDepth = 1.0;
        if (seedMode == 2) {
            ivec2 bytes = ivec2(round(texelFetch(gsDestination, texel, 0).rg * 255.0));
            gl_FragDepth = (65535.0 - float(bytes.x | (bytes.y << 8))) / 65535.0;
        }
        return;
    }
    vec3 weights;
    vec2 spriteUV;
    if (sprite != 0) {
        vec2 first = positions[0];
        vec2 last = positions[1];
        if (any(lessThan(point, min(first, last))) || any(greaterThanEqual(point, max(first, last)))) discard;
        spriteUV = (point - first) / (last - first);
        weights = vec3(0, 0, 1);
    } else {
        vec2 a = positions[0] - positions[2];
        vec2 b = positions[1] - positions[2];
        vec2 p = point - positions[2];
        float denominator = b.y*a.x - b.x*a.y;
        if (abs(denominator) < 0.001) discard;
        float w0 = (b.y*p.x - b.x*p.y) / denominator;
        float w1 = (a.x*p.y - a.y*p.x) / denominator;
        weights = vec3(w0, w1, 1.0 - w0 - w1);
        if (any(lessThan(weights, vec3(-0.0001)))) discard;
    }
    float z = depths.z + dot(depths.xy - depths.zz, weights.xy);
    gl_FragDepth = (65535.0 - floor(clamp(z, 0.0, 65535.0))) / 65535.0;
    vec4 shade = modes.x != 0 ? colors[0]*weights.x + colors[1]*weights.y + colors[2]*weights.z : colors[2];
    ivec4 rgba = ivec4(clamp(shade, 0.0, 255.0));
    if (modes.y != 0) {
        ivec2 size = textureSize(gsTexture, 0);
        vec3 uvq = coordinates[0]*weights.x + coordinates[1]*weights.y + coordinates[2]*weights.z;
        vec2 texelPosition = modes.z != 0 ? vec2(ivec2(uvq.xy) & 65535) / 16.0
            : uvq.xy * (1.0 / (abs(uvq.z) > 1e-8 ? uvq.z : 1.0)) * vec2(size);
        if (sprite != 0) {
            vec2 first = coordinates[0].xy;
            vec2 last = coordinates[1].xy;
            texelPosition = modes.z != 0 ? mix(first, last, spriteUV) / 16.0
                : mix(first / coordinates[0].z, last / coordinates[1].z, spriteUV) * vec2(size);
        }
        ivec4 texel = sampleTexture(texelPosition, size);
        bool decal = (modes.w & 1) != 0;
        bool useAlpha = (modes.w & 2) != 0;
        rgba.rgb = decal ? texel.rgb : min(ivec3(255), (texel.rgb * rgba.rgb) >> 7);
        if (useAlpha) rgba.a = decal ? texel.a : min(255, (texel.a * rgba.a) >> 7);
    }
    if ((modes.w & 8) != 0) {
        int fog = int(clamp(dot(weights, fogFactors), 0.0, 255.0));
        rgba.rgb = ((rgba.rgb * fog) >> 8) + ((fogColor * (255 - fog)) >> 8);
    }
    if (passesAlphaTest(rgba.a, alphaTestState.y, alphaTestState.x) == (alphaTestState.z != 0)) discard;
    bool blend = blendState.x != 0 && ((blendState.w & 2) == 0 || (rgba.a & 128) != 0);
    ivec4 dst;
    if (blend || alphaTestState.w >= 0)
        dst = ivec4(round(texelFetch(gsDestination, ivec2(gl_FragCoord.xy), 0) * 255.0));
    if (alphaTestState.w >= 0 && (dst.a >> 7) != alphaTestState.w) discard;
    if (blend) {
        int selectors = blendState.y;
        ivec3 a = selectColor(selectors & 3, rgba.rgb, dst.rgb);
        ivec3 b = selectColor((selectors >> 2) & 3, rgba.rgb, dst.rgb);
        int factor = (selectors >> 4) & 3;
        int c = factor == 0 ? rgba.a : (factor == 1 ? dst.a : blendState.z);
        ivec3 d = selectColor((selectors >> 6) & 3, rgba.rgb, dst.rgb);
        ivec3 result = (((a - b) * c) >> 7) + d;
        rgba.rgb = (blendState.w & 1) != 0 ? clamp(result, 0, 255) : result & 255;
    }
    finalColor = vec4(rgba) / 255.0;
}
)GLSL";

    Shader shader{};
    Shader batchShader{};
    GLuint batchVao{};
    GLuint batchTboBuffer{};
    GLuint batchTboTexture{};
    GLint batchOutputLocation{-1};
    GLint batchOutputWidthLocation{-1};
    TextureBarrier textureBarrier{};
    int positionsLocation{}, colorsLocation{}, textureCoordinatesLocation{}, depthsLocation{}, outputLocation{};
    int modesLocation{}, spriteLocation{}, wrapLocation{}, samplerLocation{}, blendLocation{}, alphaTestLocation{};
    int destinationLocation{}, seedModeLocation{}, uploadOriginLocation{}, colorSourceLocation{}, colorSourceLayoutLocation{};
    int fogFactorsLocation{}, fogColorLocation{};
    struct CachedGlTexture {
        std::weak_ptr<const std::vector<uint8_t>> source;
        const std::vector<uint8_t>* rawPtr = nullptr;
        Texture2D texture{};
        uint64_t lastUse{};
        GsSnapshotEncoding encoding = GsSnapshotEncoding::Rgba;
        uint8_t minAlpha = 0;
        uint8_t maxAlpha = 255;
    };
    struct SnapshotTextureInfo {
        Texture2D texture{};
        uint8_t minAlpha = 0;
        uint8_t maxAlpha = 255;
    };
    mutable std::vector<CachedGlTexture> snapshotTextureCache;
    mutable std::array<uint16_t, 512> snapshotGlHint{};
    mutable std::vector<GsOpenGlTriangle> gpuDrawsScratch;
    mutable std::vector<std::size_t> gpuOffsetsScratch;
    mutable std::vector<Texture2D> seedPool;
    mutable std::vector<Texture2D> destinationPool;
    mutable std::vector<RenderTexture2D> targetPool;
    mutable std::vector<uint32_t> primDataScratch;
    mutable std::vector<BatchCommand> batchCmdScratch;
    mutable uint64_t glCacheTick{};

    static Texture2D createRgbaTexture(int width, int height, const void* pixels) {
        rlActiveTextureSlot(0);
        GLuint id = 0;
        glGenTextures(1, &id);
        if (!id) throw std::runtime_error("Could not allocate GS OpenGL RGBA texture");
        glBindTexture(GL_TEXTURE_2D, id);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glBindTexture(GL_TEXTURE_2D, 0);
        return Texture2D{id, width, height, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    }

    static void updateRgbaTexture(const Texture2D& tex, const void* pixels) noexcept {
        rlActiveTextureSlot(0);
        glBindTexture(GL_TEXTURE_2D, tex.id);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, tex.width, tex.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    static void destroyRgbaTexture(Texture2D& tex) noexcept {
        if (tex.id) {
            glDeleteTextures(1, &tex.id);
            tex = {};
        }
    }

    static std::pair<uint8_t, uint8_t> computeAlphaRange(std::span<const uint8_t> rgba) noexcept {
        if (rgba.size() < 4) return {0, 255};
        uint8_t minA = 255, maxA = 0;
        for (std::size_t i = 3; i < rgba.size(); i += 4) {
            const uint8_t a = rgba[i];
            if (a < minA) minA = a;
            if (a > maxA) maxA = a;
            if (minA == 0 && maxA == 255) break;
        }
        return {minA, maxA};
    }

    SnapshotTextureInfo acquireSnapshotTexture(const GsTextureSnapshot& snapshot, uint64_t frameBatchTick,
                                               std::size_t& uploadedCount) const {
        const auto& state = snapshot.batch.state;
        const int width = state.textureWidth;
        const int height = state.textureHeight;
        if (!snapshot.validTexturePayload())
            throw std::invalid_argument(
                "Missing or invalid decoded GS texture snapshot: status=" + std::to_string(int(snapshot.status)) +
                " psm=" + std::to_string(state.context.tex0.psm) +
                " cpsm=" + std::to_string(state.context.tex0.cpsm) +
                " mxl=" + std::to_string((state.context.tex1 >> 2) & 7u) +
                " w=" + std::to_string(width) + " h=" + std::to_string(height) +
                " tbp0=" + std::to_string(state.context.tex0.tbp0) +
                " enc=" + std::to_string(int(snapshot.encoding)) +
                " bytes=" + std::to_string(snapshot.storedBytes().size()));
        if (!state.prim.tme) return {};

        const auto* targetPtr = snapshot.rgba.get();
        const std::size_t hintSlot = (reinterpret_cast<std::uintptr_t>(targetPtr) >> 5u) & 511u;
        const uint16_t hint = snapshotGlHint[hintSlot];
        if (hint != 0u && hint <= snapshotTextureCache.size()) {
            auto& entry = snapshotTextureCache[hint - 1u];
            if (entry.rawPtr == targetPtr && entry.encoding == snapshot.encoding &&
                entry.texture.width == width && entry.texture.height == height) {
                const auto locked = entry.source.lock();
                if (locked && locked.get() == targetPtr) {
                    entry.lastUse = ++glCacheTick;
                    return {entry.texture, entry.minAlpha, entry.maxAlpha};
                }
            }
        }
        for (std::size_t idx = 0; idx < snapshotTextureCache.size(); ++idx) {
            auto& entry = snapshotTextureCache[idx];
            if (entry.rawPtr != targetPtr || entry.encoding != snapshot.encoding ||
                entry.texture.width != width || entry.texture.height != height) continue;
            const auto locked = entry.source.lock();
            if (locked && locked.get() == targetPtr) {
                entry.lastUse = ++glCacheTick;
                snapshotGlHint[hintSlot] = static_cast<uint16_t>(idx + 1u);
                return {entry.texture, entry.minAlpha, entry.maxAlpha};
            }
        }

        std::vector<uint8_t> scratch;
        const auto pixels = snapshot.decodedPixels(scratch);
        const auto [minA, maxA] = computeAlphaRange(pixels);
        for (std::size_t idx = 0; idx < snapshotTextureCache.size(); ++idx) {
            auto& entry = snapshotTextureCache[idx];
            if (entry.lastUse < frameBatchTick && entry.source.expired() &&
                entry.texture.width == width && entry.texture.height == height) {
                updateRgbaTexture(entry.texture, pixels.data());
                entry.source = snapshot.rgba;
                entry.rawPtr = targetPtr;
                entry.encoding = snapshot.encoding;
                entry.minAlpha = minA;
                entry.maxAlpha = maxA;
                entry.lastUse = ++glCacheTick;
                snapshotGlHint[hintSlot] = static_cast<uint16_t>(idx + 1u);
                ++uploadedCount;
                return {entry.texture, minA, maxA};
            }
        }

        Texture2D tex = createRgbaTexture(width, height, pixels.data());
        ++uploadedCount;
        if (snapshotTextureCache.size() >= 256) {
            auto victim = snapshotTextureCache.end();
            for (auto it = snapshotTextureCache.begin(); it != snapshotTextureCache.end(); ++it) {
                if (it->lastUse >= frameBatchTick) continue;
                if (victim == snapshotTextureCache.end() ||
                    (it->source.expired() && !victim->source.expired()) ||
                    (it->source.expired() == victim->source.expired() && it->lastUse < victim->lastUse)) {
                    victim = it;
                }
            }
            if (victim != snapshotTextureCache.end()) {
                destroyRgbaTexture(victim->texture);
                *victim = {snapshot.rgba, targetPtr, tex, ++glCacheTick, snapshot.encoding, minA, maxA};
                snapshotGlHint[hintSlot] = static_cast<uint16_t>((victim - snapshotTextureCache.begin()) + 1u);
                return {tex, minA, maxA};
            }
        }
        snapshotTextureCache.push_back({snapshot.rgba, targetPtr, tex, ++glCacheTick, snapshot.encoding, minA, maxA});
        snapshotGlHint[hintSlot] = static_cast<uint16_t>(snapshotTextureCache.size());
        return {tex, minA, maxA};
    }

    void trimSnapshotCache() const noexcept {
        while (snapshotTextureCache.size() > 256) {
            auto victim = std::min_element(snapshotTextureCache.begin(), snapshotTextureCache.end(),
                                           [](const CachedGlTexture& a, const CachedGlTexture& b) {
                                               return a.lastUse < b.lastUse;
                                           });
            destroyRgbaTexture(victim->texture);
            snapshotTextureCache.erase(victim);
            snapshotGlHint.fill(0u);
        }
    }

    Texture2D acquireSeedTexture(int width, int height, const void* pixels) const {
        for (auto it = seedPool.begin(); it != seedPool.end(); ++it) {
            if (it->width == width && it->height == height) {
                Texture2D tex = *it;
                seedPool.erase(it);
                updateRgbaTexture(tex, pixels);
                return tex;
            }
        }
        return createRgbaTexture(width, height, pixels);
    }

    void releaseSeedTexture(Texture2D& tex) const noexcept {
        if (tex.id) {
            seedPool.push_back(tex);
            tex = {};
        }
    }

    Texture2D getDestination(int width, int height) const {
        for (const auto& tex : destinationPool) {
            if (tex.width == width && tex.height == height) return tex;
        }
        const Texture2D tex = createRgbaTexture(width, height, nullptr);
        destinationPool.push_back(tex);
        return tex;
    }

    RenderTexture2D acquireTarget(int width, int height) const {
        for (auto it = targetPool.begin(); it != targetPool.end(); ++it) {
            if (it->texture.width == width && it->texture.height == height) {
                RenderTexture2D rt = *it;
                targetPool.erase(it);
                return rt;
            }
        }
        const auto rt = LoadRenderTexture(width, height);
        if (!rt.id) throw std::runtime_error("Could not allocate GS replay surface");
        return rt;
    }

    void releaseTarget(RenderTexture2D rt) const {
        if (rt.id) targetPool.push_back(rt);
    }
};

}
