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
string(REPLACE "${fragment_body}" "${fragment_observed}" graphics_clut_measured "${graphics_clut_measured}")
drakengard_replace_pinned(graphics_clut_measured
    "    const auto metricStart = drakengard::beginGsDrawMetric();"
    [=[    const auto snapshotTexture = [&] {
        return drakengard::snapshotGsTexture(batch, m_texturePageCache,
            [this](const GSDrawState& state, uint16_t u, uint16_t v, bool compareVram) {
                const auto value = SampleTexture(state, 0.0f, 0.0f, 1.0f, u, v);
                const auto& tex = state.context.tex0;
                return std::pair{value, compareVram && value == ReadVramUnlocked(tex.psm, tex.tbp0, tex.tbw, u / 16, v / 16)};
            });
    };
    drakengard::gsFrameReplayCapture.draw(this, batch, [&] {
        return drakengard::gsSnapshotCache.get(this, batch, snapshotTexture);
    }, {m_vram, m_vramSize});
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
    if (drakengard::gsFrameReplayCapture.active())
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        snapshot.clear();
        if (m_vram && m_vramSize)
        {
            snapshot.assign(m_vram, m_vram + m_vramSize);
            const auto pmode = decodePmode(request.pmode);
            const bool displayConfigured =
                (pmode.enableCrt1 && hasDisplaySetup(request.display1, decodeDisplayFrame(request.dispfb1))) ||
                (pmode.enableCrt2 && hasDisplaySetup(request.display2, decodeDisplayFrame(request.dispfb2)));
            replay = drakengard::gsFrameReplayCapture.boundary(this, request.vsyncTick, snapshot, displayConfigured);
        }
    }
    else
        SnapshotVram(snapshot);
    if (snapshot.empty())]=] "GS frame replay VRAM boundary")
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
    drakengard::gsFrameReplayCapture.publish(std::move(*replay));
    return result;]=] "GS frame replay scanout boundary")
drakengard_replace_pinned(graphics_clut_measured
    "            result.sourceFbp = selected1.fbp;\n            return result;"
    "            result.sourceFbp = selected1.fbp;\n            if (auto* scanout = drakengard::gsReplayScanout)\n                scanout->kind = drakengard::GsReplayScanout::Kind::Composite;\n            return result;"
    "GS composite scanout selection")
drakengard_replace_pinned(graphics_clut_measured
    "    result.sourceFbp = selected.fbp;\n    return result;"
    [=[    result.sourceFbp = selected.fbp;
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
    "    drakengard::observeGsClutLoad();"
    "    drakengard::observeGsClutLoad();\n    drakengard::gsSnapshotCache.onClutLoad(this);"
    "GS snapshot cache CLUT hook")
drakengard_replace_pinned(graphics_clut_measured
    "void GSCpuBackend::TextureFlush()\n{\n    std::lock_guard<std::mutex> lock(m_mutex);\n    m_texturePageCache.Invalidate();\n}"
    "void GSCpuBackend::TextureFlush()\n{\n    std::lock_guard<std::mutex> lock(m_mutex);\n    m_texturePageCache.Invalidate();\n    drakengard::gsSnapshotCache.onTextureFlush(this);\n}"
    "GS snapshot cache flush hook")
drakengard_replace_pinned(graphics_clut_measured
    "    DrawPrimitive(batch);\n    fragments.complete();"
    "    DrawPrimitive(batch);\n    drakengard::gsSnapshotCache.onDrawComplete(this, batch);\n    fragments.complete();"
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
    "                uint32_t texel = fastClut.valid ? drakengard::sampleIndexedFast(m_texturePageCache, m_vram, state, fastClut, is, it, iq, iu, iv) : SampleTexture(state, is, it, iq, iu, iv);"
    "GS triangle fast indexed sample")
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
file(CONFIGURE OUTPUT "${graphics_file}"
    CONTENT "#include \"caim_vif_trace.h\"\n#include \"gs_production_metrics.h\"\n#include \"gs_bilinear.h\"\n#include \"gs_scanout.h\"\n#include \"gs_frame_replay.h\"\n#include \"gs_cpu_fastpath.h\"\n#include \"capture/gs_color_diagnostic.h\"\n${graphics_clut_measured}" @ONLY)
set_source_files_properties("${graphics_file}" TARGET_DIRECTORY ps2_runtime PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/ps2xRuntime/src/lib/gs")
get_target_property(runtime_sources ps2_runtime SOURCES)
list(FILTER runtime_sources EXCLUDE REGEX "/gs_cpu_backend[.]cpp$")
set_property(TARGET ps2_runtime PROPERTY SOURCES "${runtime_sources}")
target_sources(ps2_runtime PRIVATE "${graphics_file}")

# Observe the original XYZ packets immediately before vertexKick; preserve all decoding.
include("${CMAKE_CURRENT_LIST_DIR}/pinned_patch.cmake")
file(READ "${CMAKE_SOURCE_DIR}/ps2xRuntime/src/lib/gs/gs_frontend.cpp" frontend_source)
drakengard_replace_pinned(frontend_source
    "    const bool hasFrame = static_cast<bool>(frame);"
    "    const bool hasFrame = static_cast<bool>(frame);\n    drakengard::latchedHostScanoutMode = hasFrame ? request.smode2 : 0;"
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
    "        recordGifTagDebugEventUnlocked(sizeBytes, nloop, flg, nreg);\n        drakengard::observeGsGifTag(offset-16u,tagLo,tagHi);"
    "active GIF tag sample")
drakengard_replace_pinned(frontend_source
    "                    writeRegisterPacked(regs[r], lo, hi);"
    "                    drakengard::gsCurrentGifDataOffset=offset-16u;\n                    writeRegisterPacked(regs[r], lo, hi);"
    "packed GIF data offset")
drakengard_replace_pinned(frontend_source
    "                    writeRegisterUnlocked(regs[r], loadLE64(data + offset));"
    "                    drakengard::gsCurrentGifDataOffset=offset;\n                    writeRegisterUnlocked(regs[r], loadLE64(data + offset));"
    "register GIF data offset")
set(frontend_file "${CMAKE_BINARY_DIR}/private_sampled_GsFrontend.cpp")
file(CONFIGURE OUTPUT "${frontend_file}"
    CONTENT "#include \"gs_production_metrics.h\"\n#include \"gs_scanout.h\"\n${frontend_source}" @ONLY)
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
set(vif_file "${CMAKE_BINARY_DIR}/private_observed_Vif1.cpp")
file(CONFIGURE OUTPUT "${vif_file}" CONTENT "#include \"vif0_unpack.h\"\n#include \"caim_vif_trace.h\"\n#include \"gs_production_metrics.h\"\n${vif_source}" @ONLY)
set_source_files_properties("${vif_file}" TARGET_DIRECTORY ps2_runtime PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_BINARY_DIR}/private_headers")
get_target_property(runtime_sources ps2_runtime SOURCES)
list(FILTER runtime_sources EXCLUDE REGEX "/ps2_vif1_interpreter[.]cpp$")
set_property(TARGET ps2_runtime PROPERTY SOURCES "${runtime_sources}")
target_sources(ps2_runtime PRIVATE "${vif_file}")
