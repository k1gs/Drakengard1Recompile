# Correct PCRTC framebuffer reads in a build-local copy of the pinned backend.
file(READ "${CMAKE_SOURCE_DIR}/ps2xRuntime/src/lib/gs/gs_cpu_backend.cpp" graphics_source)
set(copy_begin "        selected = displayFrame;\n        pixels.clear();")
string(REPLACE "${copy_begin}"
    "        const uint32_t readHeight=gsScanoutReadHeight(height,request.smode2);\n${copy_begin}"
    graphics_next "${graphics_source}")
if(graphics_next STREQUAL graphics_source)
    message(FATAL_ERROR "Pinned GS scanout source contract changed")
endif()
set(graphics_source "${graphics_next}")
foreach(frame IN ITEMS "request.preferredSource" "displayFrame" "candidate")
    string(REPLACE "CopyFrameToHostRgba(${frame}, width, height,"
        "CopyFrameToHostRgba(${frame}, width, readHeight," graphics_next "${graphics_source}")
    if(graphics_next STREQUAL graphics_source)
        message(FATAL_ERROR "Pinned GS framebuffer read changed: ${frame}")
    endif()
    set(graphics_source "${graphics_next}")
endforeach()
set(copy_end "        return true;\n    };\n\n    if (valid1 && valid2)")
string(REPLACE "${copy_end}"
    "        expandGsFrameScanout(pixels,kHostFrameWidth*4u,height,request.smode2);\n${copy_end}"
    graphics_next "${graphics_source}")
if(graphics_next STREQUAL graphics_source)
    message(FATAL_ERROR "Pinned GS scanout completion changed")
endif()
set(graphics_file "${CMAKE_BINARY_DIR}/private_scanout_GsCpuBackend.cpp")
set(color_anchor "                const TextureCombineResult color = combineTexture(tex, r, g, b, a, tr, tg, tb, ta);")
string(REPLACE "${color_anchor}"
    "${color_anchor}\n                if ((x%16)==0 && (y%4)==0) observeGsColor(state,r,g,b,a,texel,color.r,color.g,color.b,color.a);"
    graphics_diagnostic "${graphics_next}")
if(graphics_diagnostic STREQUAL graphics_next)
    message(FATAL_ERROR "Pinned GS sprite color diagnostic point changed")
endif()
# Pin the complete old four-channel arithmetic before replacing its body.
string(FIND "${graphics_diagnostic}" "    const uint8_t r = lerpChannel(" bilinear_begin)
string(FIND "${graphics_diagnostic}" "\n}\n\nvoid GSCpuBackend::DrawSprite" bilinear_end)
if(bilinear_begin LESS 0 OR bilinear_end LESS bilinear_begin)
    message(FATAL_ERROR "Pinned GS bilinear function boundary changed")
endif()
math(EXPR bilinear_length "${bilinear_end} - ${bilinear_begin}")
string(SUBSTRING "${graphics_diagnostic}" ${bilinear_begin} ${bilinear_length} bilinear_channels)
string(SHA256 bilinear_hash "${bilinear_channels}")
if(NOT bilinear_hash STREQUAL "bd835128f1eb8ffbf87d5094768ff304dde8fc22da0858aec8310216ad478d55")
    message(FATAL_ERROR "Pinned GS bilinear interpolation contract changed")
endif()
string(REPLACE "${bilinear_channels}"
    "    return drakengard::filterGsBilinearRgba(c00, c10, c01, c11, fx, fy);"
    graphics_filtered "${graphics_diagnostic}")
# The observed T8/CT32/CSA0 path indexes the already loaded CLUT directly.
# Read both current halfword banks on every sample; no palette cache is added.
set(clut_lookup_anchor "            return LookupCLUT(state, static_cast<u8>(out), tex.cpsm, tex.csm, tex.csa, tex.psm);")
string(REPLACE "${clut_lookup_anchor}"
    "            if (tex.psm == GS_PSM_T8 && tex.cpsm == GS_PSM_CT32 && tex.csa == 0u) {\n                const auto index = static_cast<u8>(out);\n                return uint32_t(m_clut[index]) | (uint32_t(m_clut[index + 256u]) << 16u);\n            }\n${clut_lookup_anchor}"
    graphics_clut_fast "${graphics_filtered}")
if(graphics_clut_fast STREQUAL graphics_filtered)
    message(FATAL_ERROR "Pinned GS indexed texture sample point changed")
endif()
string(REPLACE "    DrawPrimitive(batch);"
    "    const auto metricStart = drakengard::beginGsDrawMetric();\n    drakengard::GsFragmentScope fragments(batch);\n    drakengard::caimVifTrace.draw(batch);\n    DrawPrimitive(batch);\n    fragments.complete();\n    drakengard::completeGsDrawMetric(metricStart, batch);"
    graphics_measured "${graphics_clut_fast}")
if(graphics_measured STREQUAL graphics_clut_fast)
    message(FATAL_ERROR "Pinned GS completed-draw metric point changed")
endif()
string(REPLACE "void GSCpuBackend::LoadClutUnlocked(const GSTex0Reg &tex0, const GSTexClutReg &texclut)\n{"
    "void GSCpuBackend::LoadClutUnlocked(const GSTex0Reg &tex0, const GSTexClutReg &texclut)\n{\n    drakengard::observeGsClutLoad();"
    graphics_clut_measured "${graphics_measured}")
if(graphics_clut_measured STREQUAL graphics_measured)
    message(FATAL_ERROR "Pinned GS CLUT-load metric point changed")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/pinned_patch.cmake")
# The pinned frontend constructs the concrete backend. Compile both GS units
# against its owned pool and give direct library clients the same class layout.
include("${CMAKE_CURRENT_LIST_DIR}/gs_cpu_fifo.cmake")
set(gs_backend_include "${CMAKE_BINARY_DIR}/private_gs_include")
set(gs_backend_header "${gs_backend_include}/runtime/gs/gs_cpu_backend.h")
file(READ "${CMAKE_SOURCE_DIR}/ps2xRuntime/include/runtime/gs/gs_cpu_backend.h" gs_backend_decl)
drakengard_replace_pinned(gs_backend_decl "#include <mutex>"
    "#include <mutex>\n#include \"${REPO_ROOT}/native/runner/gs_cpu_rows.h\"" "GS CPU row pool declaration")
drakengard_replace_pinned(gs_backend_decl "    size_t m_localToHostReadPos = 0;"
    "    size_t m_localToHostReadPos = 0;\n    drakengard::GsCpuRowsOwner m_cpuRows;" "GS CPU row pool owner")
drakengard_fifo_declaration(gs_backend_decl "${REPO_ROOT}/native/runner/gs_cpu_draw_fifo.h")
file(CONFIGURE OUTPUT "${gs_backend_header}" CONTENT "${gs_backend_decl}" @ONLY)
# The generated runner already searches private_headers first. Keep its unity
# compile flags stable while exposing only the GS overlay to other consumers.
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/private_headers/runtime/gs/gs_cpu_backend.h"
    CONTENT "#pragma once\n#include \"${gs_backend_header}\"\n" @ONLY)
target_include_directories(ps2_runtime BEFORE INTERFACE
    "$<BUILD_INTERFACE:$<$<NOT:$<STREQUAL:$<TARGET_PROPERTY:NAME>,ps2EntryRunner>>:${gs_backend_include}>>")
set(gs_pinned_decl "#include \"runtime/gs/gs_cpu_backend.h\"")
set(gs_owned_decl "#include \"${gs_backend_header}\"")
drakengard_replace_pinned(graphics_clut_measured "${gs_pinned_decl}" "${gs_owned_decl}" "GS CPU backend include")
string(FIND "${graphics_clut_measured}" "void GSCpuBackend::WritePixel(" fragment_begin)
string(FIND "${graphics_clut_measured}" "\nuint32_t GSCpuBackend::LookupCLUT" fragment_end)
if(fragment_begin LESS 0 OR fragment_end LESS fragment_begin)
    message(FATAL_ERROR "Pinned GS pixel observation boundary changed")
endif()
math(EXPR fragment_length "${fragment_end} - ${fragment_begin}")
string(SUBSTRING "${graphics_clut_measured}" ${fragment_begin} ${fragment_length} fragment_body)
string(SHA256 fragment_hash "${fragment_body}")
if(NOT fragment_hash STREQUAL "aa63f006cd83bab547b5cd80bfe8da09823b02df87584efdee433db251408a02")
    message(FATAL_ERROR "Pinned GS pixel body changed")
endif()
set(fragment_observed "${fragment_body}")
drakengard_replace_pinned(fragment_observed
    "    const auto &ctx = state.context;"
    "    drakengard::observeGsFragment(drakengard::GsFragmentProbe::Enter);\n    const auto &ctx = state.context;" "GS fragment stage 0")
drakengard_replace_pinned(fragment_observed
    "    if (x < ctx.scissor.x0 || x > ctx.scissor.x1 || y < ctx.scissor.y0 || y > ctx.scissor.y1)\n        return;"
    "    if (x < ctx.scissor.x0 || x > ctx.scissor.x1 || y < ctx.scissor.y0 || y > ctx.scissor.y1) {\n        drakengard::observeGsFragment(drakengard::GsFragmentProbe::ScissorReject);\n        return;\n    }" "GS fragment stage 1")
drakengard_replace_pinned(fragment_observed
    "    if (!writeMask.writesAnything())"
    "    if(drakengard::gsFragmentProbe) drakengard::gsFragmentProbe->mask(writeMask.writeRgb,writeMask.writeAlpha,writeMask.writeDepth);\n    if (!writeMask.writesAnything())" "GS fragment stage 2")
drakengard_replace_pinned(fragment_observed
    "    if (!writeMask.writesAnything())\n    {"
    "    if (!writeMask.writesAnything())\n    {\n        drakengard::observeGsFragment(drakengard::GsFragmentProbe::AlphaReject);" "GS fragment stage 3")
drakengard_replace_pinned(fragment_observed
    "    if (!passesDestinationAlphaTest(ctx.test, static_cast<uint8_t>(fpsm), rawFramebufferPixel))\n    {"
    "    if (!passesDestinationAlphaTest(ctx.test, static_cast<uint8_t>(fpsm), rawFramebufferPixel))\n    {\n        drakengard::observeGsFragment(drakengard::GsFragmentProbe::DestinationReject);" "GS fragment stage 4")
drakengard_replace_pinned(fragment_observed
    "    if (!zpass)\n    {"
    "    if(drakengard::gsFragmentProbe) drakengard::gsFragmentProbe->testDepth(static_cast<uint32_t>(z),storedZ,zpass);\n    if (!zpass)\n    {\n        drakengard::observeGsFragment(drakengard::GsFragmentProbe::DepthReject);" "GS fragment stage 5")
drakengard_replace_pinned(fragment_observed
    "        WriteVramUnlocked(fpsm, fbp, fbw, x, y, pixel);"
    "        WriteVramUnlocked(fpsm, fbp, fbw, x, y, pixel);\n        drakengard::observeGsFragment(drakengard::GsFragmentProbe::FrameWrite);" "GS fragment stage 6")
drakengard_replace_pinned(fragment_observed
    "        WriteVramUnlocked(zpsm, zbp, fbw, x, y, z);"
    "        WriteVramUnlocked(zpsm, zbp, fbw, x, y, z);\n        drakengard::observeGsFragment(drakengard::GsFragmentProbe::DepthWrite);" "GS fragment stage 7")
drakengard_replace_pinned(fragment_observed
    "    u32 rawFramebufferPixel = 0;\n    u32 fbrgba = 0;\n    if (frmw)"
    "    u32 rawFramebufferPixel = 0;\n    u32 fbrgba = 0;\n    if (destinationAlphaTestNeedsRead)" "GS lazy framebuffer read for DATE only")
