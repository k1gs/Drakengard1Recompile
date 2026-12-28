# Preserve the immutable vector zero register at the shared writeback boundary.
# FMAC normalization and flags happen before applyDest and remain untouched.
function(drakengard_prepare_micro_vf0 upstream_root output)
    if(NOT CMAKE_SCRIPT_MODE_FILE)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${upstream_root}/ps2xRuntime/src/lib/vu/ps2_vu1_core.cpp")
    endif()
    file(READ "${upstream_root}/ps2xRuntime/src/lib/vu/ps2_vu1_core.cpp" source)
    string(FIND "${source}" "void VU1Interpreter::applyDest(" begin)
    string(FIND "${source}" "void VU1Interpreter::applyDestAcc(" end)
    if(begin LESS 0 OR end LESS begin)
        message(FATAL_ERROR "Pinned micro VU writeback boundaries changed")
    endif()
    math(EXPR length "${end}-${begin}")
    string(SUBSTRING "${source}" ${begin} ${length} body)
    string(SHA256 digest "${body}")
    if(NOT digest STREQUAL "91ab01e16a37608b4ae003d2559e270f67febce30d63ae5b72b9f052f77f1abb")
        message(FATAL_ERROR "Unreviewed micro VU destination writeback body")
    endif()
    set(anchor "void VU1Interpreter::applyDest(float *dst, const float *result, uint8_t dest)\n{")
    string(REPLACE "${anchor}" "${anchor}\n    if (dst == m_state.vf[0]) {\n        drakengard::observeMicroVf0Discard(m_state.pc,dest,result,[this](uint32_t lower) { return vfReadLanes(decodeLowerUsage(lower),0u); });\n        return;\n    }" prepared "${source}")
    if(prepared STREQUAL source)
        message(FATAL_ERROR "Pinned micro VU destination writeback changed")
    endif()
    set(anchor "    m_activeVuData = vuData;")
    string(REPLACE "${anchor}" "    const drakengard::NativePhaseTime timing(drakengard::vu1WallNanoseconds, m_unit == Unit::VU1);\n    const auto vifWork = drakengard::Vif1WorkTime::vuRun(m_unit == Unit::VU1, m_cycle);\n    drakengard::MicroVf0RunScope vf0Scope(static_cast<unsigned>(m_unit),vuCode,codeSize);\n${anchor}" next "${prepared}")
    if(next STREQUAL prepared)
        message(FATAL_ERROR "Pinned micro VU run entry changed")
    endif()
    set(prepared "${next}")
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/pinned_patch.cmake")
    drakengard_replace_pinned(prepared
        [=[    while (m_cycle < budgetEnd && !m_stopRequested)
    {
        commitReadyPipelines();]=]
        [=[    // Settle the current cycle once on entry. Every subsequent pair
    // reaches its boundary through advanceOneCycle(), which commits pipelines
    // before PATH1 can read the newly visible VU memory.
    if (m_cycle < budgetEnd && !m_stopRequested)
        commitReadyPipelines();
    while (m_cycle < budgetEnd && !m_stopRequested)
    {]=]
        "micro VU instruction boundary commit")
    drakengard_replace_pinned(prepared
        [=[        for (uint32_t reg = 1; reg < m_viReady.size(); ++reg)
        {
            if ((usage->viRead & (1u << reg)) != 0u)
                ready = std::max(ready, m_viReady[reg]);
        }]=]
        [=[        for (uint32_t reads = usage->viRead & 0xfffeu; reads != 0u; reads &= reads - 1u)
            ready = std::max(ready, m_viReady[std::countr_zero(reads)]);]=]
        "micro VU integer dependency reads")
    drakengard_replace_pinned(prepared
        [=[    for (uint32_t reg = 1; reg < m_viReady.size(); ++reg)
    {
        if ((decoded.lowerUsage.viWrite & (1u << reg)) != 0u)
            m_viReady[reg] = m_cycle + (decoded.lowerUsage.viLatency != 0u ? decoded.lowerUsage.viLatency : decoded.lowerUsage.latency);
    }]=]
        [=[    const auto viLatency = decoded.lowerUsage.viLatency != 0u
                               ? decoded.lowerUsage.viLatency : decoded.lowerUsage.latency;
    for (uint32_t writes = decoded.lowerUsage.viWrite & 0xfffeu; writes != 0u; writes &= writes - 1u)
        m_viReady[std::countr_zero(writes)] = m_cycle + viLatency;]=]
        "micro VU integer dependency writes")
    drakengard_replace_pinned(prepared
        [=[        uint8_t writtenVi = 0u;
        int32_t oldVi = 0;
        for (uint32_t reg = 1; reg < 16u; ++reg)
        {
            if ((decoded.lowerUsage.viWrite & (1u << reg)) != 0u)
            {
                writtenVi = static_cast<uint8_t>(reg);
                oldVi = m_state.vi[reg];
                break;
            }
        }]=]
        [=[        // VI0 is immutable. Preserve the first writable destination in mask order.
        const uint32_t viWrites = decoded.lowerUsage.viWrite & 0xfffeu;
        const auto writtenVi = static_cast<uint8_t>(viWrites ? std::countr_zero(viWrites) : 0u);
        const int32_t oldVi = writtenVi ? m_state.vi[writtenVi] : 0;]=]
        "micro VU integer writeback destination")
    set(anchor "execLower(decoded.lower, vuData, dataSize, gs, memory, decoded.upper);")
    string(REGEX MATCHALL "execLower\\(decoded[.]lower, vuData, dataSize, gs, memory, decoded[.]upper\\)" calls "${prepared}")
    list(LENGTH calls count)
    if(NOT count EQUAL 2)
        message(FATAL_ERROR "Pinned micro VU lower dispatch changed")
    endif()
    string(REPLACE "${anchor}" "{ drakengard::MicroVf0LowerScope vf0Phase; ${anchor} }" prepared "${prepared}")
    set(anchor "    if (m_activeMemory)\n        m_activeMemory->submitGifPacket(GifPathId::Path1, m_xgkick.packet.data(), m_xgkick.totalBytes);")
    string(REPLACE "${anchor}"
        "    const drakengard::NativePhaseTime timing(drakengard::xgkickWallNanoseconds);\n    drakengard::caimVifTrace.kick(m_state.pc,m_xgkick.sourceAddress,m_xgkick.packet.data(),m_xgkick.totalBytes);\n    drakengard::GsKickOfferScope kickOrigin(m_xgkick.packet.data(),m_xgkick.totalBytes,{true,m_state.pc,m_xgkick.sourceAddress,m_xgkick.totalBytes,m_xgkick.issueCycle,m_cycle});\n${anchor}"
        next "${prepared}")
    if(next STREQUAL prepared)
        message(FATAL_ERROR "Pinned XGKICK submit boundary changed")
    endif()
    drakengard_replace_pinned(next "    m_xgkick = {};\n    m_vfReady = {};"
        "    drakengard::resetVuKickProgress(m_xgkick);\n    m_vfReady = {};" "VU1 scheduler XGKICK reset")
    drakengard_replace_pinned(next "    m_xgkick = {};\n    m_xgkick.active = true;"
        "    drakengard::resetVuKickProgress(m_xgkick);\n    m_xgkick.active = true;" "VU1 XGKICK issue reset")
    drakengard_replace_pinned(next
        [=[        for (uint32_t i = 0; i < 16u; ++i)
        {
            const uint32_t source = (m_xgkick.sourceAddress + m_xgkick.copiedBytes + i) % m_activeVuDataSize;
            m_xgkick.packet[m_xgkick.copiedBytes + i] = m_activeVuData[source];
        }]=]
        [=[        drakengard::copyVuKickQword(m_xgkick.packet.data() + qwordOffset, m_activeVuData,
                                    m_activeVuDataSize, m_xgkick.sourceAddress + qwordOffset);]=]
        "VU1 XGKICK single-cycle qword read")
    if(ARGC GREATER 2)
        include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/vu_vf_write_slots.cmake")
        include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/vu_flag_slots.cmake")
        drakengard_prepare_vu_writeback_header("${upstream_root}" "${ARGV2}")
        drakengard_adapt_vf_write_slots(next)
        drakengard_adapt_pending_write_slots(next)
        drakengard_adapt_flag_slots(next)
    endif()
    drakengard_replace_pinned(next
        [=[        if ((flags & 0x1u) != 0u)
            mac |= lane;
        if ((flags & 0x2u) != 0u)
            mac |= static_cast<uint32_t>(lane) << 4;
        if ((flags & 0x4u) != 0u)
            mac |= static_cast<uint32_t>(lane) << 8;
        if ((flags & 0x8u) != 0u)
            mac |= static_cast<uint32_t>(lane) << 12;
        status |= flags;]=]
        [=[        mac |= static_cast<uint32_t>(drakengard::kVuMacSpread[flags & 0xFu]) << (3u - component);
        status |= flags;]=]
        "VU1 FMAC mac flag spread lookup")
    drakengard_replace_pinned(next
        [=[void VU1Interpreter::applyFmacDest(float *dst, float *result, uint8_t dest)
{
    uint8_t laneFlags[4]{};
    normalizeFmacResult(result, dest, laneFlags);
    updateFmacFlags(laneFlags, dest, calculateFmacProductSticky(dest));
    applyDest(dst, result, dest);
}

void VU1Interpreter::applyFmacDestAcc(float *result, uint8_t dest)
{
    uint8_t laneFlags[4]{};
    normalizeFmacResult(result, dest, laneFlags);
    updateFmacFlags(laneFlags, dest, calculateFmacProductSticky(dest));
    applyDestAcc(result, dest);
}]=]
        [=[void VU1Interpreter::applyFmacDest(float *dst, float *result, uint8_t dest)
{
    if (dest != 0u) {
        uint8_t laneFlags[4]{};
        uint32_t extraSticky = 0u;
        drakengard::evaluateVuFmacFlags(
            m_currentUpperInstruction, m_state, result, dest, laneFlags, extraSticky,
            [&](uint32_t c) {
                long double exactResult = 0.0L;
                if (calculateFmacExactResult(c, exactResult)) {
                    laneFlags[c] = normalizeFmacExactResult(result[c], exactResult);
                } else {
                    uint32_t flags = 0u;
                    result[c] = normalizeResult(result[c], flags);
                    laneFlags[c] = static_cast<uint8_t>(flags);
                }
            },
            [&](float &prod, long double exactProd) {
                return normalizeFmacExactResult(prod, exactProd);
            },
            [&]() {
                normalizeFmacResult(result, dest, laneFlags);
                extraSticky = calculateFmacProductSticky(dest);
            });
        updateFmacFlags(laneFlags, dest, extraSticky);
    }
    applyDest(dst, result, dest);
}

void VU1Interpreter::applyFmacDestAcc(float *result, uint8_t dest)
{
    if (dest != 0u) {
        uint8_t laneFlags[4]{};
        uint32_t extraSticky = 0u;
        drakengard::evaluateVuFmacFlags(
            m_currentUpperInstruction, m_state, result, dest, laneFlags, extraSticky,
            [&](uint32_t c) {
                long double exactResult = 0.0L;
                if (calculateFmacExactResult(c, exactResult)) {
                    laneFlags[c] = normalizeFmacExactResult(result[c], exactResult);
                } else {
                    uint32_t flags = 0u;
                    result[c] = normalizeResult(result[c], flags);
                    laneFlags[c] = static_cast<uint8_t>(flags);
                }
            },
            [&](float &prod, long double exactProd) {
                return normalizeFmacExactResult(prod, exactProd);
            },
            [&]() {
                normalizeFmacResult(result, dest, laneFlags);
                extraSticky = calculateFmacProductSticky(dest);
            });
        updateFmacFlags(laneFlags, dest, extraSticky);
    }
    applyDestAcc(result, dest);
}]=]
        "VU1 FMAC fast flag path")
    drakengard_replace_pinned(next
        [=[    if (m_cycle < budgetEnd && !m_stopRequested)
        commitReadyPipelines();
    while (m_cycle < budgetEnd && !m_stopRequested)
    {
        if (m_state.pc + 8u > codeSize)
            break;

        const DecodedInstructionPair decoded = getDecodedInstructionPairForPc(vuCode, codeSize, memory, m_state.pc);]=]
        [=[    const bool useCodeCache = memory != nullptr &&
        ((m_unit == Unit::VU1 && vuCode == memory->getVU1Code()) ||
         (m_unit == Unit::VU0 && vuCode == memory->getVU0Code()));
    if (useCodeCache) {
        const uint64_t generation = m_unit == Unit::VU1 ? memory->getVU1CodeGeneration() : memory->getVU0CodeGeneration();
        if (!m_decodedCodeCacheValid || m_cachedVuCode != vuCode || m_cachedMemory != memory ||
            m_cachedCodeSize != codeSize || m_cachedCodeGeneration != generation) {
            rebuildDecodedCodeCache(vuCode, codeSize, memory, generation);
        }
    }
    while (m_cycle < budgetEnd && !m_stopRequested)
    {
        if (m_state.pc + 8u > codeSize)
            break;

        DecodedInstructionPair uncachedDecoded;
        const DecodedInstructionPair &decoded =
            (useCodeCache && (m_state.pc & 7u) == 0u && (m_state.pc >> 3) < kMaxDecodedPairs)
                ? m_decodedCodeCache[m_state.pc >> 3]
                : (uncachedDecoded = decodeInstructionPair(vuCode, m_state.pc));]=]
        "VU1 hoist decoded code cache validation out of run loop")
    drakengard_replace_pinned(next
        [=[        float oldUpperVf[4]{};
        float newUpperVf[4]{};
        float oldLowerVf[4]{};
        float newLowerVf[4]{};
        float oldAcc[4]{};
        float newAcc[4]{};]=]
        [=[        float oldUpperVf[4];
        float newUpperVf[4];
        float oldLowerVf[4];
        float newLowerVf[4];
        float oldAcc[4];
        float newAcc[4];]=]
        "VU1 avoid zero-initializing unused run-loop backup vectors")
    drakengard_replace_pinned(next
        [=[    for (ScalarPipelineEntry &entry : m_efu)
    {
        if (entry.valid && entry.readyCycle <= m_cycle)
        {
            m_state.p = entry.value;
            entry = {};
        }
    }]=]
        [=[    if (m_efu[0].valid && m_efu[0].readyCycle <= m_cycle)
    {
        m_state.p = m_efu[0].value;
        m_efu[0] = {};
    }
    if (m_efu[1].valid && m_efu[1].readyCycle <= m_cycle)
    {
        m_state.p = m_efu[1].value;
        m_efu[1] = {};
    }]=]
        "VU1 unroll 2-entry EFU commit")
    drakengard_replace_pinned(next
        [=[        if (m_activeVuData && store.address + 16u <= m_activeVuDataSize)
        {
            uint32_t oldWords[4]{};
            std::memcpy(oldWords, m_activeVuData + store.address, sizeof(oldWords));
            for (uint32_t component = 0; component < 4u; ++component)
            {
                if ((store.laneMask & laneForComponent(component)) != 0u)
                    oldWords[component] = store.words[component];
            }
            std::memcpy(m_activeVuData + store.address, oldWords, sizeof(oldWords));
        }]=]
        [=[        if (m_activeVuData && store.address + 16u <= m_activeVuDataSize)
        {
            if (store.laneMask == 0xFu)
            {
                std::memcpy(m_activeVuData + store.address, store.words.data(), 16u);
            }
            else
            {
                uint32_t oldWords[4];
                std::memcpy(oldWords, m_activeVuData + store.address, sizeof(oldWords));
                if (store.laneMask & 0x8u) oldWords[0] = store.words[0];
                if (store.laneMask & 0x4u) oldWords[1] = store.words[1];
                if (store.laneMask & 0x2u) oldWords[2] = store.words[2];
                if (store.laneMask & 0x1u) oldWords[3] = store.words[3];
                std::memcpy(m_activeVuData + store.address, oldWords, sizeof(oldWords));
            }
        }]=]
        "VU1 fast 16-byte store commit")
    drakengard_replace_pinned(next
        [=[        for (uint32_t component = 0; component < 4u; ++component)
        {
            if ((write.laneMask & laneForComponent(component)) != 0u &&
                m_vfLatestWrite[write.reg][component] == write.sequence)
            {
                m_state.vf[write.reg][component] = write.value[component];
            }
        }]=]
        [=[        float* dstVf = m_state.vf[write.reg];
        const auto& latest = m_vfLatestWrite[write.reg];
        const uint8_t mask = write.laneMask;
        const uint64_t seq = write.sequence;
        if ((mask & 0x8u) != 0u && latest[0] == seq) dstVf[0] = write.value[0];
        if ((mask & 0x4u) != 0u && latest[1] == seq) dstVf[1] = write.value[1];
        if ((mask & 0x2u) != 0u && latest[2] == seq) dstVf[2] = write.value[2];
        if ((mask & 0x1u) != 0u && latest[3] == seq) dstVf[3] = write.value[3];]=]
        "VU1 unroll VF write commit")
    drakengard_replace_pinned(next
        [=[        for (uint32_t component = 0; component < 4u; ++component)
        {
            if ((write.laneMask & laneForComponent(component)) != 0u &&
                m_accLatestWrite[component] == write.sequence)
            {
                m_state.acc[component] = write.value[component];
            }
        }]=]
        [=[        const uint8_t mask = write.laneMask;
        const uint64_t seq = write.sequence;
        if ((mask & 0x8u) != 0u && m_accLatestWrite[0] == seq) m_state.acc[0] = write.value[0];
        if ((mask & 0x4u) != 0u && m_accLatestWrite[1] == seq) m_state.acc[1] = write.value[1];
        if ((mask & 0x2u) != 0u && m_accLatestWrite[2] == seq) m_state.acc[2] = write.value[2];
        if ((mask & 0x1u) != 0u && m_accLatestWrite[3] == seq) m_state.acc[3] = write.value[3];]=]
        "VU1 unroll ACC write commit")
    drakengard_replace_pinned(next
        [=[    uint64_t ready = m_cycle;
    const InstructionUsage *usages[2] = {
        &decoded.upperUsage,
        &decoded.lowerUsage};
    for (const InstructionUsage *usage : usages)
    {
        if (!usage)
            continue;
        for (uint32_t index = 0; index < usage->vfReadCount; ++index)
        {
            const VfAccess &access = usage->vfRead[index];
            for (uint32_t component = 0; component < 4u; ++component)
            {
                if ((access.lanes & laneForComponent(component)) != 0u)
                    ready = std::max(ready, m_vfReady[access.reg][component]);
            }
        }
        for (uint32_t reads = usage->viRead & 0xfffeu; reads != 0u; reads &= reads - 1u)
            ready = std::max(ready, m_viReady[std::countr_zero(reads)]);
        for (uint32_t component = 0; component < 4u; ++component)
        {
            if ((usage->accRead & laneForComponent(component)) != 0u)
                ready = std::max(ready, m_accReady[component]);
        }
    }]=]
        [=[    uint64_t ready = m_cycle;
    const auto checkUsage = [&](const InstructionUsage &usage) noexcept {
        if (m_vfWriteSlots != 0u) {
            for (uint32_t index = 0; index < usage.vfReadCount; ++index)
            {
                const VfAccess &access = usage.vfRead[index];
                const auto& vfReady = m_vfReady[access.reg];
                const uint8_t lanes = access.lanes;
                if (lanes == 0xFu) {
                    const uint64_t m01 = vfReady[0] > vfReady[1] ? vfReady[0] : vfReady[1];
                    const uint64_t m23 = vfReady[2] > vfReady[3] ? vfReady[2] : vfReady[3];
                    const uint64_t m = m01 > m23 ? m01 : m23;
                    if (m > ready) ready = m;
                } else {
                    if ((lanes & 0x8u) != 0u && vfReady[0] > ready) ready = vfReady[0];
                    if ((lanes & 0x4u) != 0u && vfReady[1] > ready) ready = vfReady[1];
                    if ((lanes & 0x2u) != 0u && vfReady[2] > ready) ready = vfReady[2];
                    if ((lanes & 0x1u) != 0u && vfReady[3] > ready) ready = vfReady[3];
                }
            }
        }
        if (m_viWriteSlots != 0u) {
            for (uint32_t reads = usage.viRead & 0xfffeu; reads != 0u; reads &= reads - 1u) {
                const uint64_t r = m_viReady[std::countr_zero(reads)];
                if (r > ready) ready = r;
            }
        }
        if (m_accWriteSlots != 0u) {
            if (const uint8_t accRead = usage.accRead) {
                if ((accRead & 0x8u) != 0u && m_accReady[0] > ready) ready = m_accReady[0];
                if ((accRead & 0x4u) != 0u && m_accReady[1] > ready) ready = m_accReady[1];
                if ((accRead & 0x2u) != 0u && m_accReady[2] > ready) ready = m_accReady[2];
                if ((accRead & 0x1u) != 0u && m_accReady[3] > ready) ready = m_accReady[3];
            }
        }
    };
    checkUsage(decoded.upperUsage);
    checkUsage(decoded.lowerUsage);]=]
        "VU1 unroll calculatePairReadyCycle")
    drakengard_replace_pinned(next
        [=[void VU1Interpreter::advanceOneCycle()
{
    ++m_cycle;
    m_state.cycles = m_cycle;
    // LSU commits become visible at the cycle boundary before PATH1 consumes
    // its next qword from VU memory.
    commitReadyPipelines();
    progressXgkick();
}]=]
        [=[void VU1Interpreter::advanceOneCycle()
{
    ++m_cycle;
    m_state.cycles = m_cycle;
    // LSU commits become visible at the cycle boundary before PATH1 consumes
    // its next qword from VU memory.
    if ((m_flagSlots | m_storeSlots | m_vfWriteSlots | m_viWriteSlots | m_accWriteSlots) != 0u ||
        m_fdiv.valid || m_efu[0].valid || m_efu[1].valid)
        commitReadyPipelines();
    if (m_xgkick.active)
        progressXgkick();
}]=]
        "VU1 guard idle advanceOneCycle")
    drakengard_replace_pinned(next
        [=[        uint64_t readyCycle = calculatePairReadyCycle(decoded);
        while (readyCycle > m_cycle)
        {
            if (readyCycle >= budgetEnd)
            {
                advanceTo(budgetEnd);
                break;
            }
            advanceTo(readyCycle);
            readyCycle = calculatePairReadyCycle(decoded);
        }
        if (m_cycle >= budgetEnd)
            break;

        // VI0 is immutable. Preserve the first writable destination in mask order.
        const uint32_t viWrites = decoded.lowerUsage.viWrite & 0xfffeu;
        const auto writtenVi = static_cast<uint8_t>(viWrites ? std::countr_zero(viWrites) : 0u);
        const int32_t oldVi = writtenVi ? m_state.vi[writtenVi] : 0;

        const VfAccess upperWrite = decoded.upperUsage.vfWrite;
        const VfAccess lowerWrite = decoded.lowerUsage.vfWrite;
        const bool hasUpperWrite = upperWrite.reg != 0u;
        const bool hasLowerWrite = lowerWrite.reg != 0u && decoded.suppressedLowerVf != lowerWrite.reg;
        const bool hasDistinctLowerWrite = hasLowerWrite && (!hasUpperWrite || lowerWrite.reg != upperWrite.reg);
        float oldUpperVf[4];
        float newUpperVf[4];
        float oldLowerVf[4];
        float newLowerVf[4];
        float oldAcc[4];
        float newAcc[4];
        if (hasUpperWrite)
            std::memcpy(oldUpperVf, m_state.vf[upperWrite.reg], sizeof(oldUpperVf));
        if (hasDistinctLowerWrite)
            std::memcpy(oldLowerVf, m_state.vf[lowerWrite.reg], sizeof(oldLowerVf));
        if (decoded.upperUsage.accWrite != 0u)
            std::memcpy(oldAcc, m_state.acc, sizeof(oldAcc));

        if (decoded.iBit)
        {
            execUpper(decoded.upper);
            float immediate = 0.0f;
            std::memcpy(&immediate, &decoded.lower, sizeof(immediate));
            m_state.i = normalizeOperand(immediate);
        }
        else if (decoded.upperVfShadowReg != 0u)
        {
            float oldVf[4]{};
            float upperVf[4]{};
            std::memcpy(oldVf,
                        m_state.vf[decoded.upperVfShadowReg],
                        sizeof(oldVf));
            execUpper(decoded.upper);
            std::memcpy(upperVf,
                        m_state.vf[decoded.upperVfShadowReg],
                        sizeof(upperVf));
            std::memcpy(m_state.vf[decoded.upperVfShadowReg],
                        oldVf,
                        sizeof(oldVf));
            { drakengard::MicroVf0LowerScope vf0Phase; execLower(decoded.lower, vuData, dataSize, gs, memory, decoded.upper); }
            std::memcpy(m_state.vf[decoded.upperVfShadowReg],
                        upperVf,
                        sizeof(upperVf));
        }
        else
        {
            execUpper(decoded.upper);
            { drakengard::MicroVf0LowerScope vf0Phase; execLower(decoded.lower, vuData, dataSize, gs, memory, decoded.upper); }
        }

        m_viBranchBackupValid = false;

        if (hasUpperWrite)
        {
            std::memcpy(newUpperVf, m_state.vf[upperWrite.reg], sizeof(newUpperVf));
            std::memcpy(m_state.vf[upperWrite.reg], oldUpperVf, sizeof(oldUpperVf));
            const uint32_t latency =
                decoded.upperUsage.vfLatency != 0u
                    ? decoded.upperUsage.vfLatency
                    : decoded.upperUsage.latency;
            queueVfWrite(upperWrite.reg, upperWrite.lanes, newUpperVf, latency);
        }
        if (hasDistinctLowerWrite)
        {
            std::memcpy(newLowerVf, m_state.vf[lowerWrite.reg], sizeof(newLowerVf));
            std::memcpy(m_state.vf[lowerWrite.reg], oldLowerVf, sizeof(oldLowerVf));
            const uint32_t latency = decoded.lowerUsage.vfLatency != 0u
                                         ? decoded.lowerUsage.vfLatency
                                         : decoded.lowerUsage.latency;
            queueVfWrite(lowerWrite.reg, lowerWrite.lanes, newLowerVf, latency);
        }
        if (decoded.upperUsage.accWrite != 0u)
        {
            std::memcpy(newAcc, m_state.acc, sizeof(newAcc));
            std::memcpy(m_state.acc, oldAcc, sizeof(oldAcc));
            // ACC is forwarded to the next upper instruction. Its arithmetic
            // flags still use the normal four-cycle FMAC timeline.
            queueAccWrite(decoded.upperUsage.accWrite, newAcc,
                          kAccForwardLatency);
        }
        if (writtenVi != 0u)
        {
            const int32_t newVi = m_state.vi[writtenVi];
            m_state.vi[writtenVi] = oldVi;
            const uint32_t latency =
                decoded.lowerUsage.viLatency != 0u
                    ? decoded.lowerUsage.viLatency
                    : decoded.lowerUsage.latency;
            queueViWrite(writtenVi, newVi, latency);
        }]=]
        [=[        uint64_t readyCycle =
            ((m_vfWriteSlots | m_viWriteSlots | m_accWriteSlots) == 0u && !m_fdiv.valid && !m_xgkick.active &&
             decoded.lowerUsage.pipeline != PipelineEfu && !decoded.lowerUsage.waitP)
                ? m_cycle
                : calculatePairReadyCycle(decoded);
        while (readyCycle > m_cycle)
        {
            if (readyCycle >= budgetEnd)
            {
                advanceTo(budgetEnd);
                break;
            }
            advanceTo(readyCycle);
            readyCycle = calculatePairReadyCycle(decoded);
        }
        if (m_cycle >= budgetEnd)
            break;

        // VI0 is immutable. Preserve the first writable destination in mask order.
        const uint32_t viWrites = decoded.lowerUsage.viWrite & 0xfffeu;
        const auto writtenVi = static_cast<uint8_t>(viWrites ? std::countr_zero(viWrites) : 0u);
        const uint32_t viLatency =
            decoded.lowerUsage.viLatency != 0u ? decoded.lowerUsage.viLatency : decoded.lowerUsage.latency;
        const bool deferViWrite = writtenVi != 0u && (viLatency > 1u || m_viWriteSlots != 0u);
        const int32_t oldVi = (writtenVi && (deferViWrite || decoded.lowerUsage.delaysNextBranchRead))
                                  ? m_state.vi[writtenVi]
                                  : 0;

        const VfAccess upperWrite = decoded.upperUsage.vfWrite;
        const VfAccess lowerWrite = decoded.lowerUsage.vfWrite;
        const bool hasUpperWrite = upperWrite.reg != 0u;
        const bool hasLowerWrite = lowerWrite.reg != 0u && decoded.suppressedLowerVf != lowerWrite.reg;
        const bool hasDistinctLowerWrite = hasLowerWrite && (!hasUpperWrite || lowerWrite.reg != upperWrite.reg);
        const uint32_t lowerLatency =
            decoded.lowerUsage.vfLatency != 0u ? decoded.lowerUsage.vfLatency : decoded.lowerUsage.latency;
        const bool deferLowerVfWrite = hasDistinctLowerWrite && (lowerLatency > 1u || m_vfWriteSlots != 0u);
        const bool deferAccWrite = decoded.upperUsage.accWrite != 0u && m_accWriteSlots != 0u;
        float oldUpperVf[4];
        float newUpperVf[4];
        float oldLowerVf[4];
        float newLowerVf[4];
        float oldAcc[4];
        float newAcc[4];
        if (hasUpperWrite)
            std::memcpy(oldUpperVf, m_state.vf[upperWrite.reg], sizeof(oldUpperVf));
        if (deferLowerVfWrite)
            std::memcpy(oldLowerVf, m_state.vf[lowerWrite.reg], sizeof(oldLowerVf));
        if (deferAccWrite)
            std::memcpy(oldAcc, m_state.acc, sizeof(oldAcc));

        const uint8_t upperOp = static_cast<uint8_t>(decoded.upper & 0x3Fu);
        const uint8_t upperSpecial = static_cast<uint8_t>((decoded.upper & 3u) | ((decoded.upper >> 4) & 0x7Cu));
        const bool upperIsNop = upperOp >= 0x3Cu && (upperSpecial == 0x2Fu || upperSpecial == 0x30u);
        const bool lowerIsNop = decoded.lower == 0x8000033Cu;

        if (decoded.iBit)
        {
            if (!upperIsNop)
                execUpper(decoded.upper);
            float immediate = 0.0f;
            std::memcpy(&immediate, &decoded.lower, sizeof(immediate));
            m_state.i = normalizeOperand(immediate);
        }
        else if (decoded.upperVfShadowReg != 0u)
        {
            float oldVf[4]{};
            float upperVf[4]{};
            std::memcpy(oldVf,
                        m_state.vf[decoded.upperVfShadowReg],
                        sizeof(oldVf));
            if (!upperIsNop)
                execUpper(decoded.upper);
            std::memcpy(upperVf,
                        m_state.vf[decoded.upperVfShadowReg],
                        sizeof(upperVf));
            std::memcpy(m_state.vf[decoded.upperVfShadowReg],
                        oldVf,
                        sizeof(oldVf));
            if (!lowerIsNop)
                { drakengard::MicroVf0LowerScope vf0Phase; execLower(decoded.lower, vuData, dataSize, gs, memory, decoded.upper); }
            std::memcpy(m_state.vf[decoded.upperVfShadowReg],
                        upperVf,
                        sizeof(upperVf));
        }
        else
        {
            if (!upperIsNop)
                execUpper(decoded.upper);
            if (!lowerIsNop)
                { drakengard::MicroVf0LowerScope vf0Phase; execLower(decoded.lower, vuData, dataSize, gs, memory, decoded.upper); }
        }

        m_viBranchBackupValid = false;

        if (hasUpperWrite)
        {
            std::memcpy(newUpperVf, m_state.vf[upperWrite.reg], sizeof(newUpperVf));
            std::memcpy(m_state.vf[upperWrite.reg], oldUpperVf, sizeof(oldUpperVf));
            const uint32_t latency =
                decoded.upperUsage.vfLatency != 0u
                    ? decoded.upperUsage.vfLatency
                    : decoded.upperUsage.latency;
            queueVfWrite(upperWrite.reg, upperWrite.lanes, newUpperVf, latency);
        }
        if (deferLowerVfWrite)
        {
            std::memcpy(newLowerVf, m_state.vf[lowerWrite.reg], sizeof(newLowerVf));
            std::memcpy(m_state.vf[lowerWrite.reg], oldLowerVf, sizeof(oldLowerVf));
            queueVfWrite(lowerWrite.reg, lowerWrite.lanes, newLowerVf, lowerLatency);
        }
        if (deferAccWrite)
        {
            std::memcpy(newAcc, m_state.acc, sizeof(newAcc));
            std::memcpy(m_state.acc, oldAcc, sizeof(oldAcc));
            // ACC is forwarded to the next upper instruction. Its arithmetic
            // flags still use the normal four-cycle FMAC timeline.
            queueAccWrite(decoded.upperUsage.accWrite, newAcc,
                          kAccForwardLatency);
        }
        if (deferViWrite)
        {
            const int32_t newVi = m_state.vi[writtenVi];
            m_state.vi[writtenVi] = oldVi;
            queueViWrite(writtenVi, newVi, viLatency);
        }
        else if (writtenVi != 0u)
        {
            m_state.vi[writtenVi] = static_cast<int16_t>(m_state.vi[writtenVi]);
        }]=]
        "VU1 NOP skip and zero-copy latency-1 commit")
    drakengard_replace_pinned(next
        [=[        for (uint32_t component = 0; component < 4u; ++component)
        {
            if ((lowerWrite.lanes & laneForComponent(component)) != 0u)
                m_vfReady[lowerWrite.reg][component] = m_cycle + latency;
        }]=]
        [=[        const uint64_t readyAt = m_cycle + latency;
        auto& dstReady = m_vfReady[lowerWrite.reg];
        if (lowerWrite.lanes & 0x8u) dstReady[0] = readyAt;
        if (lowerWrite.lanes & 0x4u) dstReady[1] = readyAt;
        if (lowerWrite.lanes & 0x2u) dstReady[2] = readyAt;
        if (lowerWrite.lanes & 0x1u) dstReady[3] = readyAt;]=]
        "VU1 unroll lower markPairWrites")
    drakengard_replace_pinned(next
        [=[        for (uint32_t component = 0; component < 4u; ++component)
        {
            if ((upperWrite.lanes & laneForComponent(component)) != 0u)
                m_vfReady[upperWrite.reg][component] = m_cycle + latency;
        }]=]
        [=[        const uint64_t readyAt = m_cycle + latency;
        auto& dstReady = m_vfReady[upperWrite.reg];
        if (upperWrite.lanes & 0x8u) dstReady[0] = readyAt;
        if (upperWrite.lanes & 0x4u) dstReady[1] = readyAt;
        if (upperWrite.lanes & 0x2u) dstReady[2] = readyAt;
        if (upperWrite.lanes & 0x1u) dstReady[3] = readyAt;]=]
        "VU1 unroll upper markPairWrites")
    drakengard_replace_pinned(next
        [=[    for (uint32_t component = 0; component < 4u; ++component)
    {
        if ((decoded.upperUsage.accWrite & laneForComponent(component)) != 0u)
            m_accReady[component] = m_cycle + kAccForwardLatency;
    }]=]
        [=[    if (const uint8_t accW = decoded.upperUsage.accWrite) {
        const uint64_t accReadyAt = m_cycle + kAccForwardLatency;
        if (accW & 0x8u) m_accReady[0] = accReadyAt;
        if (accW & 0x4u) m_accReady[1] = accReadyAt;
        if (accW & 0x2u) m_accReady[2] = accReadyAt;
        if (accW & 0x1u) m_accReady[3] = accReadyAt;
    }]=]
        "VU1 unroll ACC markPairWrites")
    # Early JIT returns must not leak the interpreter's rounding mode.
    set(rounding [=[    const int previousRoundingMode = std::fegetround();
    const bool useVuRounding = std::fesetround(FE_TOWARDZERO) == 0;]=])
    drakengard_replace_pinned(next "${rounding}" "" "VU interpreter rounding prologue")
    drakengard_replace_pinned(next "    if (useCodeCache) {"
        "${rounding}\n    if (useCodeCache) {" "rounding after JIT dispatch")
    drakengard_replace_pinned(next
        [=[    const bool useCodeCache = memory != nullptr &&
        ((m_unit == Unit::VU1 && vuCode == memory->getVU1Code()) ||
         (m_unit == Unit::VU0 && vuCode == memory->getVU0Code()));]=]
        [=[    const bool useCodeCache = memory != nullptr &&
        ((m_unit == Unit::VU1 && vuCode == memory->getVU1Code()) ||
         (m_unit == Unit::VU0 && vuCode == memory->getVU0Code()));
    if (m_cycle < budgetEnd && !m_stopRequested)
        commitReadyPipelines();
#if DRAKENGARD_VU1_JIT_SUPPORTED
    if (vu1JitEnabled() && m_unit == Unit::VU1 && useCodeCache &&
        !drakengard::microVf0TraceActive && !m_stopRequested &&
        !m_state.dBitEnabled && !m_state.tBitEnabled &&
        !m_state.ebit && !m_state.haltAfterDelaySlot && !m_state.branchPending &&
        (m_flagSlots | m_storeSlots | m_vfWriteSlots | m_viWriteSlots | m_accWriteSlots) == 0u &&
        !m_fdiv.valid && !m_efu[0].valid && !m_efu[1].valid && !m_xgkick.active &&
        (m_state.pc & 7u) == 0u && m_state.pc < codeSize && maxCycles > 0u &&
        dataSize >= 16u && (dataSize & (dataSize - 1u)) == 0u &&
        (codeSize & (codeSize - 1u)) == 0u)
    {
        const uint64_t generation = memory->getVU1CodeGeneration();
        auto* jentry = g_vuJitCache[1].getOrCompile(vuCode, codeSize, generation);
        if (jentry && !jentry->compileFailed && jentry->program.valid) {
            auto& jprog = jentry->program;
            VuJitHostBridge bridge{memory, &gs, m_cycle};
            drakengard::VuJitContext jctx;
            jctx.state = &m_state;
            jctx.vuData = vuData;
            jctx.dataMask = dataSize - 1u;
            jctx.codeMask = codeSize - 1u;
            jctx.remainingCycles = static_cast<int64_t>(budgetEnd - m_cycle);
            jctx.cyclesExecuted = 0;
            jctx.interpreter = &bridge;
            jctx.jumpTable = jprog.jumpTable.data();
            jctx.jumpTableCount = jprog.pairCount;
            jctx.fnXgkick = &vu1JitXgkickCallback;
            jctx.fnDiv = &drakengard::vuJitHelperDiv;
            jctx.fnSqrt = &drakengard::vuJitHelperSqrt;
            jctx.fnRsqrt = &drakengard::vuJitHelperRsqrt;
            jctx.fnFtoi = &drakengard::vuJitHelperFtoi;
            jctx.fnClip = &drakengard::vuJitHelperClip;

            jprog.entry(&jctx, m_state.pc >> 3);

            m_state.pc = jctx.exitPc;
            m_cycle += jctx.cyclesExecuted;
            m_state.cycles = m_cycle;
            m_state.vf[0][0] = 0.0f;
            m_state.vf[0][1] = 0.0f;
            m_state.vf[0][2] = 0.0f;
            m_state.vf[0][3] = 1.0f;
            m_state.vi[0] = 0;

            if (jctx.exitReason == drakengard::VU_JIT_EXIT_ENDED) {
                for (int i = 0; i < 4; ++i) {
                    if (jctx.macPipe[i] & 0x10000u)
                        m_state.mac = jctx.macPipe[i] & 0xFFFFu;
                    if (jctx.clipPipe[i] & 0x02000000u)
                        m_state.clip = jctx.clipPipe[i] & 0xFFFFFFu;
                    else if (jctx.clipPipe[i] & 0x01000000u)
                        m_state.clip = ((m_state.clip << 6) | (jctx.clipPipe[i] & 0x3Fu)) & 0xFFFFFFu;
                }
                if (jctx.qCountdown > 0u)
                    m_state.q = jctx.pendingQ;
                m_state.ebit = false;
                m_state.haltAfterDelaySlot = false;
                m_pendingHaltD = false;
                m_pendingHaltT = false;
                return;
            }
            if (jctx.exitReason == drakengard::VU_JIT_EXIT_BUDGET && m_cycle >= budgetEnd) {
                return;
            }
            if (jctx.qCountdown > 0u)
                queueQ(jctx.pendingQ, jctx.qCountdown, jctx.qStatusDi);
            for (int i = 0; i < 4; ++i) {
                if (jctx.macPipe[i] & 0x10000u)
                    m_state.mac = jctx.macPipe[i] & 0xFFFFu;
                if (jctx.clipPipe[i] & 0x02000000u)
                    m_state.clip = jctx.clipPipe[i] & 0xFFFFFFu;
                else if (jctx.clipPipe[i] & 0x01000000u)
                    m_state.clip = ((m_state.clip << 6) | (jctx.clipPipe[i] & 0x3Fu)) & 0xFFFFFFu;
            }
            if (jctx.savedViValid && jctx.savedViReg != 0u)
                recordViWriteForBranch(static_cast<uint8_t>(jctx.savedViReg), jctx.savedVi);
        }
    }
#endif]=]
        "VU1 x64/SSE2 JIT dispatch")
    set(next "#include \"vu_fmac_fast.h\"\n#include \"vu_xgkick.h\"\n#include \"vu1_jit.h\"\n#include <bit>\n#include \"caim_vif_trace.h\"\n#include \"vu_micro_vf0.h\"\n#include \"gs_path1_capture.h\"\n#include \"native_phase_time.h\"\n#include \"vif1_phase_time.h\"\n${next}")
    drakengard_replace_pinned(next
        "namespace\n{"
        [=[namespace
{
#if DRAKENGARD_VU1_JIT_SUPPORTED
bool vu1JitEnabled() noexcept {
    static const bool enabled = []() {
        const char* v = std::getenv("DRAKENGARD_VU1_JIT");
        return !(v && v[0] == '0' && v[1] == '\0');
    }();
    return enabled;
}
thread_local drakengard::Vu1ProgramCache g_vuJitCache[2]{};
thread_local std::array<uint8_t, 0x10000u> g_vuJitKickBuf{};
struct VuJitHostBridge {
    PS2Memory* memory = nullptr;
    GS* gs = nullptr;
    uint64_t baseCycle = 0;
};
void vu1JitXgkickCallback(drakengard::VuJitContext* ctx, uint32_t qwordAddr, uint32_t pc) noexcept {
    auto* bridge = static_cast<VuJitHostBridge*>(ctx->interpreter);
    if (!bridge || !ctx->vuData) return;
    const uint32_t dataSize = ctx->dataMask + 1u;
    if (dataSize < 16u) return;
    const uint32_t sourceAddress = (qwordAddr * 16u) % dataSize;
    uint32_t copiedBytes = 0u;
    uint32_t currentTagEnd = 0u;
    bool currentTagEop = false;
    while (copiedBytes <= 0x10000u - 16u) {
        drakengard::copyVuKickQword(g_vuJitKickBuf.data() + copiedBytes, ctx->vuData,
                                    dataSize, sourceAddress + copiedBytes);
        const uint32_t qwordOffset = copiedBytes;
        copiedBytes += 16u;
        if (currentTagEnd == 0u) {
            uint64_t tagLo = 0;
            std::memcpy(&tagLo, g_vuJitKickBuf.data() + qwordOffset, sizeof(tagLo));
            const uint32_t nloop = static_cast<uint32_t>(tagLo & 0x7FFFu);
            const uint32_t format = static_cast<uint32_t>((tagLo >> 58) & 3u);
            uint32_t nreg = static_cast<uint32_t>((tagLo >> 60) & 0xFu);
            if (nreg == 0u) nreg = 16u;
            uint64_t tagBytes = 16u;
            if (format == 0u) tagBytes += static_cast<uint64_t>(nloop) * nreg * 16u;
            else if (format == 1u) tagBytes += ((static_cast<uint64_t>(nloop) * nreg + 1u) & ~1ull) * 8u;
            else if (format == 2u) tagBytes += static_cast<uint64_t>(nloop) * 16u;
            else return;
            if (tagBytes > 0x10000u - qwordOffset) return;
            currentTagEnd = qwordOffset + static_cast<uint32_t>(tagBytes);
            currentTagEop = ((tagLo >> 15) & 1u) != 0u;
        }
        if (copiedBytes >= currentTagEnd) {
            if (currentTagEop) break;
            currentTagEnd = 0u;
            currentTagEop = false;
        }
    }
    if (!currentTagEop || copiedBytes == 0u) return;
    const uint64_t issueCycle = bridge->baseCycle + ctx->cyclesExecuted;
    const drakengard::NativePhaseTime timing(drakengard::xgkickWallNanoseconds);
    drakengard::caimVifTrace.kick(pc, sourceAddress, g_vuJitKickBuf.data(), copiedBytes);
    drakengard::GsKickOfferScope kickOrigin(
        g_vuJitKickBuf.data(), copiedBytes,
        {true, pc, sourceAddress, copiedBytes, issueCycle, issueCycle + (copiedBytes / 8u)});
    if (bridge->memory)
        bridge->memory->submitGifPacket(GifPathId::Path1, g_vuJitKickBuf.data(), copiedBytes);
    else if (bridge->gs)
        bridge->gs->processGIFPacket(g_vuJitKickBuf.data(), copiedBytes);
}
#endif]=]
        "VU1 JIT host bridge helpers")
    drakengard_adapt_vu_operand_normalizer(next)
    # The runner removes the upstream standalone VU objects. Keep both
    # instruction halves in the same translation unit as the interpreter.
    if(TARGET ps2EntryRunner)
        string(APPEND next "\n#include \"private_VuUpper.cpp\"\n#include \"${upstream_root}/ps2xRuntime/src/lib/vu/ps2_vu1_lower.cpp\"\n")
    endif()
    file(CONFIGURE OUTPUT "${output}" CONTENT "${next}" @ONLY)
endfunction()

function(drakengard_adapt_vu_operand_normalizer variable)
    set(source "${${variable}}")
    drakengard_replace_pinned(source
        [=[float VU1Interpreter::normalizeOperand(float value) const
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint32_t exponent = (bits >> 23) & 0xFFu;
    if (exponent == 0u)
    {
        bits &= 0x80000000u;
    }
    else if (exponent == 0xFFu)
    {
        bits = (bits & 0x80000000u) | 0x7F7FFFFFu;
    }
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}]=]
        [=[float VU1Interpreter::normalizeOperand(float value) const
{
    return drakengard::normalizeVuOperand(value);
}]=] "micro VU input bit normalization")
    set("${variable}" "#include \"vu_upper_operands.h\"\n${source}" PARENT_SCOPE)
endfunction()

function(drakengard_prepare_vu_upper upstream_root output)
    set(path "${upstream_root}/ps2xRuntime/src/lib/vu/ps2_vu1_upper.cpp")
    if(NOT CMAKE_SCRIPT_MODE_FILE)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
    endif()
    file(READ "${path}" upper)
    drakengard_replace_pinned(upper
        [=[    float normalizedVs[4];
    float normalizedVt[4];
    float normalizedAcc[4];
    for (uint32_t component = 0; component < 4u; ++component)
    {
        normalizedVs[component] = normalizeOperand(m_state.vf[fs][component]);
        normalizedVt[component] = normalizeOperand(m_state.vf[ft][component]);
        normalizedAcc[component] = normalizeOperand(m_state.acc[component]);
    }
    const float *vs = normalizedVs;
    const float *vt = normalizedVt;
    const float *acc = normalizedAcc;
    const float q = normalizeOperand(m_state.q);
    const float i = normalizeOperand(m_state.i);]=]
        [=[    const drakengard::VuUpperLanes vs{m_state.vf[fs]}, vt{m_state.vf[ft]}, acc{m_state.acc};
    const drakengard::VuUpperScalar q{m_state.q}, i{m_state.i};]=]
        "upper VU normalized source registers")
    drakengard_replace_pinned(upper "broadcast(vt, op & 3)" "vt[op & 3]" "upper VU broadcast lane")
    drakengard_replace_pinned(upper "broadcast(vt, specialOp & 3)" "vt[specialOp & 3]" "special upper VU broadcast lane")
    # Vectorize 4-lane FMAC/MAX/MINI loops with branchless SSE2 normalizeVuVec4.
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] + bc;"
        "        drakengard::vuUpperAddScalar(result, m_state.vf[fs], bc);" "upper VU SSE2 ADDbc")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] - bc;"
        "        drakengard::vuUpperSubScalar(result, m_state.vf[fs], bc);" "upper VU SSE2 SUBbc")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = acc[c] + vs[c] * bc;"
        "        drakengard::vuUpperMaddScalar(result, m_state.acc, m_state.vf[fs], bc);" "upper VU SSE2 MADDbc")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = acc[c] - vs[c] * bc;"
        "        drakengard::vuUpperMsubScalar(result, m_state.acc, m_state.vf[fs], bc);" "upper VU SSE2 MSUBbc")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = (vs[c] > bc) ? vs[c] : bc;"
        "        drakengard::vuUpperMaxScalar(result, m_state.vf[fs], bc);" "upper VU SSE2 MAXbc")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = (vs[c] < bc) ? vs[c] : bc;"
        "        drakengard::vuUpperMinScalar(result, m_state.vf[fs], bc);" "upper VU SSE2 MINIbc")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] * bc;"
        "        drakengard::vuUpperMulScalar(result, m_state.vf[fs], bc);" "upper VU SSE2 MULbc")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] * q;"
        "        drakengard::vuUpperMulScalar(result, m_state.vf[fs], q);" "upper VU SSE2 MULq")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] * i;"
        "        drakengard::vuUpperMulScalar(result, m_state.vf[fs], i);" "upper VU SSE2 MULi")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] + q;"
        "        drakengard::vuUpperAddScalar(result, m_state.vf[fs], q);" "upper VU SSE2 ADDq")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = acc[c] + vs[c] * q;"
        "        drakengard::vuUpperMaddScalar(result, m_state.acc, m_state.vf[fs], q);" "upper VU SSE2 MADDq")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] + i;"
        "        drakengard::vuUpperAddScalar(result, m_state.vf[fs], i);" "upper VU SSE2 ADDi")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = acc[c] + vs[c] * i;"
        "        drakengard::vuUpperMaddScalar(result, m_state.acc, m_state.vf[fs], i);" "upper VU SSE2 MADDi")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] - q;"
        "        drakengard::vuUpperSubScalar(result, m_state.vf[fs], q);" "upper VU SSE2 SUBq")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = acc[c] - vs[c] * q;"
        "        drakengard::vuUpperMsubScalar(result, m_state.acc, m_state.vf[fs], q);" "upper VU SSE2 MSUBq")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] - i;"
        "        drakengard::vuUpperSubScalar(result, m_state.vf[fs], i);" "upper VU SSE2 SUBi")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = acc[c] - vs[c] * i;"
        "        drakengard::vuUpperMsubScalar(result, m_state.acc, m_state.vf[fs], i);" "upper VU SSE2 MSUBi")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] + vt[c];"
        "        drakengard::vuUpperAddVec(result, m_state.vf[fs], m_state.vf[ft]);" "upper VU SSE2 ADD")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = acc[c] + vs[c] * vt[c];"
        "        drakengard::vuUpperMaddVec(result, m_state.acc, m_state.vf[fs], m_state.vf[ft]);" "upper VU SSE2 MADD")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] * vt[c];"
        "        drakengard::vuUpperMulVec(result, m_state.vf[fs], m_state.vf[ft]);" "upper VU SSE2 MUL")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = (vs[c] > vt[c]) ? vs[c] : vt[c];"
        "        drakengard::vuUpperMaxVec(result, m_state.vf[fs], m_state.vf[ft]);" "upper VU SSE2 MAX")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = vs[c] - vt[c];"
        "        drakengard::vuUpperSubVec(result, m_state.vf[fs], m_state.vf[ft]);" "upper VU SSE2 SUB")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = acc[c] - vs[c] * vt[c];"
        "        drakengard::vuUpperMsubVec(result, m_state.acc, m_state.vf[fs], m_state.vf[ft]);" "upper VU SSE2 MSUB")
    drakengard_replace_pinned(upper
        "        for (int c = 0; c < 4; c++)\n            result[c] = (vs[c] < vt[c]) ? vs[c] : vt[c];"
        "        drakengard::vuUpperMinVec(result, m_state.vf[fs], m_state.vf[ft]);" "upper VU SSE2 MINI")
    file(CONFIGURE OUTPUT "${output}" CONTENT "#include \"vu_upper_operands.h\"\n${upper}" @ONLY)
endfunction()
