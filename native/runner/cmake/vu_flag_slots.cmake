# Flag setters cancel writes from the same issue cycle before reserving their
# own slot. Keep that ordering even when all eight slots are occupied.
function(drakengard_adapt_flag_slots variable)
    set(source "${${variable}}")
    drakengard_replace_pinned(source "    m_flagPipeline = {};" "    m_flagSlots = 0;"
        "micro VU flag queue reset")
    drakengard_replace_pinned(source
        [=[    FlagPipelineEntry *entry = nullptr;
    for (FlagPipelineEntry &candidate : m_flagPipeline)
    {
        if (!candidate.valid)
        {
            entry = &candidate;
            break;
        }
    }
    if (!entry)
    {
        reportReservedInstruction(true, 0xFFFFFFFFu);
        return;
    }

    *entry = {};
    entry->valid = true;]=]
        [=[    const auto slot = reserveWriteSlot<kMaxFlagEntries>(m_flagSlots);
    if (slot == kMaxFlagEntries)
    {
        reportReservedInstruction(true, 0xFFFFFFFFu);
        return;
    }
    auto* entry = &m_flagPipeline[slot];
    *entry = {};]=]
        "micro VU arithmetic flag reservation")
    drakengard_replace_pinned(source
        [=[    for (FlagPipelineEntry &entry : m_flagPipeline)
    {
        if (entry.valid && entry.issueCycle == m_cycle)]=]
        [=[    for (uint32_t occupied = m_flagSlots; occupied; occupied &= occupied - 1u)
    {
        auto& entry = m_flagPipeline[std::countr_zero(occupied)];
        if (entry.issueCycle == m_cycle)]=]
        "micro VU same-cycle flag cancellation")

    # The two CLIP writers store the same fields, with different reserved opcodes.
    set(status_fields "entry.status = static_cast<uint32_t>(immediate) & 0xFC0u;\nentry.writesSticky = true;")
    set(clip_fields "entry.clip = m_workingClip;\nentry.writesClip = true;")
    foreach(setter IN ITEMS fsset clip fcset)
        if(setter STREQUAL "fsset")
            set(reserved "false, 0xFFFFFFFEu")
            set(fields "${status_fields}")
        elseif(setter STREQUAL "clip")
            set(reserved "true, 0xFFFFFFFDu")
            set(fields "${clip_fields}")
        else()
            set(reserved "false, 0xFFFFFFFAu")
            set(fields "${clip_fields}")
        endif()
        string(REPLACE "\n" "\n            " old_fields "${fields}")
        string(REPLACE "\n" "\n    " new_fields "${fields}")
        drakengard_replace_pinned(source
            "    for (FlagPipelineEntry &entry : m_flagPipeline)
    {
        if (!entry.valid)
        {
            entry = {};
            entry.valid = true;
            entry.issueCycle = m_cycle;
            entry.readyCycle = m_cycle + kFmacLatency;
            ${old_fields}
            return;
        }
    }
    reportReservedInstruction(${reserved});"
            "    const auto slot = reserveWriteSlot<kMaxFlagEntries>(m_flagSlots);
    if (slot == kMaxFlagEntries)
    {
        reportReservedInstruction(${reserved});
        return;
    }
    auto& entry = m_flagPipeline[slot];
    entry = {};
    entry.issueCycle = m_cycle;
    entry.readyCycle = m_cycle + kFmacLatency;
    ${new_fields}"
            "micro VU ${setter} flag reservation")
    endforeach()

    drakengard_replace_pinned(source
        [=[    for (FlagPipelineEntry &entry : m_flagPipeline)
    {
        if (!entry.valid || entry.readyCycle > m_cycle)]=]
        [=[    for (uint32_t occupied = m_flagSlots; occupied; occupied &= occupied - 1u)
    {
        const auto slot = std::countr_zero(occupied);
        const auto& entry = m_flagPipeline[slot];
        if (entry.readyCycle > m_cycle)]=]
        "micro VU flag retirement in slot order")
    drakengard_replace_pinned(source
        "            m_state.clip = entry.clip;\n        entry = {};"
        "            m_state.clip = entry.clip;\n        m_flagSlots &= static_cast<uint8_t>(~(1u << slot));"
        "micro VU flag slot retirement")
    drakengard_replace_pinned(source
        [=[    for (const FlagPipelineEntry &entry : m_flagPipeline)
        if (entry.valid)
            return true;
    return (m_storeSlots |]=]
        "    return (m_flagSlots | m_storeSlots |"
        "micro VU flag drain")
    set("${variable}" "${source}" PARENT_SCOPE)
endfunction()
