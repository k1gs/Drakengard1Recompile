# Included by overlay.cmake inside drakengard_configure_runner.
# Route reviewed EE register accesses through the strict IOP/firmware devices.
# Keep diagnostics and the original fallback for accesses those devices do not own.
file(READ "${CMAKE_SOURCE_DIR}/ps2xRuntime/src/lib/ps2_memory.cpp" memory_original)
include("${REPO_ROOT}/native/runner/cmake/spr.cmake")
set(spr_write_entry "bool PS2Memory::writeIORegister(uint32_t address, uint32_t value)\n{")
set(spr_read_entry "uint32_t PS2Memory::readIORegister(uint32_t address)\n{")
string(REPLACE "${spr_write_entry}"
    "${spr_write_entry}\n    diagnoseEeSprDma(address,value,true,m_ioRegisters);"
    memory_spr_write "${memory_original}")
string(REPLACE "${spr_read_entry}"
    "${spr_read_entry}\n    diagnoseEeSprDma(address,0,false,m_ioRegisters);"
    memory_spr_read "${memory_spr_write}")
if(memory_spr_write STREQUAL memory_original OR memory_spr_read STREQUAL memory_spr_write)
    message(FATAL_ERROR "Pinned scratchpad DMA observation entry changed")
endif()
set(memory_original "#include \"ee_spr_diagnostic.h\"\n${memory_spr_read}")
set(empty_gif_anchor "            if (tryProcessScratchpadDma(channelBase, value))")
string(REPLACE "${empty_gif_anchor}"
    "            if (channelBase==0x1000a000u) {\n                if (auto empty=inspectEmptyGifChain({m_rdram,PS2_RAM_SIZE},value,m_ioRegisters[channelBase+0x30])) {\n                    m_ioRegisters[channelBase]=(value&0xffffu)|(empty->tag&0xffff0000u);\n                    m_ioRegisters[channelBase+0x10]=empty->madr;\n                    m_ioRegisters[channelBase+0x20]=0;\n                    m_ioRegisters[channelBase+0x30]=empty->tadr;\n                    completeDmacChannel(channelBase,2u);\n                    if (drakengard::dmaTraceEnabled())\n                        std::cerr << \"[empty-gif-chain-complete] tags=\" << empty->retired << \" tadr=0x\" << std::hex << empty->tadr << std::dec << '\\n';\n                    return true;\n                }\n            }\n${empty_gif_anchor}"
    memory_empty_gif "${memory_original}")
if(memory_empty_gif STREQUAL memory_original)
    message(FATAL_ERROR "Pinned graphics DMA start contract changed")
endif()
set(memory_original "${memory_empty_gif}")
include("${REPO_ROOT}/native/runner/cmake/ipu.cmake")
set(memory_entry "bool PS2Memory::writeIORegister(uint32_t address, uint32_t value)\n{")
string(REPLACE "${memory_entry}"
    "${memory_entry}\n    diagnoseEeSifRegisterWrite(address, value);\n    diagnoseEeIpuWrite(address, value);\n    if (drakengard::eeIpuWrite(address, value)) return true;\n    if (drakengard::eeIntcWrite(address, value)) return true;\n    if (address == 0x1000c400u && (value & 0x100u) && drakengard::strictIopActive()) { const auto control = readIORegister(0x1000e000u); if (!(control & 1u) || drakengard::dmaTraceEnabled()) std::cerr << \"[strict-ee-dmac] d_ctrl=0x\" << std::hex << control << std::dec << '\\n'; if (!(control & 1u)) throw drakengard::StrictDeviceError(\"EE SIF1 DMA requires actual guest DMAE enable\"); }\n    if (drakengard::firmwareDmaWrite(address, value)) { if (drakengard::takeFirmwareDmaCompletion()) completeDmacChannel(0x1000c400u, 6u); return true; }\n    if (drakengard::cooperativeSifWrite(address, value)) return true;"
    memory_traced "${memory_original}")
if(memory_traced STREQUAL memory_original)
    message(FATAL_ERROR "Pinned EE memory register-write entry changed")
endif()
set(memory_read "uint32_t PS2Memory::readIORegister(uint32_t address)\n{")
string(REPLACE "${memory_read}"
    "${memory_read}\n    if (auto value = drakengard::eeIpuRead(address)) return *value;\n    if (auto value = drakengard::eeIntcRead(address)) return *value;\n    if (auto value = drakengard::firmwareDmaRead(address)) return *value;\n    if (auto value = drakengard::cooperativeSifRead(address)) return *value;"
    memory_bridged "${memory_traced}")
if(memory_bridged STREQUAL memory_traced)
    message(FATAL_ERROR "Pinned EE memory register-read entry changed")
endif()
set(intc_read64_anchor "    // 64-bit IO read: compose from the two adjacent 32-bit IO register slots")
string(REPLACE "${intc_read64_anchor}"
    "    if (auto value = drakengard::eeIntcRead(physAddr)) return *value;\n\n${intc_read64_anchor}"
    memory_intc64 "${memory_bridged}")
if(memory_intc64 STREQUAL memory_bridged)
    message(FATAL_ERROR "Pinned EE memory 64-bit register-read entry changed")
