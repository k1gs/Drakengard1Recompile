# Keep the pinned checkout unchanged. Only the EE executor advances strict
# devices and delivers real completion events, including during guest spin loops.
file(READ "${CMAKE_SOURCE_DIR}/ps2xRuntime/src/lib/Kernel/EeScheduler.cpp" scheduler_source)
macro(replace_scheduler anchor replacement)
    string(REPLACE "${anchor}" "${replacement}" scheduler_next "${scheduler_source}")
    if(scheduler_next STREQUAL scheduler_source)
        message(FATAL_ERROR "Pinned EE scheduler contract changed: ${anchor}")
    endif()
    set(scheduler_source "${scheduler_next}")
endmacro()
set(scheduler_wait "                waitForEvent();\n                continue;")
replace_scheduler("${scheduler_wait}"
    "                if (drakengard::advanceFirmwareIopWhileEeIdle()) {\n                    for (uint32_t cause : m_runtime.memory().consumeCompletedDmacCauses()) dispatchIrq(true, cause);\n                    if (!m_pendingInvocations.empty()) continue;\n                }\n${scheduler_wait}")
set(scheduler_run_entry "    m_running.store(true, std::memory_order_release);")
replace_scheduler("${scheduler_run_entry}" "${scheduler_run_entry}\n    EeDeviceSafePoint devices;")
replace_scheduler("    constexpr uint64_t kVBlankPeriodCycles = microsecondsToEeCycles(16667u);"
    "    constexpr uint64_t kVBlankPeriodCycles = microsecondsToEeCycles(16667u);\n    thread_local uint64_t g_pendingIopEeCycles = 0u;\n    thread_local uint64_t g_pendingEeTimerCycles = 0u;\n    thread_local uint64_t g_checkpointFastUntil = 0u;")
replace_scheduler("        processPendingEvents();"
    "        {\n            g_checkpointFastUntil = 0u;\n            if (g_pendingEeTimerCycles != 0u) {\n                m_pendingEeTimerInterrupts |= m_runtime.memory().advanceEeTimers(g_pendingEeTimerCycles);\n                g_pendingEeTimerCycles = 0u;\n            }\n            if (g_pendingIopEeCycles != 0u) {\n                m_runtime.advanceIopEeCycles(g_pendingIopEeCycles);\n                g_pendingIopEeCycles = 0u;\n            }\n            const auto* main = thread(kMainThreadId);\n            devices.advance(*this,m_runtime,m_eeCycle,(m_enabledIntcMask & 1u)!=0,main ? &main->context : nullptr);\n        }\n        processPendingEvents();")