drakengard_replace_pinned(fragment_observed
    "    if (writeMask.writesFramebuffer())\n    {"
    [=[    if (writeMask.writesFramebuffer())
    {
        if (frmw && !destinationAlphaTestNeedsRead)
        {
            rawFramebufferPixel = ReadVramUnlocked(fpsm, fbp, fbw, x, y);
            fbrgba = rawFramebufferPixel;
            if (bitsPerPixel(fpsm) == 16)
            {
                fbrgba = Rgba5551ToRgba8888(fbrgba);
            }
            else if (fpsm == GS_PSM_CT24)
            {
                fbrgba |= 0x80000000u;
            }
        }]=] "GS deferred framebuffer read inside frame write")
drakengard_replace_pinned(fragment_observed
    [=[                r = clampU8(((pickRGB(asel, r, dr) - pickRGB(bsel, r, dr)) * cAlpha >> 7) + pickRGB(dsel, r, dr));
                g = clampU8(((pickRGB(asel, g, dg) - pickRGB(bsel, g, dg)) * cAlpha >> 7) + pickRGB(dsel, g, dg));
                b = clampU8(((pickRGB(asel, b, db) - pickRGB(bsel, b, db)) * cAlpha >> 7) + pickRGB(dsel, b, db));]=]
    [=[                const auto packChannel = [clampColor = (state.colclamp & 1u) != 0](int value) {
                    return drakengard::packGsBlendChannel(value, clampColor);
                };
                if ((alphaReg & 0xffu) == 0x44u)
                {
                    // (Cs - Cd) * As / 128 + Cd, retaining the signed shift.
                    r = packChannel(((int(r) - dr) * a >> 7) + dr);
                    g = packChannel(((int(g) - dg) * a >> 7) + dg);
                    b = packChannel(((int(b) - db) * a >> 7) + db);
                }
                else
                {
                    r = packChannel(((pickRGB(asel, r, dr) - pickRGB(bsel, r, dr)) * cAlpha >> 7) + pickRGB(dsel, r, dr));
                    g = packChannel(((pickRGB(asel, g, dg) - pickRGB(bsel, g, dg)) * cAlpha >> 7) + pickRGB(dsel, g, dg));
                    b = packChannel(((pickRGB(asel, b, db) - pickRGB(bsel, b, db)) * cAlpha >> 7) + pickRGB(dsel, b, db));
                }]=] "GS source alpha blend fast path")
string(REPLACE "${fragment_body}" "${fragment_observed}" graphics_clut_measured "${graphics_clut_measured}")
drakengard_replace_pinned(graphics_clut_measured
    "    const auto metricStart = drakengard::beginGsDrawMetric();"
    [=[    const auto snapshotTexture = [&](bool compact = false) {
        const auto& state = batch.state;
        const auto& tex = state.context.tex0;
        if (state.prim.tme && (tex.psm == GS_PSM_CT32 || tex.psm == GS_PSM_CT24) && ((state.context.tex1 >> 2) & 7u) == 0u &&
            std::has_single_bit(state.textureWidth) && std::has_single_bit(state.textureHeight) &&
            state.textureWidth >= 8u && state.textureWidth <= 1024u &&
            state.textureHeight >= 8u && state.textureHeight <= 1024u) {
            return drakengard::snapshotGsC32Rows(batch, m_texturePageCache, m_vram);
        }
        const auto lookup = [&](uint8_t index) {
            return LookupCLUT(state, index, tex.cpsm, tex.csm, tex.csa, tex.psm);
        };
        std::optional<drakengard::GsFastClut> palette;
        const auto texels = std::size_t(state.textureWidth) * state.textureHeight;
        if ((tex.psm == GS_PSM_T8 && texels >= 512) || (tex.psm == GS_PSM_T4 && texels >= 32))
            palette = drakengard::buildGsFastClut(state, m_clut, lookup);
        const auto encoding = drakengard::gsLiveTextureEncoding(state, compact);
        if (encoding == drakengard::GsSnapshotEncoding::Palette8 && tex.psm == GS_PSM_T8 &&
            ((state.context.tex1 >> 2) & 7u) == 0u) {
            return drakengard::snapshotGsP8Compact(batch, m_texturePageCache, m_vram,
                [&](uint8_t index) { return palette ? palette->entries[index] : lookup(index); });
        }
        if (encoding == drakengard::GsSnapshotEncoding::Palette4 && tex.psm == GS_PSM_T4 &&
            ((state.context.tex1 >> 2) & 7u) == 0u) {
            return drakengard::snapshotGsP4Compact(batch, m_texturePageCache, m_vram,
                [&](uint8_t index) { return palette ? palette->entries[index] : lookup(index); });
        }
        if (tex.psm == GS_PSM_CT32 && state.prim.tme && state.textureWidth >= 8 &&
            std::has_single_bit(state.textureWidth) && std::has_single_bit(state.textureHeight) &&
            state.textureWidth <= 1024 && state.textureHeight <= 1024 && !((state.context.tex1 >> 2) & 7))
            return drakengard::snapshotGsC32Rows(batch, m_texturePageCache, m_vram);
        return drakengard::snapshotGsTexture(batch, m_texturePageCache, m_vram,
            [&](unsigned x, unsigned y, const auto& readCached, bool compareVram) -> std::pair<uint32_t, bool> {
                if (tex.psm == GS_PSM_CT32 || tex.psm == GS_PSM_CT24) {
                    const auto address = drakengard::fastAddressByteC32(tex.tbp0, tex.tbw, x, y);
                    const auto* bytes = readCached(address);
                    uint32_t value;
                    std::memcpy(&value, bytes, sizeof(value));
                    if (tex.psm == GS_PSM_CT24) {
                        return {applyTexa(state.texa, GS_PSM_CT24, value & 0x00FFFFFFu), false};
                    }
                    return {value, compareVram &&
                                   (bytes == m_vram + address || std::memcmp(bytes, m_vram + address, sizeof(value)) == 0)};
                }
                uint8_t index;
                if (tex.psm == GS_PSM_T4) {
                    uint32_t address, shift;
                    drakengard::fastAddressByteP4(tex.tbp0, tex.tbw, x, y, address, shift);
                    index = static_cast<uint8_t>((*readCached(address) >> shift) & 15u);
                } else {
                    index = *readCached(drakengard::fastAddressByteP8(tex.tbp0, tex.tbw, x, y));
                }
                if (encoding != drakengard::GsSnapshotEncoding::Rgba) return {index, false};
                return {palette ? palette->entries[index] : lookup(index), false};
            }, encoding, [&](uint8_t index) { return palette ? palette->entries[index] : lookup(index); });
    };
    drakengard::gsFrameReplayCapture.draw(this, batch, [&] {
        const bool compact = drakengard::gsFrameReplayCapture.ownsVBlank(this);
        return drakengard::gsSnapshotCache.getPayload(this, batch, [&] { return snapshotTexture(compact); }, compact);
    }, {m_vram, m_vramSize}, &m_texturePageCache);
    if (const auto* sink = drakengard::GsTextureSnapshotScope::active)
    {
        sink->submit(snapshotTexture());
    }
    const auto metricStart = drakengard::beginGsDrawMetric();]=] "GS texture snapshot before draw")
drakengard_replace_pinned(graphics_clut_measured
    "                const TextureCombineResult color = combineTexture(tex, shadeR, shadeG, shadeB, shadeA, tr, tg, tb, ta);"
    "                const TextureCombineResult color = combineTexture(tex, shadeR, shadeG, shadeB, shadeA, tr, tg, tb, ta);\n                if(drakengard::gsFragmentProbe) drakengard::gsFragmentProbe->texture(ta,color.a);" "GS triangle texture alpha observation")
drakengard_replace_pinned(graphics_clut_measured
    "    SnapshotVram(snapshot);\n    if (snapshot.empty())"
    [=[    std::optional<drakengard::GsReplayFrame> replay;
    const auto displayConfigured = [&] {
        const auto pmode = decodePmode(request.pmode);
        return (pmode.enableCrt1 && hasDisplaySetup(request.display1, decodeDisplayFrame(request.dispfb1))) ||
               (pmode.enableCrt2 && hasDisplaySetup(request.display2, decodeDisplayFrame(request.dispfb2)));
    };
    if (drakengard::gsProducerVBlankTick) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_vram && m_vramSize && !capture.active()) {
            auto& pending = drakengard::cpuScanout;
            pending.bytes.assign(m_vram, m_vram + m_vramSize);
            pending.request = request;
            pending.wide = drakengard::gsPictureAtVBlank;
            pending.backend = this;
        } else if (m_vram && m_vramSize && capture.vblankActive())
            capture.closeVBlank(this, request, {m_vram, m_vramSize}, displayConfigured(), drakengard::gsPictureAtVBlank);
        return {};
    }
    auto* completed = drakengard::gsDisplayVBlankInterval;
    if (completed) {
        replay.emplace(std::move(completed->frame));
    }
    else if (gpuPrimaryHoldOddVBlank)
    {
        // GPU-primary odd VBlank: presenter holds the last HD FBO texture;
        // skip the 4 MB VRAM copy and CPU scanout.
    }
    else if (capture.active() && !capture.vblankActive())
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        snapshot.clear();
        if (m_vram && m_vramSize)
        {
            snapshot.assign(m_vram, m_vram + m_vramSize);
            replay = capture.boundary(this, request.vsyncTick, snapshot, displayConfigured());
        }
    }
    else if (drakengard::consumeCpuScanout) {
        snapshot.swap(drakengard::cpuScanout.bytes);
        drakengard::cpuScanout.backend = nullptr;
    } else
        SnapshotVram(snapshot);
    // The backing and its layout have both been copied. Decode outside the
    // frontend lock so the next guest frame can already submit.
    drakengard::unlockGsPictureSnapshot();
    if (!gpuPrimaryHoldOddVBlank && (completed ? !completed->finalVram : snapshot.empty()))]=] "GS frame replay VRAM boundary")
drakengard_replace_pinned(graphics_clut_measured
    "    snapshotBackend.Initialize(snapshot.data(), static_cast<uint32_t>(snapshot.size()));"
    [=[    thread_local std::shared_ptr<const drakengard::GsVBlankVram> boundImage;
    if (completed) {
        completed->finalVram->bindForScanout(snapshotBackend);
        boundImage = completed->finalVram;
    } else if (!gpuPrimaryHoldOddVBlank) {
        snapshotBackend.Initialize(snapshot.data(), static_cast<uint32_t>(snapshot.size()));
        boundImage.reset();
    }]=]
    "GS CPU scanout reads completed VBlank storage")
drakengard_replace_pinned(graphics_clut_measured
    "    return snapshotBackend.PresentFromLocalMemory(request);"
    [=[    if (!replay) return snapshotBackend.PresentFromLocalMemory(request);
    const struct ScanoutScope {
        ~ScanoutScope() { drakengard::gsReplayScanout = nullptr; }
    } scanoutScope;
    drakengard::gsReplayScanout = &replay->scanout;
    auto result = snapshotBackend.PresentFromLocalMemory(request);
    if (result && replay->pairCpuPixels) {
        replay->cpuPixels = result.pixels;
        replay->cpuWidth = result.width;
        replay->cpuHeight = result.height;
        replay->cpuStride = kHostFrameWidth;
    }
    if (completed)
        capture.publishVBlankScanout(completed->session, std::move(*replay));
    else
        capture.publish(std::move(*replay));
    return result;]=] "GS frame replay scanout boundary")
# DISPFB is the display source even during a fade. A draw context may
# contain an unrelated offscreen pass, including the next scene's sky.
drakengard_replace_pinned(graphics_clut_measured
    [=[        if (!usedPreferred && displayFrame.fbp == 0u && countNonBlackPixels(pixels, width, height) == 0u)
        {
            for (const GSFrameReg &candidate : request.contextFrames)
            {
                if (candidate.fbp == selected.fbp && candidate.fbw == selected.fbw && candidate.psm == selected.psm)
                    continue;
                std::vector<uint8_t> candidatePixels;
                if (!CopyFrameToHostRgba(candidate, width, readHeight, candidatePixels, preserveAlpha, true, true, 0u, 0u))
                    continue;
                if (countNonBlackPixels(candidatePixels, width, height) == 0u)
                    continue;
                selected = candidate;
                pixels.swap(candidatePixels);
                break;
            }
        }]=]
    [=[        if (auto* trace = drakengard::gsSelectingPicture)
            trace->blackDisplay = countNonBlackPixels(pixels, width, readHeight) == 0u;]=]
    "honour black scanout without substituting draw targets")
drakengard_replace_pinned(graphics_clut_measured
    "            result.sourceFbp = selected1.fbp;\n            return result;"
    [=[            result.sourceFbp = selected1.fbp;
            if (auto* trace = drakengard::gsSelectingPicture) {
                trace->path = "composite"; trace->display = displayFrame1; trace->selected = selected1;
                trace->x = origin1.x; trace->y = origin1.y; trace->width = result.width; trace->height = result.height;
                trace->readRows = gsScanoutReadHeight(result.height, request.smode2);
            }
            if (auto* scanout = drakengard::gsReplayScanout)
                scanout->kind = drakengard::GsReplayScanout::Kind::Composite;
            return result;]=]
    "GS composite scanout selection")