endif()
set(memory_bridged "${memory_intc64}")
set(memory_file "${CMAKE_BINARY_DIR}/private_traced_Memory.cpp")
set(pending_entry "std::vector<uint32_t> PS2Memory::consumeCompletedDmacCauses()\n{")
string(REPLACE "${pending_entry}"
    "${pending_entry}\n    const auto ipuCauses=drakengard::takeEeIpuDmaCompletions();\n    if (ipuCauses & 8u) completeDmacChannel(0x1000b000u,3u);\n    if (ipuCauses & 16u) completeDmacChannel(0x1000b400u,4u);\n    if (drakengard::takeFirmwareSif0Completion()) { std::cerr << \"[strict-ee-sif0-complete] queue actual DMAC cause5\\n\"; completeDmacChannel(0x1000c000u, 5u); }"
    memory_pending "${memory_bridged}")
if(memory_pending STREQUAL memory_bridged)
    message(FATAL_ERROR "Pinned EE DMA completion-consumer entry changed")
endif()
set(dma_fake_read "                uint32_t channelStatus = m_ioRegisters[address] & ~0x100u;\n                m_ioRegisters[address] = channelStatus;\n                return channelStatus;")
string(REPLACE "${dma_fake_read}" "                return m_ioRegisters[address];"
    memory_real_status "${memory_pending}")
if(memory_real_status STREQUAL memory_pending)
    message(FATAL_ERROR "Pinned DMA STR read contract changed")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/pinned_patch.cmake")
drakengard_replace_pinned(memory_real_status
    "                    std::vector<uint8_t> chainBuf;"
    "                    std::vector<uint8_t> chainBuf;\n                    if(channelBase==0x1000a000u) drakengard::beginGsDmaSource(drakengard::gsMetricPath()!=nullptr,tagAddr,chcr);"
    "GIF source chain entry")
drakengard_replace_pinned(memory_real_status
    "                            chainBuf.insert(chainBuf.end(), base2 + src, base2 + src + chunk);"
    "                            if(channelBase==0x1000a000u) drakengard::appendGsDmaSource(chainBuf.size(),src,chunk,scratch);\n                            chainBuf.insert(chainBuf.end(), base2 + src, base2 + src + chunk);"
    "GIF source chain span")
drakengard_replace_pinned(memory_real_status
    "                        ++tagsProcessed;"
    "                        ++tagsProcessed;\n                        if(channelBase==0x1000a000u) drakengard::markGsDmaTag(currentTagAddr);"
    "GIF source DMA tag")
drakengard_replace_pinned(memory_real_status
    "                            m_pendingGifTransfers.push_back(std::move(pt));"
    "                            drakengard::queueGsDmaSource(pt.chainData.data(),pt.chainData.size());\n                            m_pendingGifTransfers.push_back(std::move(pt));"
    "GIF source queue identity")
drakengard_replace_pinned(memory_real_status
    "    constexpr uint32_t kEeTimerModeOvff = 1u << 11;\n    constexpr uint64_t kEeClockHz = 294912000ull;"
    "    constexpr uint32_t kEeTimerModeOvff = 1u << 11;\n    std::atomic<bool> g_gifStatFqcDirty{true};\n    constexpr uint64_t kEeClockHz = 294912000ull;"
    "EE timer GIF_STAT dirty flag")