replace_scheduler("bool EeScheduler::checkpointDue(uint32_t cycles) noexcept\n{\n    accountCycles(cycles);"
    [=[bool EeScheduler::checkpointDue(uint32_t cycles) noexcept
{
    const uint64_t fastElapsed = cycles ? static_cast<uint64_t>(cycles) : 1ull;
    if (m_eeCycle + fastElapsed < g_checkpointFastUntil)
    {
        m_eeCycle += fastElapsed;
        g_pendingEeTimerCycles += fastElapsed;
        g_pendingIopEeCycles += fastElapsed;
        return false;
    }
    accountCycles(cycles);]=])
replace_scheduler("    if (m_eeCycle < m_sliceEndCycle)\n    {\n        return false;\n    }"
    [=[    if (m_eeCycle < m_sliceEndCycle)
    {
        uint64_t fastLimit = std::min<uint64_t>(m_sliceEndCycle, m_eeCycle + 128u);
        if (nextEventCycle != 0u && nextEventCycle < fastLimit)
            fastLimit = nextEventCycle;
        if (g_pendingEeTimerCycles < 128u)
            fastLimit = std::min<uint64_t>(fastLimit, m_eeCycle + (128u - g_pendingEeTimerCycles));
        if (g_pendingIopEeCycles < 8192u)
            fastLimit = std::min<uint64_t>(fastLimit, m_eeCycle + (8192u - g_pendingIopEeCycles));
        g_checkpointFastUntil = fastLimit;
        return false;
    }]=])
replace_scheduler("    m_pendingEeTimerInterrupts |= m_runtime.memory().advanceEeTimers(elapsed);"
    "    g_pendingEeTimerCycles += elapsed;\n    if (g_pendingEeTimerCycles >= 128u)\n    {\n        m_pendingEeTimerInterrupts |= m_runtime.memory().advanceEeTimers(g_pendingEeTimerCycles);\n        g_pendingEeTimerCycles = 0u;\n    }")
replace_scheduler("    m_runtime.advanceIopEeCycles(elapsed);"
    "    g_pendingIopEeCycles += elapsed;\n    if (g_pendingIopEeCycles >= 8192u)\n    {\n        m_runtime.advanceIopEeCycles(g_pendingIopEeCycles);\n        g_pendingIopEeCycles = 0u;\n    }")
replace_scheduler("        if (!m_runtime.hasFunction(context.pc))"
    "        const auto function = drakengard::lookupEeDispatch(context.pc);\n        if (!function)")
replace_scheduler("        PS2Runtime::RecompiledFunction function = m_runtime.lookupFunction(context.pc);\n" "")
replace_scheduler("void EeScheduler::processDueDeadlines()\n{"
    [=[void EeScheduler::processDueDeadlines()
{
    // Scheduling publishes the earliest guest cycle under the event lock.
    // Host pacing can postpone a due event, but cannot make one due sooner.
    const auto nextCycle = m_nextDeadlineCycle.load(std::memory_order_acquire);
    if (nextCycle == 0u || m_eeCycle < nextCycle) return;]=])
replace_scheduler("            function(m_rdram, &context, &m_runtime);"
    "            const uint32_t entryPc = context.pc;\n            const uint32_t entryRa = getRegU32(&context, 31);\n            const uint32_t entrySp = getRegU32(&context, 29);\n            function(m_rdram, &context, &m_runtime);\n            drakengard::diagnoseEeTransfer(\"scheduler\", entryPc, entryPc, entryRa, entrySp, m_rdram, context);")
replace_scheduler("    handlers.emplace(id,"
    "    logEeIrqRegistration(dmac,cause,handler,argument,gp);\n    handlers.emplace(id,")
replace_scheduler("    case EeEventType::VBlankStart:\n        ++m_vsyncTick;"
    "    case EeEventType::VBlankStart:\n        drakengard::firmwareIopVideoEvent(true);\n        ++m_vsyncTick;")
replace_scheduler("        m_runtime.memory().gs().vsyncTick.store(m_vsyncTick, std::memory_order_release);"
    "        drakengard::captureGsVBlank(m_runtime.gs(), m_vsyncTick);\n        m_runtime.memory().gs().vsyncTick.store(m_vsyncTick, std::memory_order_release);")
replace_scheduler("    case EeEventType::VBlankEnd:\n        dispatchIrq(false, 3u);"
    "    case EeEventType::VBlankEnd:\n        drakengard::firmwareIopVideoEvent(false);\n        dispatchIrq(false, 3u);")
replace_scheduler("    std::sort(matching.begin(), matching.end(),"
    "    logEeIrqDelivery(dmac,cause,matching.size());\n    std::sort(matching.begin(), matching.end(),")
replace_scheduler("void EeScheduler::dispatchIrq(bool dmac, uint32_t cause)\n{\n    assertExecutor();"
    "void EeScheduler::dispatchIrq(bool dmac, uint32_t cause)\n{\n    assertExecutor();\n    if (!dmac) drakengard::latchEeIntcCause(cause);")
replace_scheduler("    std::memcpy(m_rdram + physical, &value, sizeof(value));"
    "    auto* writer = currentThread();\n    drakengard::traceEeWatchedWrite(m_rdram, physical, sizeof(value), value, 0u, \"SCHEDULER32\", writer ? &writer->activeContext() : nullptr);\n    std::memcpy(m_rdram + physical, &value, sizeof(value));")
replace_scheduler("        if (checkpointDue(kGuestDispatchCycles))\n        {\n            continue;\n        }"
    [=[        if (checkpointDue(kGuestDispatchCycles))
        {
            continue;
        }

        if (context.pc == 0x27F1B8u && running->invocations.empty() &&
            !hasReadyAtOrAbovePriority(running->currentPriority) &&
            drakengard::isDrakengardVBlankSpinWait(m_rdram, context))
        {
            uint64_t step = 4096u;
            const uint64_t nextEvent = m_nextDeadlineCycle.load(std::memory_order_acquire);
            if (nextEvent > m_eeCycle)
                step = std::min<uint64_t>(step, nextEvent - m_eeCycle);
            if (g_pendingEeTimerCycles != 0u)
            {
                m_pendingEeTimerInterrupts |= m_runtime.memory().advanceEeTimers(g_pendingEeTimerCycles);
                g_pendingEeTimerCycles = 0u;
            }
            const uint64_t nextTimer = m_runtime.memory().cyclesUntilNextEeTimerInterrupt();
            if (nextTimer > 0u)
                step = std::min<uint64_t>(step, nextTimer);
            if (step > 0u)
            {
                accountCycles(static_cast<uint32_t>(step));
                continue;
            }
        }]=])
set(scheduler_file "${CMAKE_BINARY_DIR}/private_cooperative_Scheduler.cpp")
file(CONFIGURE OUTPUT "${scheduler_file}"
    CONTENT "#include \"ee_device_safe_point.h\"\n#include \"ee_dispatch_lookup.h\"\n#include \"ee_transfer_diagnostic.h\"\n#include \"ee_idle_vblank.h\"\n#include \"gs_vblank_capture.h\"\n${scheduler_source}" @ONLY)
get_target_property(runtime_sources ps2_runtime SOURCES)
list(FILTER runtime_sources EXCLUDE REGEX "/EeScheduler[.]cpp$")
set_property(TARGET ps2_runtime PROPERTY SOURCES "${runtime_sources}")
target_sources(ps2_runtime PRIVATE "${scheduler_file}")