drakengard_replace_pinned(graphics_clut_measured
    "            if (fieldMode)\n                applyFieldPresentation(result.pixels, result.width, result.height, oddField);"
    "            if (fieldMode)\n                applyFieldPresentation(result.pixels, result.width, result.height, false);"
    "GS composite progressive field alignment")
drakengard_replace_pinned(graphics_clut_measured
    [=[    GSFrameReg selected = displayFrame;
    if (!copySource(displayFrame, origin, result.width, result.height, true, false, selected, result.pixels, result.usedPreferred))
        return {};
    if (fieldMode)
        applyFieldPresentation(result.pixels, result.width, result.height, oddField);
    normalizePresentationAlpha(result.pixels, result.width, result.height);
    result.displayFbp = displayFrame.fbp;
    result.sourceFbp = selected.fbp;]=]
    [=[    GSFrameReg selected = displayFrame;
    const bool skipCpuScanout =
        (drakengard::gsReplayScanout != nullptr ||
         (drakengard::gsPictureSourceWide && drakengard::gsFrameReplayCapture.vblankActive())) &&
        !request.hasPreferredSource &&
        drakengard::gsGpuPrimaryRequested() &&
        drakengard::gsGpuPrimaryArmed.load(std::memory_order_acquire);
    if (skipCpuScanout) {
        result.pixels.assign(4u, 0u);
        result.displayFbp = displayFrame.fbp;
        result.sourceFbp = selected.fbp;
        result.usedPreferred = false;
    } else {
        if (!copySource(displayFrame, origin, result.width, result.height, true, false, selected, result.pixels, result.usedPreferred))
            return {};
        if (fieldMode)
            applyFieldPresentation(result.pixels, result.width, result.height, false);
        normalizePresentationAlpha(result.pixels, result.width, result.height);
        result.displayFbp = displayFrame.fbp;
        result.sourceFbp = selected.fbp;
    }]=]
    "GPU-primary CPU scanout skip")
drakengard_replace_pinned(graphics_clut_measured
    "        result.sourceFbp = selected.fbp;\n    }\n    return result;"
    [=[        result.sourceFbp = selected.fbp;
    }
    if (auto* trace = drakengard::gsSelectingPicture) {
        const bool alternate = selected.fbp != displayFrame.fbp || selected.fbw != displayFrame.fbw || selected.psm != displayFrame.psm;
        trace->path = result.usedPreferred ? "preferred" : alternate ? "black-alternate" : "display";
        trace->display = displayFrame; trace->selected = selected; trace->usedPreferred = result.usedPreferred;
        trace->x = origin.x; trace->y = origin.y; trace->width = result.width; trace->height = result.height;
        trace->readRows = gsScanoutReadHeight(result.height, request.smode2);
    }
    if (drakengard::gsPictureSourceWide && !result.usedPreferred && displayFrame.fbp == 0 && selected.fbp == 0 &&
        displayFrame.fbw == 10 && selected.fbw == 10 && displayFrame.psm == GS_PSM_CT32 && selected.psm == GS_PSM_CT32 &&
        !origin.x && !origin.y && result.width == 640 && gsScanoutReadHeight(result.height, request.smode2) == 256)
        drakengard::gsLatchedPictureAspect = drakengard::GamePictureAspect::Wide16x9;
    if (auto* scanout = drakengard::gsReplayScanout)
    {
        using Kind = drakengard::GsReplayScanout::Kind;
        const bool alternate = selected.fbp != displayFrame.fbp || selected.fbw != displayFrame.fbw ||
                               selected.psm != displayFrame.psm;
        const auto kind = result.usedPreferred ? Kind::PreferredTexture : alternate ? Kind::AlternateFrame : Kind::Direct;
        *scanout = {kind, selected, kind == Kind::Direct ? origin.x : 0u, kind == Kind::Direct ? origin.y : 0u,
                    result.width, gsScanoutReadHeight(result.height, request.smode2), result.height, request.smode2};
    }
    return result;]=] "GS single-source scanout selection")
foreach(replay_write IN ITEMS
    "    m_vram = vram;"
    "    ResetUnlocked();\n}\n\nvoid GSCpuBackend::ResetUnlocked()"
    "    WriteVramUnlocked(psm, base, bw, x, y, value);"
    "    const uint32_t x0 = context.scissor.x0;")
    drakengard_replace_pinned(graphics_clut_measured "${replay_write}"
        "    drakengard::gsFrameReplayCapture.vramWrite(this);\n${replay_write}" "GS frame replay external VRAM write")
endforeach()
drakengard_replace_pinned(graphics_clut_measured
    "    const uint32_t rrw = m_transfer.trxreg.rrw;\n    const uint32_t dsax = m_transfer.trxpos.dsax;\n    uint32_t offset = 0u;"
    "    drakengard::gsFrameReplayCapture.imageUpload(this, m_transfer, m_transferState.copiedPixels, {data, sizeBytes});\n    const uint32_t rrw = m_transfer.trxreg.rrw;\n    const uint32_t dsax = m_transfer.trxpos.dsax;\n    uint32_t offset = 0u;" "GS replay host image upload")
drakengard_replace_pinned(graphics_clut_measured
    "    if (command.direction == 2u)\n        PerformLocalToLocalTransfer();"
    "    if (command.direction == 2u)\n    {\n        drakengard::gsFrameReplayCapture.vramWrite(this);\n        PerformLocalToLocalTransfer();\n    }"
    "GS frame replay local transfer")
drakengard_replace_pinned(graphics_clut_measured
    "    m_texturePageCache.Invalidate();\n    m_transfer = {};"
    "    m_texturePageCache.Invalidate();\n    drakengard::gsSnapshotCache.onReset(this);\n    m_transfer = {};"
    "GS snapshot cache reset hook")
drakengard_replace_pinned(graphics_clut_measured
    "    LoadClutUnlocked(tex0, texclut);"
    "    LoadClutUnlocked(tex0, texclut);\n    drakengard::gsSnapshotCache.onClutLoad(this, m_clut);"
    "GS snapshot cache CLUT hook")
drakengard_replace_pinned(graphics_clut_measured
    "void GSCpuBackend::TextureFlush()\n{\n    std::lock_guard<std::mutex> lock(m_mutex);\n    m_texturePageCache.Invalidate();\n}"
    "void GSCpuBackend::TextureFlush()\n{\n    std::lock_guard<std::mutex> lock(m_mutex);\n    m_texturePageCache.Invalidate();\n    drakengard::gsSnapshotCache.onTextureFlush(this);\n}"
    "GS snapshot cache flush hook")
drakengard_replace_pinned(graphics_clut_measured
    "    DrawPrimitive(batch);\n    fragments.complete();"
    [=[    auto& capture = drakengard::gsFrameReplayCapture;
    if (!drakengard::gsShouldSkipCpuDraw(capture.ownsVBlank(this)) || batch.state.context.frame.fbw < 8u) {
        using CaptureClock = drakengard::GsFrameReplayCapture::Clock;
        const bool activeCapture = capture.active();
        thread_local uint32_t cpuDrawSampleCounter = 0;
        const bool sampleDraw = activeCapture && ((cpuDrawSampleCounter++ & 15u) == 0u);
        const auto drawStart = sampleDraw ? CaptureClock::now() : CaptureClock::time_point{};
        DrawPrimitive(batch);
        if (activeCapture)
            capture.recordCpuDraw(this, drawStart, sampleDraw ? CaptureClock::now() : CaptureClock::time_point{},
                                  sampleDraw ? 16u : 0u, &batch);
        drakengard::gsSnapshotCache.onDrawComplete(this, batch);
    }
    fragments.complete();]=]
    "GS snapshot cache draw completion hook")
drakengard_replace_pinned(graphics_clut_measured
    "uint32_t GSCpuBackend::ReadVramUnlocked(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const\n{\n    if (!m_vram)\n        return 0u;\n    return m_readVramFuncs[psm & 0x3Fu](m_vram, base, bw, x, y);\n}"
    "uint32_t GSCpuBackend::ReadVramUnlocked(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const\n{\n    if (!m_vram)\n        return 0u;\n    if (const auto fast = drakengard::fastReadFrameOrDepth(m_vram, psm, base, bw, x, y)) return *fast;\n    return m_readVramFuncs[psm & 0x3Fu](m_vram, base, bw, x, y);\n}"
    "GS fast frame and depth read")
drakengard_replace_pinned(graphics_clut_measured
    "void GSCpuBackend::WriteVramUnlocked(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)\n{\n    if (!m_vram)\n        return;\n    m_writeVramFuncs[psm & 0x3Fu](m_vram, base, bw, x, y, value);\n}"
    "void GSCpuBackend::WriteVramUnlocked(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)\n{\n    if (!m_vram)\n        return;\n    if (drakengard::fastWriteFrameOrDepth(m_vram, psm, base, bw, x, y, value)) return;\n    m_writeVramFuncs[psm & 0x3Fu](m_vram, base, bw, x, y, value);\n}"
    "GS fast frame and depth write")
drakengard_replace_pinned(graphics_clut_measured
    "    return GSMem::ReadTexture(m_texturePageCache, m_vram, psm, base, bw, x, y);"
    "    if (const auto fast = drakengard::fastReadTexture(m_texturePageCache, m_vram, psm, base, bw, x, y)) return *fast;\n    return GSMem::ReadTexture(m_texturePageCache, m_vram, psm, base, bw, x, y);"
    "GS fast texture read")
drakengard_replace_pinned(graphics_clut_measured
    "    minX = clampInt(minX, ctx.scissor.x0, ctx.scissor.x1);"
    "    if (maxX + 1 < static_cast<int>(ctx.scissor.x0) || minX - 1 > static_cast<int>(ctx.scissor.x1) ||\n        maxY + 1 < static_cast<int>(ctx.scissor.y0) || minY - 1 > static_cast<int>(ctx.scissor.y1))\n        return;\n\n    minX = clampInt(minX, ctx.scissor.x0, ctx.scissor.x1);"
    "GS triangle early scissor cull")
drakengard_replace_pinned(graphics_clut_measured
    "    for (int y = minY; y <= maxY; ++y)\n    {\n        float py = static_cast<float>(y) + 0.5f;"
    "    const auto fastClut = drakengard::buildGsFastClut(state, m_clut, [&](uint8_t idx) {\n        return LookupCLUT(state, idx, ctx.tex0.cpsm, ctx.tex0.csm, ctx.tex0.csa, ctx.tex0.psm);\n    });\n    for (int y = minY; y <= maxY; ++y)\n    {\n        float py = static_cast<float>(y) + 0.5f;"
    "GS triangle predecoded CLUT")
drakengard_replace_pinned(graphics_clut_measured
    "                uint32_t texel = SampleTexture(state, is, it, iq, iu, iv);"
    "                uint32_t texel = fastClut.valid ? drakengard::sampleIndexedFast(rowCache, m_vram, state, fastClut, is, it, iq, iu, iv) : SampleTexture(state, is, it, iq, iu, iv);\n                lastSampledY = y;"
    "GS triangle fast indexed sample")
drakengard_replace_pinned(graphics_clut_measured
    "            double z = v0.z * w0 + v1.z * w1 + v2.z * w2;\n\n"
    ""
    "GS triangle depth interpolation moved to general output")
drakengard_replace_pinned(graphics_clut_measured
    "    constexpr float kEdgeEpsilon = 1.0e-4f;"
    [=[    constexpr float kEdgeEpsilon = 1.0e-4f;
    const bool clampColor = (state.colclamp & 1u) != 0;
    // NEVER with FB_ONLY updates RGBA for every alpha. ALWAYS passes Z without reading it.
    const bool untexturedFbOnly = !state.prim.tme && ctx.test == 0x31001u;
    const bool simpleBlend = ctx.frame.psm == GS_PSM_CT32 && ctx.frame.fbmsk == 0 &&
                             ((ctx.zbuf.zmask && ctx.test == (3u << 16)) || untexturedFbOnly) &&
                             (ctx.fba & 1u) == 0 && state.prim.abe &&
                             (ctx.alpha & 0xffu) == 0x44u && !state.pabe && !state.prim.fge &&
                             !drakengard::gsFragmentProbe && ctx.scissor.x0 <= ctx.scissor.x1 &&
                             ctx.scissor.y0 <= ctx.scissor.y1;
    const auto blendBase = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
    const auto blendWidth = std::max<uint32_t>(ctx.frame.fbw, 1u);]=]
    "GS triangle framebuffer blend eligibility")