drakengard_replace_pinned(memory_real_status
    [=[    constexpr uint32_t kGifStat = 0x10003020u;
    constexpr uint32_t kGifFqcMask = 0x1F000000u;
    auto gifStatIt = m_ioRegisters.find(kGifStat);
    if (gifStatIt != m_ioRegisters.end())
        gifStatIt->second &= ~kGifFqcMask;

    uint32_t interruptMask = 0u;
    for (size_t index = 0; index < m_eeTimers.size(); ++index)
    {
        EeTimer &timer = m_eeTimers[index];
        if ((timer.mode & kEeTimerModeCue) == 0u)
        {
            continue;
        }

        const uint64_t clockHz = kEeTimerClockHz[timer.mode & kEeTimerModeClksMask];
        const uint64_t wholeSeconds = eeCycles / kEeClockHz;
        const uint64_t remainingCycles = eeCycles % kEeClockHz;
        const uint64_t scaled = remainingCycles * clockHz + timer.clockRemainder;
        const uint64_t ticks = wholeSeconds * clockHz + scaled / kEeClockHz;
        timer.clockRemainder = scaled % kEeClockHz;
        if (ticks == 0u)
        {
            continue;
        }]=]
    [=[    if (g_gifStatFqcDirty.load(std::memory_order_relaxed))
    {
        g_gifStatFqcDirty.store(false, std::memory_order_relaxed);
        constexpr uint32_t kGifStat = 0x10003020u;
        constexpr uint32_t kGifFqcMask = 0x1F000000u;
        auto gifStatIt = m_ioRegisters.find(kGifStat);
        if (gifStatIt != m_ioRegisters.end())
            gifStatIt->second &= ~kGifFqcMask;
    }

    uint32_t interruptMask = 0u;
    for (size_t index = 0; index < m_eeTimers.size(); ++index)
    {
        EeTimer &timer = m_eeTimers[index];
        if ((timer.mode & kEeTimerModeCue) == 0u)
        {
            continue;
        }

        const uint32_t clks = timer.mode & kEeTimerModeClksMask;
        uint64_t ticks = 0u;
        if (eeCycles < kEeClockHz)
        {
            if (clks == 0u)
            {
                ticks = eeCycles >> 1u;
                uint64_t rem = timer.clockRemainder + ((eeCycles & 1u) ? 147456000ull : 0ull);
                if (rem >= kEeClockHz) { rem -= kEeClockHz; ++ticks; }
                timer.clockRemainder = rem;
            }
            else if (clks == 1u)
            {
                ticks = eeCycles >> 5u;
                uint64_t rem = timer.clockRemainder + (eeCycles & 31u) * 9216000ull;
                if (rem >= kEeClockHz) { rem -= kEeClockHz; ++ticks; }
                timer.clockRemainder = rem;
            }
            else if (clks == 2u)
            {
                ticks = eeCycles >> 9u;
                uint64_t rem = timer.clockRemainder + (eeCycles & 511u) * 576000ull;
                if (rem >= kEeClockHz) { rem -= kEeClockHz; ++ticks; }
                timer.clockRemainder = rem;
            }
            else
            {
                const uint64_t scaled = eeCycles * 15734ull + timer.clockRemainder;
                if (scaled < kEeClockHz)
                {
                    timer.clockRemainder = scaled;
                    continue;
                }
                ticks = scaled / kEeClockHz;
                timer.clockRemainder = scaled % kEeClockHz;
            }
        }
        else
        {
            const uint64_t clockHz = kEeTimerClockHz[clks];
            const uint64_t wholeSeconds = eeCycles / kEeClockHz;
            const uint64_t remainingCycles = eeCycles % kEeClockHz;
            const uint64_t scaled = remainingCycles * clockHz + timer.clockRemainder;
            ticks = wholeSeconds * clockHz + scaled / kEeClockHz;
            timer.clockRemainder = scaled % kEeClockHz;
        }
        if (ticks == 0u)
        {
            continue;
        }]=]
    "division-free EE timer advance")
drakengard_replace_pinned(memory_real_status
    "        uint32_t &gifStat = m_ioRegisters[kGifStat];\n        gifStat = (gifStat & ~kGifFqcMask) | (observedGifQwc << 24u);"
    "        uint32_t &gifStat = m_ioRegisters[kGifStat];\n        gifStat = (gifStat & ~kGifFqcMask) | (observedGifQwc << 24u);\n        g_gifStatFqcDirty.store(true, std::memory_order_relaxed);"
    "mark GIF_STAT dirty on queue update")
drakengard_replace_pinned(memory_real_status
    [=[    if (m_gifArbiter)
        m_gifArbiter->submit(pathId, data, sizeBytes, path2DirectHl);
    else if (m_gifPacketCallback)
        m_gifPacketCallback(data, sizeBytes);

    if (m_gifArbiter && drainImmediately)
        m_gifArbiter->drain();]=]
    [=[    if (drainImmediately && (!m_gifArbiter || m_gifArbiter->empty()) && m_gifPacketCallback)
    {
        drakengard::GsGifPacketScope packetScope(unsigned(pathId), data, sizeBytes);
        drakengard::CaimGifConsumerScope caimPacket(data, sizeBytes);
        m_gifPacketCallback(data, sizeBytes);
        return;
    }

    if (m_gifArbiter)
        m_gifArbiter->submit(pathId, data, sizeBytes, path2DirectHl);
    else if (m_gifPacketCallback)
        m_gifPacketCallback(data, sizeBytes);

    if (m_gifArbiter && drainImmediately)
        m_gifArbiter->drain();]=]
    "zero-copy direct GIF submit when arbiter queue is empty")
include("${CMAKE_CURRENT_LIST_DIR}/caim_vif_trace.cmake")
drakengard_trace_caim_memory(memory_real_status)
include("${CMAKE_CURRENT_LIST_DIR}/gs_cpu_fifo.cmake")
drakengard_fifo_memory(memory_real_status)
file(CONFIGURE OUTPUT "${memory_file}"
    CONTENT "#include \"caim_vif_trace.h\"\n#include \"gs_production_metrics.h\"\n#include \"strict_device_error.h\"\n#include \"sif_diagnostic.h\"\n#include \"ipu_diagnostic.h\"\n#include \"iop_bridge.h\"\n#include \"empty_gif_chain.h\"\n#include \"dma_trace.h\"\n${memory_real_status}" @ONLY)
set_source_files_properties("${memory_file}" TARGET_DIRECTORY ps2_runtime PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/ps2xRuntime/src/lib")
get_target_property(runtime_sources ps2_runtime SOURCES)
list(FILTER runtime_sources EXCLUDE REGEX "/ps2_memory[.]cpp$")
set_property(TARGET ps2_runtime PROPERTY SOURCES "${runtime_sources}")
target_sources(ps2_runtime PRIVATE "${memory_file}")