drakengard_replace_pinned(graphics_clut_measured
    [=[            const uint8_t fog = clampU8(static_cast<int>(v0.fog * w0 + v1.fog * w1 + v2.fog * w2));
            WritePixel(state, x, y, static_cast<u32>(z + 0.5), r, g, b, a, fog);]=]
    [=[            if (simpleBlend) {
                const auto address = drakengard::fastAddressByteC32(blendBase, blendWidth, x, y);
                drakengard::blendGsCt32SourceAlpha(m_vram + address, r, g, b, a, clampColor);
            } else {
                const double z = v0.z * w0 + v1.z * w1 + v2.z * w2;
                const uint8_t fog = clampU8(static_cast<int>(v0.fog * w0 + v1.fog * w1 + v2.fog * w2));
                WritePixel(state, x, y, static_cast<u32>(z + 0.5), r, g, b, a, fog);
            }]=]
    "GS triangle CT32 source alpha output")
drakengard_replace_pinned(graphics_clut_measured
    "    const auto blendBase = GSInternal::framePageBaseToBlock(ctx.frame.fbp);"
    [=[    std::optional<drakengard::GsCt32FogDepth> fogDepth;
    if (!drakengard::gsFragmentProbe && ((maxX - minX >= 15 && maxY - minY >= 7) || ctx.frame.fbw < 8u) &&
        drakengard::GsCt32FogDepth::supports(state)) {
        fogDepth.emplace(state, [&](uint8_t alpha) { return classifyAlphaTest(ctx.test, alpha, ctx.frame.psm); });
    }
    const auto blendBase = GSInternal::framePageBaseToBlock(ctx.frame.fbp);]=]
    "GS CT32 fog and depth eligibility")
drakengard_replace_pinned(graphics_clut_measured
    "                WritePixel(state, x, y, static_cast<u32>(z + 0.5), r, g, b, a, fog);"
    [=[                if (fogDepth)
                    fogDepth->write(m_vram, x, y, static_cast<u32>(z + 0.5), r, g, b, a, fog);
                else
                    WritePixel(state, x, y, static_cast<u32>(z + 0.5), r, g, b, a, fog);]=]
    "GS CT32 fog and depth output")
set(graphics_clut_measured "#include \"gs_ct32_fog_depth.h\"\n#include \"gs_p4_fog_rows.h\"\n${graphics_clut_measured}")
drakengard_replace_pinned(graphics_clut_measured
    "    for (int y = minY; y <= maxY; ++y)\n    {\n        float py = static_cast<float>(y) + 0.5f;\n        for (int x = minX; x <= maxX; ++x)"
    [=[#if defined(DRAKENGARD_GS_BILINEAR_SSE2)
    std::optional<drakengard::GsGouraudUvTriangle> gouraudUv;
    if (simpleBlend && fastClut.valid && maxX - minX >= 15 && maxY - minY >= 7 &&
        drakengard::GsGouraudUvTriangle::supports(batch)) {
        gouraudUv.emplace(batch, fx0, fy0, fx1, fy1, fx2, fy2, winding, invAbsDenom);
        static std::atomic_flag reported{};
        if (!reported.test(std::memory_order_relaxed) && drakengard::gsFrameReplayCapture.active() &&
            !reported.test_and_set(std::memory_order_relaxed))
            std::cerr << "[gs-cpu] SSE2 Gouraud UV triangle rows active during frame capture\n";
    }
#endif
    const auto drawRows = [&](int firstY, int endY, auto& rowCache)
    {
#if defined(DRAKENGARD_GS_BILINEAR_SSE2)
    if (gouraudUv) {
        drakengard::GsGouraudUvP8Sampler sampler(rowCache, m_vram, state, fastClut);
        return gouraudUv->drawRows(minX, maxX, firstY, endY, kEdgeEpsilon,
            [&](int x, int y, uint16_t u, uint16_t v, uint8_t shade) {
                const uint32_t texel = sampler.sample(u, v);
                const uint32_t color = drakengard::GsGouraudUvTriangle::modulate(texel, shade);
                const auto address = drakengard::fastAddressByteC32(blendBase, blendWidth, x, y);
                drakengard::blendGsCt32SourceAlpha(m_vram + address, uint8_t(color), uint8_t(color >> 8),
                                                    uint8_t(color >> 16), uint8_t(color >> 24), clampColor);
            });
    }
#endif
    int lastSampledY = -1;
    const drakengard::GsTriangleSpanClipper spanClipper(fx0, fy0, fx1, fy1, fx2, fy2, winding, invAbsDenom);
    const double spanMinDx = static_cast<double>(minX) + 0.5 - spanClipper.origXd;
    const double spanMaxDx = static_cast<double>(maxX) + 0.5 - spanClipper.origXd;
    const double spanMaxAbsDx = std::max(std::abs(spanMinDx), std::abs(spanMaxDx));
    const bool useSpanClip = (maxX - minX) >= 8;
    for (int y = firstY; y < endY; ++y)
    {
        int rowMinX = minX;
        int rowMaxX = maxX;
        if (useSpanClip && !spanClipper.clipRow(y, minX, maxX, spanMinDx, spanMaxDx, spanMaxAbsDx,
                                                static_cast<double>(kEdgeEpsilon), rowMinX, rowMaxX))
            continue;
        float py = static_cast<float>(y) + 0.5f;
        for (int x = rowMinX; x <= rowMaxX; ++x)]=]
    "GS triangle row range")
drakengard_replace_pinned(graphics_clut_measured
    "        }\n    }\n}\n\nvoid GSCpuBackend::DrawLine("
    [=[        }
    }
    return lastSampledY;
    };

    static const bool serialRequested = std::getenv("DRAKENGARD_SERIAL_CPU_GS") != nullptr;
    const auto rowCount = maxY - minY + 1;
    const auto columnCount = maxX - minX + 1;
    const auto& tex = ctx.tex0;
    const auto endPage = uint64_t(ctx.frame.fbp) + uint64_t(maxY / 32) * blendWidth + uint32_t(maxX) / 64;
    if (!serialRequested && fastClut.valid && ctx.frame.psm == GS_PSM_CT32 && !drakengard::gsFragmentProbe &&
        (ctx.clamp & 0xau) == 0 && std::has_single_bit(state.textureWidth) &&
        std::has_single_bit(state.textureHeight) && minX >= 0 && minY >= 0 &&
        ctx.scissor.x0 <= ctx.scissor.x1 && ctx.scissor.y0 <= ctx.scissor.y1 &&
        rowCount >= 24 && columnCount >= 1 && rowCount * columnCount >= 8192 &&
        uint32_t(maxX) < blendWidth * 64 && endPage < drakengard::kGsFastPageCount) {
        bool independentDepth = false;
        if (!ctx.zbuf.zmask && (ctx.zbuf.psm == GS_PSM_Z16 || ctx.zbuf.psm == GS_PSM_Z16S)) {
            const auto colorFirst = uint64_t(ctx.frame.fbp) + uint64_t(minY / 32) * blendWidth + uint32_t(minX) / 64;
            const auto depthFirst = uint64_t(ctx.zbuf.zbp) + uint64_t(minY / 64) * blendWidth + uint32_t(minX) / 64;
            const auto depthLast = uint64_t(ctx.zbuf.zbp) + uint64_t(maxY / 64) * blendWidth + uint32_t(maxX) / 64;
            independentDepth = depthLast < drakengard::kGsFastPageCount &&
                               (depthLast < colorFirst || endPage < depthFirst);
        }
        const auto coordinatesSafe = [&] {
            if (state.prim.fst) return true;
            const float qMin = std::min({v0.q, v1.q, v2.q});
            const float qMax = std::max({v0.q, v1.q, v2.q});
            const auto bounded = [qMin](const GSVertex& vertex) {
                return std::isfinite(vertex.q) && std::abs(vertex.s) < 4096.0f * qMin &&
                       std::abs(vertex.t) < 4096.0f * qMin;
            };
            // Leave near-zero and large ratio STQ inputs to the serial path.
            return qMin > 1.0e-6f && qMax <= 64.0f && qMax < qMin * 128.0f &&
                   bounded(v0) && bounded(v1) && bounded(v2);
        };
        const auto reads = drakengard::computeGsTexturePages(tex.psm, tex.tbp0, tex.tbw,
                                                           state.textureWidth, state.textureHeight);
        const auto writes = drakengard::computeGsDrawWrittenPages(batch);
        auto* workers = (simpleBlend || independentDepth) && coordinatesSafe() && !reads.intersects(writes) &&
                           (drakengard::gsSnapshotCache.allTexturePagesFlushed(this, reads) ||
                            (fogDepth && drakengard::gsP4FogPagesMatch(state, m_texturePageCache, m_vram)))
                            ? m_cpuRows.available() : nullptr;
        if (workers) {
            // Each row writes distinct color/depth words and all source pages stay
            // immutable. Only the last sampled page needs to be retained by the GS cache.
            const auto laneCount = workers->lanes();
            std::array<drakengard::GsFlushedTextureReader, drakengard::GsCpuRows::MaxLanes> laneReaders;
            std::array<int, drakengard::GsCpuRows::MaxLanes> lastRows;
#if defined(DRAKENGARD_GS_BILINEAR_SSE2)
            const auto fpEnvironment = _mm_getcsr();
#endif
            workers->run([&](unsigned lane) noexcept {
#if defined(DRAKENGARD_GS_BILINEAR_SSE2)
                const auto oldEnvironment = _mm_getcsr();
                _mm_setcsr(fpEnvironment);
#endif
                constexpr int blockHeight = 8; // One CT32 swizzle block, without shared writes.
                int last = -1;
                for (int band = minY / blockHeight + int(lane); band <= maxY / blockHeight;
                     band += int(laneCount)) {
                    const auto first = std::max(minY, band * blockHeight);
                    const auto end = std::min(maxY + 1, (band + 1) * blockHeight);
                    last = std::max(last, drawRows(first, end, laneReaders[lane]));
                }
                lastRows[lane] = last;
#if defined(DRAKENGARD_GS_BILINEAR_SSE2)
                _mm_setcsr(oldEnvironment);
#endif
            });
            const auto last = std::max_element(lastRows.begin(), lastRows.begin() + laneCount);
            if (*last >= 0) m_texturePageCache.Resolve(m_vram, laneReaders[std::size_t(last - lastRows.begin())].lastAddress);
            thread_local bool reportedColor = false;
            thread_local bool reportedDepth = false;
            auto& reported = independentDepth ? reportedDepth : reportedColor;
            if (!reported) {
                reported = true;
                std::cerr << "[gs-cpu] parallel CT32 triangle rows active, lanes=" << laneCount
                          << " depth=" << independentDepth << '\n';
            }
            return;
        }
    }
    drawRows(minY, maxY + 1, m_texturePageCache);
}

void GSCpuBackend::DrawLine(]=]
    "GS triangle synchronous row workers")
drakengard_replace_pinned(graphics_clut_measured
    "        for (int y = drawY0; y <= drawY1; ++y)\n        {\n            float ty = (static_cast<float>(y - unclippedY0) + 0.5f) / spriteH;"
    "        const auto fastClut = drakengard::buildGsFastClut(state, m_clut, [&](uint8_t idx) {\n            return LookupCLUT(state, idx, tex.cpsm, tex.csm, tex.csa, tex.psm);\n        });\n        for (int y = drawY0; y <= drawY1; ++y)\n        {\n            float ty = (static_cast<float>(y - unclippedY0) + 0.5f) / spriteH;"
    "GS sprite predecoded CLUT")
drakengard_replace_pinned(graphics_clut_measured
    "                    texel = SampleTexture(state, 0.0f, 0.0f, 1.0f, sampleU, sampleV);"
    "                    texel = fastClut.valid ? drakengard::sampleIndexedFast(m_texturePageCache, m_vram, state, fastClut, 0.0f, 0.0f, 1.0f, sampleU, sampleV) : SampleTexture(state, 0.0f, 0.0f, 1.0f, sampleU, sampleV);"
    "GS sprite fast indexed sample fst")
drakengard_replace_pinned(graphics_clut_measured
    "                    texel = SampleTexture(state, texUf / static_cast<float>(texW), texVf / static_cast<float>(texH), 1.0f, 0u, 0u);"
    "                    texel = fastClut.valid ? drakengard::sampleIndexedFast(m_texturePageCache, m_vram, state, fastClut, texUf / static_cast<float>(texW), texVf / static_cast<float>(texH), 1.0f, 0u, 0u) : SampleTexture(state, texUf / static_cast<float>(texW), texVf / static_cast<float>(texH), 1.0f, 0u, 0u);"
    "GS sprite fast indexed sample stq")
drakengard_replace_pinned(graphics_clut_measured
    "        float u0f, v0f, u1f, v1f;"
    [=[        if (!drakengard::gsFragmentProbe && (drakengard::drawGsCt32DecalSprite(batch,
                {unclippedX0, spanX, drawX0, drawX1}, {unclippedY0, spanY, drawY0, drawY1},
                m_vram, m_texturePageCache) || drakengard::drawGsCt32GeneralSprite(batch,
                {unclippedX0, spanX, drawX0, drawX1}, {unclippedY0, spanY, drawY0, drawY1},
                m_vram, m_texturePageCache))) return;

        float u0f, v0f, u1f, v1f;]=]
    "GS CT32 sprite with exact horizontal texel centers")
set(graphics_clut_measured "#include \"gs_ct32_decal_sprite.h\"\n${graphics_clut_measured}")
set(graphics_clut_measured "#include \"gs_ct32_z16s_clear.h\"\n${graphics_clut_measured}")
drakengard_replace_pinned(graphics_clut_measured
    [=[    else
    {
        for (int y = drawY0; y <= drawY1; ++y)
            for (int x = drawX0; x <= drawX1; ++x)
                WritePixel(state, x, y, z1, r, g, b, a, v1.fog);]=]
    [=[    else
    {
        if (!drakengard::gsFragmentProbe && drakengard::drawGsCt32Z16sClear(batch, drawX0, drawY0,
                drawX1, drawY1, pack32(r, g, b, a), z1, m_vram)) return;
        for (int y = drawY0; y <= drawY1; ++y)
            for (int x = drawX0; x <= drawX1; ++x)
                WritePixel(state, x, y, z1, r, g, b, a, v1.fog);]=]
    "GS untextured CT32 and Z16S full-stride sprite clear")
include("${CMAKE_CURRENT_LIST_DIR}/gs_p8_sprite.cmake")
drakengard_prepare_p8_sprites(graphics_clut_measured)
drakengard_fifo_backend(graphics_clut_measured)
drakengard_replace_pinned(graphics_clut_measured
    [=[    if (CanQueueCpuCommand() && m_drawFifo.submitBatch(this,ExecuteCpuCommand,batch)) return;]=]
    [=[    if (CanQueueCpuCommand()) {
        thread_local bool hooksInstalled = false;
        if (!hooksInstalled) {
            hooksInstalled = true;
            if (!drakengard::gsCpuFifoBatchHooks.enter.load(std::memory_order_acquire)) {
                drakengard::gsCpuFifoBatchHooks.leave.store([](void*) {
                    drakengard::gsSnapshotCache.unlockBatch();
                }, std::memory_order_release);
                drakengard::gsCpuFifoBatchHooks.enter.store([](void*) {
                    drakengard::gsSnapshotCache.lockBatch();
                }, std::memory_order_release);
            }
        }
        if (m_drawFifo.submitBatch(this,ExecuteCpuCommand,batch)) return;
    }]=]
    "batch the snapshot cache lock")
drakengard_replace_pinned(graphics_clut_measured
    [=[    const uint32_t bytesPerPixel = (frame.psm == GS_PSM_CT16 || frame.psm == GS_PSM_CT16S) ? 2u : 4u;
    const uint32_t stride = fbw * 64u * bytesPerPixel;

    for (uint32_t y = 0; y < height; ++y)
    {]=]
    [=[    const uint32_t bytesPerPixel = (frame.psm == GS_PSM_CT16 || frame.psm == GS_PSM_CT16S) ? 2u : 4u;
    const uint32_t stride = fbw * 64u * bytesPerPixel;

    if (useLocalMemoryLayout && (frame.psm == GS_PSM_CT32 || frame.psm == GS_PSM_CT24) &&
        (sourceOriginX & 7u) == 0u && (sourceOriginY & 7u) == 0u &&
        (width & 7u) == 0u && (height & 7u) == 0u && (basePtr & 31u) == 0u)
    {
        constexpr uint32_t kRowByteOffsets[8] = {0u, 8u, 64u, 72u, 128u, 136u, 192u, 200u};
        const uint32_t basePage = basePtr >> 5u;
        const uint32_t vramMask = static_cast<uint32_t>(GSMem::MEMORY_SIZE - 4u);
        const size_t dstRowBytes = size_t(kHostFrameWidth) * 4u;
        const bool forceOpaqueAlpha = !preserveAlpha || frame.psm == GS_PSM_CT24;
        for (uint32_t y = 0u; y < height; y += 8u)
        {
            const uint32_t sy = sourceOriginY + y;
            const uint32_t pageY = basePage + (sy >> 5u) * fbw;
            const auto& blkRow = drakengard::kGsBlockTableC32[(sy >> 3u) & 3u];
            uint8_t* rowDstBase = outPixels.data() + size_t(y) * dstRowBytes;
            for (uint32_t x = 0u; x < width; x += 8u)
            {
                const uint32_t sx = sourceOriginX + x;
                const uint32_t page = pageY + (sx >> 6u);
                const uint32_t blockId = blkRow[(sx >> 3u) & 7u];
                const uint32_t blockByteAddr = (((page << 11u) + (blockId << 6u)) << 2u) & vramMask;
                const uint8_t* blkSrc = m_vram + blockByteAddr;
                uint8_t* d = rowDstBase + size_t(x) * 4u;
                for (unsigned ry = 0u; ry < 8u; ++ry)
                {
                    const uint8_t* s = blkSrc + kRowByteOffsets[ry];
                    std::memcpy(d + 0,  s + 0,  8);
                    std::memcpy(d + 8,  s + 16, 8);
                    std::memcpy(d + 16, s + 32, 8);
                    std::memcpy(d + 24, s + 48, 8);
                    if (forceOpaqueAlpha) {
                        d[3] = 255u; d[7] = 255u; d[11] = 255u; d[15] = 255u;
                        d[19] = 255u; d[23] = 255u; d[27] = 255u; d[31] = 255u;
                    }
                    d += dstRowBytes;
                }
            }
        }
        return true;
    }

    for (uint32_t y = 0; y < height; ++y)
    {]=]
    "aligned CT32 and CT24 scanout")
drakengard_replace_pinned(graphics_clut_measured
    [=[        if (!drakengard::gsFragmentProbe && drakengard::drawGsP8PageSprite(batch,
                {unclippedX0, spanX, drawX0, drawX1}, {unclippedY0, spanY, drawY0, drawY1},
                fastClut, m_vram, m_texturePageCache, writePageTexel)) return;
        for (int y = drawY0; y <= drawY1; ++y)]=]
    [=[        if (!drakengard::gsFragmentProbe && drakengard::drawGsP8PageSprite(batch,
                {unclippedX0, spanX, drawX0, drawX1}, {unclippedY0, spanY, drawY0, drawY1},
                fastClut, m_vram, m_texturePageCache, writePageTexel)) return;
        const bool fastMenuWrite = !drakengard::gsFragmentProbe &&
            ctx.frame.psm == GS_PSM_CT32 && ctx.frame.fbmsk == 0u && (ctx.fba & 1u) == 0u &&
            ctx.zbuf.zmask &&
            (ctx.test == (3u << 16) || ctx.test == 0u || ctx.test == ((3u << 16) | 3u)) &&
            !state.prim.fge && !state.pabe &&
            (state.scanmsk & 3u) == 0u;
        const bool menuAbe = state.prim.abe;
        const bool menuClamp = (state.colclamp & 1u) != 0u;
        const uint8_t mAsel = alphaMode & 3u, mBsel = (alphaMode >> 2u) & 3u;
        const uint8_t mCsel = (alphaMode >> 4u) & 3u, mDsel = (alphaMode >> 6u) & 3u;
        for (int y = drawY0; y <= drawY1; ++y)]=]
    "GS menu sprite fast CT32 setup")
drakengard_replace_pinned(graphics_clut_measured
    [=[                const auto color = shadeSpriteTexel(x, y, texel);
                WritePixel(state, x, y, z1, color.r, color.g, color.b, color.a, v1.fog);]=]
    [=[                const auto color = shadeSpriteTexel(x, y, texel);
                if (fastMenuWrite) {
                    uint8_t* dst = m_vram + drakengard::fastAddressByteC32(frameBase, frameWidth, unsigned(x), unsigned(y));
                    if (!menuAbe) {
                        const uint32_t packed = uint32_t(color.r) | (uint32_t(color.g) << 8u) |
                                                (uint32_t(color.b) << 16u) | (uint32_t(color.a) << 24u);
                        std::memcpy(dst, &packed, sizeof(packed));
                    } else if (alphaMode == 0x44u) {
                        drakengard::blendGsCt32SourceAlpha(dst, color.r, color.g, color.b, color.a, menuClamp);
                        dst[3] = color.a;
                    } else {
                        const int dr = dst[0], dg = dst[1], db = dst[2], da = dst[3];
                        const int ar = mAsel == 0 ? int(color.r) : (mAsel == 1 ? dr : 0);
                        const int ag = mAsel == 0 ? int(color.g) : (mAsel == 1 ? dg : 0);
                        const int ab = mAsel == 0 ? int(color.b) : (mAsel == 1 ? db : 0);
                        const int br = mBsel == 0 ? int(color.r) : (mBsel == 1 ? dr : 0);
                        const int bg = mBsel == 0 ? int(color.g) : (mBsel == 1 ? dg : 0);
                        const int bb = mBsel == 0 ? int(color.b) : (mBsel == 1 ? db : 0);
                        const int c = mCsel == 0 ? int(color.a) : (mCsel == 1 ? da : int(alphaFix));
                        const int xr = mDsel == 0 ? int(color.r) : (mDsel == 1 ? dr : 0);
                        const int xg = mDsel == 0 ? int(color.g) : (mDsel == 1 ? dg : 0);
                        const int xb = mDsel == 0 ? int(color.b) : (mDsel == 1 ? db : 0);
                        const int or_ = (((ar - br) * c) >> 7) + xr;
                        const int og_ = (((ag - bg) * c) >> 7) + xg;
                        const int ob_ = (((ab - bb) * c) >> 7) + xb;
                        dst[0] = menuClamp ? clampU8(or_) : static_cast<uint8_t>(or_ & 0xFF);
                        dst[1] = menuClamp ? clampU8(og_) : static_cast<uint8_t>(og_ & 0xFF);
                        dst[2] = menuClamp ? clampU8(ob_) : static_cast<uint8_t>(ob_ & 0xFF);
                        dst[3] = color.a;
                    }
                } else {
                    WritePixel(state, x, y, z1, color.r, color.g, color.b, color.a, v1.fog);
                }]=]
    "GS menu sprite fast CT32 write")
file(CONFIGURE OUTPUT "${graphics_file}"
    CONTENT "#include \"caim_vif_trace.h\"\n#include \"gs_production_metrics.h\"\n#include \"gs_bilinear.h\"\n#include \"gs_scanout.h\"\n#include \"gs_vblank_capture.h\"\n#include \"gs_cpu_fastpath.h\"\n#include \"gs_cpu_rows.h\"\n#include \"gs_gouraud_uv.h\"\n#include \"capture/gs_color_diagnostic.h\"\n${graphics_clut_measured}" @ONLY)
set_source_files_properties("${graphics_file}" TARGET_DIRECTORY ps2_runtime PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/ps2xRuntime/src/lib/gs")
get_target_property(runtime_sources ps2_runtime SOURCES)
list(FILTER runtime_sources EXCLUDE REGEX "/gs_cpu_backend[.]cpp$")
set_property(TARGET ps2_runtime PROPERTY SOURCES "${runtime_sources}")
target_sources(ps2_runtime PRIVATE "${graphics_file}")

# Observe the original XYZ packets immediately before vertexKick; preserve all decoding.
include("${CMAKE_CURRENT_LIST_DIR}/pinned_patch.cmake")
file(READ "${CMAKE_SOURCE_DIR}/ps2xRuntime/src/lib/gs/gs_frontend.cpp" frontend_source)
drakengard_replace_pinned(frontend_source "${gs_pinned_decl}" "${gs_owned_decl}" "GS frontend CPU backend include")
drakengard_replace_pinned(frontend_source
    "void GS::latchHostPresentationFrame()\n{\n    GSPresentationRequest request{};"
    [=[void GS::latchHostPresentationFrame()
{
    if (const auto* tick = drakengard::gsProducerVBlankTick) {
        // The EE cuts on the actual VBlank, before publishing its tick to the UI.
        // Keep register selection and backend writes ordered with vertexKick.
        std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
        auto* cpu = dynamic_cast<GSCpuBackend*>(m_backend.get());
        if (cpu && m_privRegs) {
            auto request = buildPresentationRequestUnlocked();
            request.vsyncTick = *tick;
            drakengard::gsPictureAtVBlank = drakengard::ownsGamePicture(this) && drakengard::gsFieldPicture.hasWideScanout();
            cpu->Present(request);
            drakengard::gsPictureAtVBlank = false;
        }
        return;
    }
    drakengard::GsPictureReadScope picture(m_stateMutex, drakengard::ownsGamePicture(this));
    GSPresentationRequest request{};]=]
    "GS producer VBlank capture")
drakengard_replace_pinned(frontend_source
    "            frame = m_backend->Present(request);"
    [=[            auto completed = drakengard::gsFrameReplayCapture.vblankActive()
                ? drakengard::gsFrameReplayCapture.takeVBlank(m_backend.get()) : std::nullopt;
            if (completed) {
                request = completed->request;
                drakengard::gsPictureSourceWide = completed->wideFieldCopy && drakengard::ownsGamePicture(this);
                drakengard::unlockGsPictureSnapshot();
            }
            auto& pending = drakengard::cpuScanout;
            const bool useCpu = !completed && picture.lock.owns_lock() &&
                pending.backend == m_backend.get() && pending.request.vsyncTick == request.vsyncTick;
            if (useCpu) {
                request = pending.request;
                drakengard::gsPictureSourceWide = pending.wide;
            }
            const drakengard::GsDisplayVBlankScope source(completed ? &*completed : nullptr, useCpu);
            if (auto* trace = drakengard::gsSelectingPicture) trace->begin(request, bool(completed) || useCpu);
            frame = m_backend->Present(request);]=]
    "GS CPU and HD presentation from the same completed VBlank")
drakengard_replace_pinned(frontend_source
    "    const bool hasFrame = static_cast<bool>(frame);"
    "    const bool hasFrame = static_cast<bool>(frame);\n    drakengard::gsLatchedHostTick = request.vsyncTick;\n    drakengard::latchedHostScanoutMode = hasFrame ? request.smode2 : 0;"
    "host scanout mode from the latched presentation request")
drakengard_replace_pinned(frontend_source
    "        vtx.fog = f;\n        vertexKick(!adk);"
    "        vtx.fog = f;\n        drakengard::observeGsRawVertex(0x104u,lo,hi);\n        vertexKick(!adk);" "packed XYZF2 sample")
drakengard_replace_pinned(frontend_source
    "        vtx.fog = m_curFog;\n        vertexKick(!adk);"
    "        vtx.fog = m_curFog;\n        drakengard::observeGsRawVertex(0x105u,lo,hi);\n        vertexKick(!adk);" "packed XYZ2 sample")
drakengard_replace_pinned(frontend_source
    "        vtx.fog = static_cast<uint8_t>((hi >> 36) & 0xFF);\n        vertexKick(false);"
    "        vtx.fog = static_cast<uint8_t>((hi >> 36) & 0xFF);\n        drakengard::observeGsRawVertex(0x10cu,lo,hi);\n        vertexKick(false);" "packed XYZF3 sample")
drakengard_replace_pinned(frontend_source
    "        vtx.fog = m_curFog;\n        vertexKick(false);"
    "        vtx.fog = m_curFog;\n        drakengard::observeGsRawVertex(0x10du,lo,hi);\n        vertexKick(false);" "packed XYZ3 sample")
foreach(vertex_register IN ITEMS XYZF2 XYZ2)
    drakengard_replace_pinned(frontend_source
        "        vertexKick(regAddr == GS_REG_${vertex_register});"
        "        drakengard::observeGsRawVertex(0x200u|regAddr,value,0);\n        vertexKick(regAddr == GS_REG_${vertex_register});"
        "register ${vertex_register} sample")
endforeach()
drakengard_replace_pinned(frontend_source
    "        recordGifTagDebugEventUnlocked(sizeBytes, nloop, flg, nreg);"
    "        if (!m_debugHistoryPaused) recordGifTagDebugEventUnlocked(sizeBytes, nloop, flg, nreg);\n        if (drakengard::gsMetricEnvPath) drakengard::observeGsGifTag(offset-16u,tagLo,tagHi);"
    "active GIF tag sample")
drakengard_replace_pinned(frontend_source
    "                    writeRegisterPacked(regs[r], lo, hi);"
    "                    if (drakengard::gsMetricEnvPath) drakengard::gsCurrentGifDataOffset=offset-16u;\n                    writeRegisterPacked(regs[r], lo, hi);"
    "packed GIF data offset")
drakengard_replace_pinned(frontend_source
    "                    writeRegisterUnlocked(regs[r], loadLE64(data + offset));"
    "                    if (drakengard::gsMetricEnvPath) drakengard::gsCurrentGifDataOffset=offset;\n                    writeRegisterUnlocked(regs[r], loadLE64(data + offset));"
    "register GIF data offset")
drakengard_replace_pinned(frontend_source
    "        GSPrimitiveBatch batch = buildDrawBatch(needed);\n        updatePreferredDisplaySourceForDraw(batch);\n        m_backend->Submit(batch);"
    "        GSPrimitiveBatch batch = buildDrawBatch(needed);\n        m_backend->Submit(batch);"
    "skip unused preferred display source tracking on vertexKick")
drakengard_replace_pinned(frontend_source
    "        recordDrawDebugEventUnlocked(needed);"
    "        if (!m_debugHistoryPaused) recordDrawDebugEventUnlocked(needed);"
    "inline debug history pause check on vertexKick")
drakengard_replace_pinned(frontend_source
    "GSPrimitiveBatch GS::buildDrawBatch(int vertexCount) const\n{\n    GSPrimitiveBatch batch{};"
    "GSPrimitiveBatch GS::buildDrawBatch(int vertexCount) const\n{\n    GSPrimitiveBatch batch;"
    "avoid redundant zero-fill of GSPrimitiveBatch before full initialization")
drakengard_replace_pinned(frontend_source
    [=[        if (flg == GIF_FMT_PACKED)
        {
            for (uint32_t loop = 0; loop < nloop; ++loop)
            {
                for (uint32_t r = 0; r < nreg; ++r)
                {
                    if (offset + 16 > sizeBytes)
                        return;
                    uint64_t lo = loadLE64(data + offset);
                    uint64_t hi = loadLE64(data + offset + 8);
                    offset += 16;
                    if (drakengard::gsMetricEnvPath) drakengard::gsCurrentGifDataOffset=offset-16u;
                    writeRegisterPacked(regs[r], lo, hi);
                }
            }
        }]=]
    [=[        if (flg == GIF_FMT_PACKED)
        {
            if (nreg == 3u && nloop >= 2u && !drakengard::gsMetricEnvPath && m_debugHistoryPaused &&
                regs[0] == 0x02u && regs[1] == 0x01u && (regs[2] == 0x04u || regs[2] == 0x05u) &&
                (m_prim.type == GS_PRIM_TRISTRIP || m_prim.type == GS_PRIM_TRIANGLE || m_prim.type == GS_PRIM_TRIFAN) &&
                static_cast<uint64_t>(offset) + static_cast<uint64_t>(nloop) * 48ull <= sizeBytes)
            {
                const bool hasFog = (regs[2] == 0x04u);
                const bool ownsPic = drakengard::ownsGamePicture(this);
                auto* cpuBackend = dynamic_cast<GSCpuBackend*>(m_backend.get());
                GSPrimitiveBatch batch;
                batch.vertexCount = 3u;
                batch.state.context = m_ctx[m_prim.ctxt ? 1 : 0];
                batch.state.prim = m_prim;
                batch.state.texa = m_texa;
                batch.state.texclut = m_texclut;
                batch.state.pabe = m_pabe;
                batch.state.scanmsk = m_scanmsk;
                batch.state.dimx = m_dimx;
                batch.state.dthe = m_dthe;
                batch.state.colclamp = m_colclamp;
                batch.state.fogR = m_fogR;
                batch.state.fogG = m_fogG;
                batch.state.fogB = m_fogB;
                batch.state.textureWidth = static_cast<uint16_t>(1u << std::min<uint32_t>(batch.state.context.tex0.tw, 10u));
                batch.state.textureHeight = static_cast<uint16_t>(1u << std::min<uint32_t>(batch.state.context.tex0.th, 10u));
                const uint64_t tex1 = batch.state.context.tex1;
                const uint8_t mmag = static_cast<uint8_t>((tex1 >> 5u) & 0x1u);
                const uint8_t mmin = static_cast<uint8_t>((tex1 >> 6u) & 0x7u);
                batch.state.linearFilter = mmag != 0u || mmin == 1u || (mmin & 0x4u) != 0u;

                drakengard::GsCpuDrawFifo::PacketScope pktScope(
                    (cpuBackend && cpuBackend->CanQueueCpuCommand()) ? &cpuBackend->m_drawFifo : nullptr,
                    cpuBackend);
                const uint8_t* ptr = data + offset;
                offset += nloop * 48u;
                for (uint32_t loop = 0u; loop < nloop; ++loop, ptr += 48u)
                {
                    uint32_t sBits, tBits, qBits;
                    std::memcpy(&sBits, ptr + 0u, 4u);
                    std::memcpy(&tBits, ptr + 4u, 4u);
                    std::memcpy(&qBits, ptr + 8u, 4u);
                    float s, t, q;
                    std::memcpy(&s, &sBits, 4u);
                    std::memcpy(&t, &tBits, 4u);
                    std::memcpy(&q, &qBits, 4u);
                    if (q == 0.0f) q = 1.0f;

                    const uint64_t rgbaLo = loadLE64(ptr + 16u);
                    const uint64_t rgbaHi = loadLE64(ptr + 24u);
                    const uint8_t rCol = static_cast<uint8_t>(rgbaLo & 0xFFu);
                    const uint8_t gCol = static_cast<uint8_t>((rgbaLo >> 32u) & 0xFFu);
                    const uint8_t bCol = static_cast<uint8_t>(rgbaHi & 0xFFu);
                    const uint8_t aCol = static_cast<uint8_t>((rgbaHi >> 32u) & 0xFFu);

                    const uint64_t xyzLo = loadLE64(ptr + 32u);
                    const uint64_t xyzHi = loadLE64(ptr + 40u);
                    const uint16_t vx = static_cast<uint16_t>(xyzLo & 0xFFFFu);
                    const uint16_t vy = static_cast<uint16_t>((xyzLo >> 32u) & 0xFFFFu);
                    const uint32_t vz = hasFog ? static_cast<uint32_t>((xyzHi >> 4u) & 0xFFFFFFu)
                                               : static_cast<uint32_t>(xyzHi & 0xFFFFFFFFu);
                    const uint8_t vfog = hasFog ? static_cast<uint8_t>((xyzHi >> 36u) & 0xFFu) : m_curFog;
                    const bool drawing = ((xyzHi >> 47u) & 1u) == 0u;

                    m_curS = s; m_curT = t; m_curQ = q;
                    m_curR = rCol; m_curG = gCol; m_curB = bCol; m_curA = aCol;

                    GSVertex& vtx = m_vtxQueue[m_vtxCount % kMaxVerts];
                    vtx.x = static_cast<float>(vx) * (1.0f / 16.0f);
                    vtx.y = static_cast<float>(vy) * (1.0f / 16.0f);
                    vtx.z = static_cast<float>(vz);
                    vtx.r = rCol; vtx.g = gCol; vtx.b = bCol; vtx.a = aCol;
                    vtx.q = q; vtx.s = s; vtx.t = t;
                    vtx.u = m_curU; vtx.v = m_curV;
                    vtx.fog = vfog;

                    ++m_vtxCount;
                    ++m_vtxIndex;
                    if (m_vtxCount < 3) continue;

                    if (drawing && m_backend)
                    {
                        batch.vertices[0] = m_vtxQueue[0];
                        batch.vertices[1] = m_vtxQueue[1];
                        batch.vertices[2] = m_vtxQueue[2];
                        if (pktScope.isActive())
                        {
                            if (!cpuBackend->SubmitInPacket(batch))
                            {
                                pktScope.releaseEarly();
                                m_backend->Submit(batch);
                            }
                        }
                        else
                        {
                            m_backend->Submit(batch);
                        }
                        if (ownsPic) drakengard::observeGsFieldDraw(batch);
                    }

                    if (m_prim.type == GS_PRIM_TRISTRIP)
                    {
                        m_vtxQueue[0] = m_vtxQueue[1];
                        m_vtxQueue[1] = m_vtxQueue[2];
                        m_vtxCount = 2;
                    }
                    else if (m_prim.type == GS_PRIM_TRIANGLE)
                    {
                        m_vtxCount = 0;
                    }
                    else
                    {
                        m_vtxQueue[1] = m_vtxQueue[2];
                        m_vtxCount = 2;
                    }
                }
            }
            else if (nreg == 2u && nloop >= 2u && !drakengard::gsMetricEnvPath && m_debugHistoryPaused &&
                regs[0] == 0x01u && (regs[1] == 0x04u || regs[1] == 0x05u) &&
                (m_prim.type == GS_PRIM_TRISTRIP || m_prim.type == GS_PRIM_TRIANGLE || m_prim.type == GS_PRIM_TRIFAN) &&
                static_cast<uint64_t>(offset) + static_cast<uint64_t>(nloop) * 32ull <= sizeBytes)
            {
                const bool hasFog = (regs[1] == 0x04u);
                const bool ownsPic = drakengard::ownsGamePicture(this);
                auto* cpuBackend = dynamic_cast<GSCpuBackend*>(m_backend.get());
                GSPrimitiveBatch batch;
                batch.vertexCount = 3u;
                batch.state.context = m_ctx[m_prim.ctxt ? 1 : 0];
                batch.state.prim = m_prim;
                batch.state.texa = m_texa;
                batch.state.texclut = m_texclut;
                batch.state.pabe = m_pabe;
                batch.state.scanmsk = m_scanmsk;
                batch.state.dimx = m_dimx;
                batch.state.dthe = m_dthe;
                batch.state.colclamp = m_colclamp;
                batch.state.fogR = m_fogR;
                batch.state.fogG = m_fogG;
                batch.state.fogB = m_fogB;
                batch.state.textureWidth = static_cast<uint16_t>(1u << std::min<uint32_t>(batch.state.context.tex0.tw, 10u));
                batch.state.textureHeight = static_cast<uint16_t>(1u << std::min<uint32_t>(batch.state.context.tex0.th, 10u));
                const uint64_t tex1 = batch.state.context.tex1;
                const uint8_t mmag = static_cast<uint8_t>((tex1 >> 5u) & 0x1u);
                const uint8_t mmin = static_cast<uint8_t>((tex1 >> 6u) & 0x7u);
                batch.state.linearFilter = mmag != 0u || mmin == 1u || (mmin & 0x4u) != 0u;

                drakengard::GsCpuDrawFifo::PacketScope pktScope(
                    (cpuBackend && cpuBackend->CanQueueCpuCommand()) ? &cpuBackend->m_drawFifo : nullptr,
                    cpuBackend);
                const uint8_t* ptr = data + offset;
                offset += nloop * 32u;
                for (uint32_t loop = 0u; loop < nloop; ++loop, ptr += 32u)
                {
                    const uint64_t rgbaLo = loadLE64(ptr + 0u);
                    const uint64_t rgbaHi = loadLE64(ptr + 8u);
                    const uint8_t rCol = static_cast<uint8_t>(rgbaLo & 0xFFu);
                    const uint8_t gCol = static_cast<uint8_t>((rgbaLo >> 32u) & 0xFFu);
                    const uint8_t bCol = static_cast<uint8_t>(rgbaHi & 0xFFu);
                    const uint8_t aCol = static_cast<uint8_t>((rgbaHi >> 32u) & 0xFFu);

                    const uint64_t xyzLo = loadLE64(ptr + 16u);
                    const uint64_t xyzHi = loadLE64(ptr + 24u);
                    const uint16_t vx = static_cast<uint16_t>(xyzLo & 0xFFFFu);
                    const uint16_t vy = static_cast<uint16_t>((xyzLo >> 32u) & 0xFFFFu);
                    const uint32_t vz = hasFog ? static_cast<uint32_t>((xyzHi >> 4u) & 0xFFFFFFu)
                                               : static_cast<uint32_t>(xyzHi & 0xFFFFFFFFu);
                    const uint8_t vfog = hasFog ? static_cast<uint8_t>((xyzHi >> 36u) & 0xFFu) : m_curFog;
                    const bool drawing = ((xyzHi >> 47u) & 1u) == 0u;

                    m_curR = rCol; m_curG = gCol; m_curB = bCol; m_curA = aCol;

                    GSVertex& vtx = m_vtxQueue[m_vtxCount % kMaxVerts];
                    vtx.x = static_cast<float>(vx) * (1.0f / 16.0f);
                    vtx.y = static_cast<float>(vy) * (1.0f / 16.0f);
                    vtx.z = static_cast<float>(vz);
                    vtx.r = rCol; vtx.g = gCol; vtx.b = bCol; vtx.a = aCol;
                    vtx.q = m_curQ; vtx.s = m_curS; vtx.t = m_curT;
                    vtx.u = m_curU; vtx.v = m_curV;
                    vtx.fog = vfog;

                    ++m_vtxCount;
                    ++m_vtxIndex;
                    if (m_vtxCount < 3) continue;

                    if (drawing && m_backend)
                    {
                        batch.vertices[0] = m_vtxQueue[0];
                        batch.vertices[1] = m_vtxQueue[1];
                        batch.vertices[2] = m_vtxQueue[2];
                        if (pktScope.isActive())
                        {
                            if (!cpuBackend->SubmitInPacket(batch))
                            {
                                pktScope.releaseEarly();
                                m_backend->Submit(batch);
                            }
                        }
                        else
                        {
                            m_backend->Submit(batch);
                        }
                        if (ownsPic) drakengard::observeGsFieldDraw(batch);
                    }

                    if (m_prim.type == GS_PRIM_TRISTRIP)
                    {
                        m_vtxQueue[0] = m_vtxQueue[1];
                        m_vtxQueue[1] = m_vtxQueue[2];
                        m_vtxCount = 2;
                    }
                    else if (m_prim.type == GS_PRIM_TRIANGLE)
                    {
                        m_vtxCount = 0;
                    }
                    else
                    {
                        m_vtxQueue[1] = m_vtxQueue[2];
                        m_vtxCount = 2;
                    }
                }
            }
            else
            {
                for (uint32_t loop = 0; loop < nloop; ++loop)
                {
                    for (uint32_t r = 0; r < nreg; ++r)
                    {
                        if (offset + 16 > sizeBytes)
                            return;
                        uint64_t lo = loadLE64(data + offset);
                        uint64_t hi = loadLE64(data + offset + 8);
                        offset += 16;
                        if (drakengard::gsMetricEnvPath) drakengard::gsCurrentGifDataOffset=offset-16u;
                        writeRegisterPacked(regs[r], lo, hi);
                    }
                }
            }
        }]=]
    "specialized GIF_FMT_PACKED ST+RGBAQ+XYZF2/XYZ2 triangle strip fast path")
set(frontend_file "${CMAKE_BINARY_DIR}/private_sampled_GsFrontend.cpp")
foreach(gs_fence IN ITEMS Finish Signal Label)
    string(TOUPPER "${gs_fence}" gs_fence_name)
    drakengard_replace_pinned(frontend_source "    case GS_REG_${gs_fence_name}:\n    {"
        "    case GS_REG_${gs_fence_name}:\n    {\n        drakengard::gsFrameReplayCapture.guestFence(m_backend.get(), drakengard::GsDrawFence::${gs_fence});"
        "GS guest ${gs_fence} timing")
endforeach()
drakengard_replace_pinned(frontend_source "            m_backend->BeginTransfer(command);"
    "            if (command.direction == 1) drakengard::gsFrameReplayCapture.guestFence(m_backend.get(), drakengard::GsDrawFence::Readback);\n            m_backend->BeginTransfer(command);"
    "GS local-to-host transfer timing")
foreach(read_method IN ITEMS ConsumeLocalToHostBytes ReadVram)
    drakengard_replace_pinned(frontend_source "    return m_backend ? m_backend->${read_method}("
        "    drakengard::gsFrameReplayCapture.guestFence(m_backend.get(), drakengard::GsDrawFence::Readback);\n    return m_backend ? m_backend->${read_method}("
        "GS ${read_method} timing")
endforeach()
drakengard_fifo_frontend(frontend_source)
# The texture used by a blend is not a substitute for the blended output.
drakengard_replace_pinned(frontend_source
    "    request.hasPreferredSource = m_hasPreferredDisplaySource;"
    "    request.hasPreferredSource = false;"
    "present the actual display surface")
drakengard_replace_pinned(frontend_source "        m_backend->Submit(batch);"
    "        m_backend->Submit(batch);\n        if (drakengard::ownsGamePicture(this)) drakengard::observeGsFieldDraw(batch);"
    "associate submitted field geometry with its actual framebuffer")
drakengard_replace_pinned(frontend_source "            m_backend->BeginTransfer(command);"
    "            m_backend->BeginTransfer(command);\n            if (drakengard::ownsGamePicture(this)) drakengard::gsFieldPicture.beginTransfer(command);"
    "keep the submitted GS transfer and its pixel cursor for field scanout")
drakengard_replace_pinned(frontend_source "    if (m_backend)\n        m_backend->UploadImage(data, sizeBytes);"
    "    if (m_backend) {\n        m_backend->UploadImage(data, sizeBytes);\n        if (data && drakengard::ownsGamePicture(this)) drakengard::gsFieldPicture.upload(sizeBytes);\n    }"
    "invalidate field picture on every image transfer segment")
foreach(picture_reset IN ITEMS "    std::memset(m_ctx, 0, sizeof(m_ctx));" "    m_localMemoryStorage = vram;" "    m_backend = std::move(backend);")
    drakengard_replace_pinned(frontend_source "${picture_reset}"
        "    if (drakengard::ownsGamePicture(this)) { drakengard::gsFieldPicture.reset(); drakengard::cpuScanout.backend = nullptr; }\n${picture_reset}"
        "invalidate picture and transfer cursor when GS storage resets")
endforeach()
foreach(picture_reset IN ITEMS "    return m_backend && m_backend->ClearFramebuffer("
        "    if (m_backend)\n        m_backend->WriteVram(psm, base, bw, x, y, value);")
    drakengard_replace_pinned(frontend_source "${picture_reset}"
        "    if (drakengard::ownsGamePicture(this)) { drakengard::gsFieldPicture.clear(); drakengard::cpuScanout.backend = nullptr; }\n${picture_reset}"
        "invalidate picture after replacement or explicit GS memory mutation")
endforeach()
file(CONFIGURE OUTPUT "${frontend_file}"
    CONTENT "#include \"gs_production_metrics.h\"\n#include \"gs_scanout.h\"\n#include \"gs_vblank_capture.h\"\n${frontend_source}" @ONLY)
set_source_files_properties("${frontend_file}" TARGET_DIRECTORY ps2_runtime PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/ps2xRuntime/src/lib/gs")
get_target_property(runtime_sources ps2_runtime SOURCES)
list(FILTER runtime_sources EXCLUDE REGEX "/gs_frontend[.]cpp$")
set_property(TARGET ps2_runtime PROPERTY SOURCES "${runtime_sources}")
target_sources(ps2_runtime PRIVATE "${frontend_file}")

file(READ "${CMAKE_SOURCE_DIR}/ps2xRuntime/src/lib/gs/ps2_gif_arbiter.cpp" arbiter_source)
drakengard_replace_pinned(arbiter_source
    "            m_processFn(pkt.data.data(), static_cast<uint32_t>(pkt.data.size()));"
    "            drakengard::GsGifPacketScope packetScope(unsigned(pkt.pathId),pkt.data.data(),static_cast<uint32_t>(pkt.data.size()));\n            drakengard::CaimGifConsumerScope caimPacket(pkt.data.data(),static_cast<uint32_t>(pkt.data.size()));\n            m_processFn(pkt.data.data(), static_cast<uint32_t>(pkt.data.size()));"
    "GIF packet source scope")
set(arbiter_file "${CMAKE_BINARY_DIR}/private_observed_GifArbiter.cpp")
drakengard_replace_pinned(arbiter_source
    "    m_queue.push_back(std::move(pkt));"
    "    if(unsigned(pathId)==3u) drakengard::relayGsDmaSource(data,sizeBytes,pkt.data.data());\n    drakengard::caimVifTrace.relayGif(unsigned(pathId),data,sizeBytes,pkt.data.data());\n    if(unsigned(pathId)==1u) drakengard::relayGsKickOrigin(data,sizeBytes,pkt.data.data());\n    m_queue.push_back(std::move(pkt));"
    "GIF source copied buffer identity")
drakengard_replace_pinned(arbiter_source
    "    std::stable_sort(m_queue.begin(), m_queue.end(),"
    "    if (m_queue.size() > 1u)\n    std::stable_sort(m_queue.begin(), m_queue.end(),"
    "skip stable_sort on single-packet GIF drain")
file(CONFIGURE OUTPUT "${arbiter_file}"
    CONTENT "#include \"caim_vif_trace.h\"\n#include \"gs_production_metrics.h\"\n${arbiter_source}" @ONLY)
get_target_property(runtime_sources ps2_runtime SOURCES)
list(FILTER runtime_sources EXCLUDE REGEX "/ps2_gif_arbiter[.]cpp$")
set_property(TARGET ps2_runtime PROPERTY SOURCES "${runtime_sources}")
target_sources(ps2_runtime PRIVATE "${arbiter_file}")

file(READ "${CMAKE_SOURCE_DIR}/ps2xRuntime/src/lib/ps2_vif1_interpreter.cpp" vif_source)
drakengard_replace_pinned(vif_source
    "            if (m_vu1Data && totalBytes > 0 && pos + totalBytes <= sizeBytes)"
    "            if (drakengard::gsMetricPath()) { const bool complete=m_vu1Data && totalBytes>0 && pos+totalBytes<=sizeBytes; drakengard::observeVifUnpack(cmd,vif1_regs.cycle,vif1_regs.mode,complete,data+pos,complete?totalBytes:0u); }\n            if (m_vu1Data && totalBytes > 0 && pos + totalBytes <= sizeBytes)"
    "VIF1 UNPACK command observation")
include("${CMAKE_CURRENT_LIST_DIR}/vif0_unpack.cmake")
drakengard_prepare_vif0_unpack("${CMAKE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/private_headers/vif0_unpack.h")
drakengard_adapt_vif0_unpack(vif_source)
include("${CMAKE_CURRENT_LIST_DIR}/caim_vif_trace.cmake")
drakengard_trace_caim_vif(vif_source)
drakengard_replace_pinned(vif_source
    "void PS2Memory::processVIF1Data(const uint8_t *data, uint32_t sizeBytes)\n{"
    "void PS2Memory::processVIF1Data(const uint8_t *data, uint32_t sizeBytes)\n{\n    const drakengard::NativePhaseTime timing(drakengard::vif1WallNanoseconds);"
    "VIF1 execution timing")
drakengard_replace_pinned(vif_source
    "                const uint8_t *srcBase = data + pos;\n                uint32_t srcIndex = 0u;\n                for (uint32_t writeIndex = 0; writeIndex < writeVectorCount; ++writeIndex)"
    [=[                const uint8_t *srcBase = data + pos;
                bool fastUnpacked = false;
                if (!maskEnable && (vif1_regs.mode & 3u) == 0u && cl >= wl)
                {
                    if (vl == 0u && vn == 3u)
                    {
                        if (cl == wl)
                        {
                            const uint32_t firstCount = std::min<uint32_t>(writeVectorCount, 1024u - vuAddr);
                            std::memcpy(m_vu1Data + vuAddr * 16u, srcBase, firstCount * 16u);
                            if (firstCount < writeVectorCount)
                            {
                                std::memcpy(m_vu1Data, srcBase + firstCount * 16u, (writeVectorCount - firstCount) * 16u);
                            }
                        }
                        else
                        {
                            uint32_t destVec = vuAddr;
                            uint32_t cyc = 0u;
                            const uint32_t skipStep = cl - wl;
                            for (uint32_t i = 0u; i < writeVectorCount; ++i)
                            {
                                std::memcpy(m_vu1Data + destVec * 16u, srcBase + i * 16u, 16u);
                                destVec = (destVec + 1u) & 0x3FFu;
                                if (++cyc == wl) { cyc = 0u; destVec = (destVec + skipStep) & 0x3FFu; }
                            }
                        }
                        fastUnpacked = true;
                    }
                    else if (vl == 0u && (vn == 2u || vn == 1u))
                    {
                        const uint32_t copyBytes = (vn == 2u) ? 12u : 8u;
                        uint32_t destVec = vuAddr;
                        uint32_t cyc = 0u;
                        const uint32_t skipStep = cl - wl;
                        for (uint32_t i = 0u; i < writeVectorCount; ++i)
                        {
                            std::memcpy(m_vu1Data + destVec * 16u, srcBase + i * copyBytes, copyBytes);
                            destVec = (destVec + 1u) & 0x3FFu;
                            if (++cyc == wl) { cyc = 0u; destVec = (destVec + skipStep) & 0x3FFu; }
                        }
                        fastUnpacked = true;
                    }
                    else if (vl == 1u && vn >= 1u)
                    {
                        const uint32_t comps = static_cast<uint32_t>(vn) + 1u;
                        uint32_t destVec = vuAddr;
                        uint32_t cyc = 0u;
                        const uint32_t skipStep = cl - wl;
                        for (uint32_t i = 0u; i < writeVectorCount; ++i)
                        {
                            const uint8_t* sv = srcBase + i * (comps * 2u);
                            uint32_t out[4];
                            for (uint32_t c = 0u; c < comps; ++c)
                            {
                                uint16_t raw = 0u;
                                std::memcpy(&raw, sv + c * 2u, 2u);
                                out[c] = zeroExtend ? uint32_t(raw) : uint32_t(int32_t(int16_t(raw)));
                            }
                            std::memcpy(m_vu1Data + destVec * 16u, out, comps * 4u);
                            destVec = (destVec + 1u) & 0x3FFu;
                            if (++cyc == wl) { cyc = 0u; destVec = (destVec + skipStep) & 0x3FFu; }
                        }
                        fastUnpacked = true;
                    }
                    else if (vl == 2u && vn >= 1u)
                    {
                        const uint32_t comps = static_cast<uint32_t>(vn) + 1u;
                        uint32_t destVec = vuAddr;
                        uint32_t cyc = 0u;
                        const uint32_t skipStep = cl - wl;
                        for (uint32_t i = 0u; i < writeVectorCount; ++i)
                        {
                            const uint8_t* sv = srcBase + i * comps;
                            uint32_t out[4];
                            if (zeroExtend)
                            {
                                for (uint32_t c = 0u; c < comps; ++c) out[c] = sv[c];
                            }
                            else
                            {
                                for (uint32_t c = 0u; c < comps; ++c) out[c] = uint32_t(int32_t(int8_t(sv[c])));
                            }
                            std::memcpy(m_vu1Data + destVec * 16u, out, comps * 4u);
                            destVec = (destVec + 1u) & 0x3FFu;
                            if (++cyc == wl) { cyc = 0u; destVec = (destVec + skipStep) & 0x3FFu; }
                        }
                        fastUnpacked = true;
                    }
                }
                else if (maskEnable && (vif1_regs.mode & 3u) == 0u && cl >= wl && wl == 1u &&
                         (vif1_regs.mask & 0x3Fu) == 0u && ((vif1_regs.mask >> 6u) & 3u) != 0u)
                {
                    const uint32_t m3 = (vif1_regs.mask >> 6u) & 3u;
                    const uint32_t wFill = (m3 == 1u) ? vif1_regs.row[3] : vif1_regs.col[0];
                    const bool writeW = (m3 == 1u || m3 == 2u);
                    if (vl == 0u && vn == 2u)
                    {
                        uint32_t destVec = vuAddr;
                        for (uint32_t i = 0u; i < writeVectorCount; ++i)
                        {
                            uint8_t* dst = m_vu1Data + destVec * 16u;
                            std::memcpy(dst, srcBase + i * 12u, 12u);
                            if (writeW) std::memcpy(dst + 12u, &wFill, 4u);
                            destVec = (destVec + cl) & 0x3FFu;
                        }
                        fastUnpacked = true;
                    }
                    else if (vl == 1u && vn == 2u)
                    {
                        uint32_t destVec = vuAddr;
                        for (uint32_t i = 0u; i < writeVectorCount; ++i)
                        {
                            const uint8_t* sv = srcBase + i * 6u;
                            uint16_t raw[3];
                            std::memcpy(raw, sv, 6u);
                            uint32_t out[4];
                            out[0] = zeroExtend ? uint32_t(raw[0]) : uint32_t(int32_t(int16_t(raw[0])));
                            out[1] = zeroExtend ? uint32_t(raw[1]) : uint32_t(int32_t(int16_t(raw[1])));
                            out[2] = zeroExtend ? uint32_t(raw[2]) : uint32_t(int32_t(int16_t(raw[2])));
                            uint8_t* dst = m_vu1Data + destVec * 16u;
                            if (writeW) { out[3] = wFill; std::memcpy(dst, out, 16u); }
                            else { std::memcpy(dst, out, 12u); }
                            destVec = (destVec + cl) & 0x3FFu;
                        }
                        fastUnpacked = true;
                    }
                    else if (vl == 2u && vn == 2u)
                    {
                        uint32_t destVec = vuAddr;
                        for (uint32_t i = 0u; i < writeVectorCount; ++i)
                        {
                            const uint8_t* sv = srcBase + i * 3u;
                            uint32_t out[4];
                            out[0] = zeroExtend ? uint32_t(sv[0]) : uint32_t(int32_t(int8_t(sv[0])));
                            out[1] = zeroExtend ? uint32_t(sv[1]) : uint32_t(int32_t(int8_t(sv[1])));
                            out[2] = zeroExtend ? uint32_t(sv[2]) : uint32_t(int32_t(int8_t(sv[2])));
                            uint8_t* dst = m_vu1Data + destVec * 16u;
                            if (writeW) { out[3] = wFill; std::memcpy(dst, out, 16u); }
                            else { std::memcpy(dst, out, 12u); }
                            destVec = (destVec + cl) & 0x3FFu;
                        }
                        fastUnpacked = true;
                    }
                }
                uint32_t srcIndex = 0u;
                uint32_t slowCyclePos = 0u;
                uint32_t slowDestVec = vuAddr & 0x3FFu;
                const uint32_t slowSkipStep = (cl >= wl) ? (cl - wl) : 0u;
                for (uint32_t writeIndex = 0; !fastUnpacked && writeIndex < writeVectorCount; ++writeIndex)]=]
    "VIF1 UNPACK fast paths for V4/V3/V2-32, V4/V2-16, V4-8")
drakengard_replace_pinned(vif_source
    [=[                    const uint32_t cyclePos = writeIndex % wl;
                    const bool sourceAvailable = (cl >= wl) || (cyclePos < cl);

                    uint32_t destVec = 0;
                    if (cl >= wl)
                    {
                        destVec = (vuAddr + (writeIndex / wl) * cl + cyclePos) & 0x3FFu;
                    }
                    else
                    {
                        destVec = (vuAddr + writeIndex) & 0x3FFu;
                    }]=]
    [=[                    const uint32_t cyclePos = slowCyclePos;
                    const uint32_t destVec = slowDestVec;
                    if (++slowCyclePos == wl) {
                        slowCyclePos = 0u;
                        slowDestVec = (slowDestVec + 1u + slowSkipStep) & 0x3FFu;
                    } else {
                        slowDestVec = (slowDestVec + 1u) & 0x3FFu;
                    }
                    const bool sourceAvailable = (cl >= wl) || (cyclePos < cl);]=]
    "eliminate per-vector division in VIF1 UNPACK slow loop")
set(vif_file "${CMAKE_BINARY_DIR}/private_observed_Vif1.cpp")
file(CONFIGURE OUTPUT "${vif_file}" CONTENT "#include \"vif0_unpack.h\"\n#include \"caim_vif_trace.h\"\n#include \"gs_production_metrics.h\"\n#include \"native_phase_time.h\"\n${vif_source}" @ONLY)
set_source_files_properties("${vif_file}" TARGET_DIRECTORY ps2_runtime PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_BINARY_DIR}/private_headers")
get_target_property(runtime_sources ps2_runtime SOURCES)
list(FILTER runtime_sources EXCLUDE REGEX "/ps2_vif1_interpreter[.]cpp$")
set_property(TARGET ps2_runtime PROPERTY SOURCES "${runtime_sources}")
target_sources(ps2_runtime PRIVATE "${vif_file}")
