include("${CMAKE_CURRENT_LIST_DIR}/pinned_patch.cmake")

function(drakengard_prepare_vu_writeback_header upstream_root header_dir)
    set(original "${upstream_root}/ps2xRuntime/include/runtime/ps2_vu1.h")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}")
    file(READ "${original}" header)
    drakengard_replace_pinned(header
        [=[        std::array<float, 4> value{};
        uint8_t reg = 0;
        uint8_t laneMask = 0;
        bool valid = false;
    };

    struct PendingViWrite]=]
        [=[        std::array<float, 4> value{};
        uint8_t reg = 0;
        uint8_t laneMask = 0;
    };

    struct PendingViWrite]=]
        "micro VU pending vector write occupancy")
    drakengard_replace_pinned(header
        "    std::array<PendingVfWrite, kMaxPendingVfWrites> m_vfWritePipeline{};"
        "    std::array<PendingVfWrite, kMaxPendingVfWrites> m_vfWritePipeline{};\n    uint32_t m_vfWriteSlots = 0;"
        "micro VU vector write queue storage")
    drakengard_replace_pinned(header
        [=[        std::array<uint32_t, 4> words{};
        uint8_t laneMask = 0;
        bool valid = false;
    };]=]
        [=[        std::array<uint32_t, 4> words{};
        uint8_t laneMask = 0;
    };]=]
        "micro VU LSU slot declaration")
    drakengard_replace_pinned(header
        [=[        uint8_t reg = 0;
        bool valid = false;
    };]=]
        [=[        uint8_t reg = 0;
    };]=]
        "micro VU VI slot declaration")
    drakengard_replace_pinned(header
        [=[        uint8_t laneMask = 0;
        bool valid = false;
    };]=]
        [=[        uint8_t laneMask = 0;
    };]=]
        "micro VU ACC slot declaration")
    drakengard_replace_pinned(header
        "        bool valid = false;\n        bool writesMac = false;"
        "        bool writesMac = false;" "micro VU flag slot declaration")
    drakengard_replace_pinned(header
        [=[    uint32_t m_vfWriteSlots = 0;
    std::array<PendingViWrite, kMaxPendingViWrites> m_viWritePipeline{};]=]
        [=[    uint32_t m_vfWriteSlots = 0;
    uint8_t m_storeSlots = 0;
    uint8_t m_viWriteSlots = 0;
    uint8_t m_accWriteSlots = 0;
    uint8_t m_flagSlots = 0;
    std::array<PendingViWrite, kMaxPendingViWrites> m_viWritePipeline{};]=]
        "micro VU writeback occupancy masks")
    file(CONFIGURE OUTPUT "${header_dir}/runtime/ps2_vu1.h" CONTENT "${header}" @ONLY)
endfunction()

function(drakengard_adapt_vf_write_slots variable)
    set(source "${${variable}}")
    drakengard_replace_pinned(source "    m_vfWritePipeline = {};"
        "    m_vfWriteSlots = 0;" "micro VU vector write queue reset")
    drakengard_replace_pinned(source
        [=[    for (PendingVfWrite &write : m_vfWritePipeline)
    {
        if (!write.valid)
        {
            write = {};
            write.valid = true;
            write.readyCycle = m_cycle + latency;
            write.sequence = ++m_nextWriteSequence;
            write.reg = reg;
            write.laneMask = laneMask;
            std::copy(value, value + 4, write.value.begin());
            for (uint32_t component = 0; component < 4u; ++component)
            {
                if ((laneMask & laneForComponent(component)) != 0u)
                    m_vfLatestWrite[reg][component] = write.sequence;
            }
            return;
        }
    }
    reportReservedInstruction(false, 0xFFFFFFF7u);]=]
        [=[    static_assert(kMaxPendingVfWrites < 32u);
    constexpr uint32_t allSlots = (1u << kMaxPendingVfWrites) - 1u;
    const uint32_t freeSlots = allSlots & ~m_vfWriteSlots;
    if (freeSlots == 0u)
    {
        reportReservedInstruction(false, 0xFFFFFFF7u);
        return;
    }

    const auto slot = std::countr_zero(freeSlots);
    auto &write = m_vfWritePipeline[slot];
    write.readyCycle = m_cycle + latency;
    write.sequence = ++m_nextWriteSequence;
    write.reg = reg;
    write.laneMask = laneMask;
    std::copy(value, value + 4, write.value.begin());
    for (uint32_t component = 0; component < 4u; ++component)
    {
        if ((laneMask & laneForComponent(component)) != 0u)
            m_vfLatestWrite[reg][component] = write.sequence;
    }
    m_vfWriteSlots |= 1u << slot;]=]
        "micro VU vector write queue insertion")
    drakengard_replace_pinned(source
        [=[    for (PendingVfWrite &write : m_vfWritePipeline)
    {
        if (!write.valid || write.readyCycle > m_cycle)]=]
        [=[    for (uint32_t occupied = m_vfWriteSlots; occupied != 0u; occupied &= occupied - 1u)
    {
        const auto slot = std::countr_zero(occupied);
        const auto &write = m_vfWritePipeline[slot];
        if (write.readyCycle > m_cycle)]=]
        "micro VU vector write queue traversal")
    drakengard_replace_pinned(source
        "        write = {};\n    }\n\n    for (PendingViWrite &write : m_viWritePipeline)"
        "        m_vfWriteSlots &= ~(1u << slot);\n    }\n\n    for (PendingViWrite &write : m_viWritePipeline)"
        "micro VU vector write retirement")
    drakengard_replace_pinned(source
        "    for (const PendingVfWrite &write : m_vfWritePipeline)\n        if (write.valid)\n            return true;"
        "    if (m_vfWriteSlots != 0u)\n        return true;"
        "micro VU vector write queue drain")
    set(${variable} "${source}" PARENT_SCOPE)
endfunction()

# LSU, VI and ACC use the same first-free, ascending-retire order as the original queues.
function(drakengard_adapt_pending_write_slots variable)
    set(source "${${variable}}")
    drakengard_replace_pinned(source
        [=[{
    constexpr uint8_t laneForComponent(uint32_t component)]=]
        [=[{
    template <uint32_t Capacity>
    uint32_t reserveWriteSlot(uint8_t &occupied)
    {
        static_assert(Capacity > 0 && Capacity <= 8u);
        constexpr uint32_t allSlots = (1u << Capacity) - 1u;
        const uint32_t available = allSlots & ~static_cast<uint32_t>(occupied);
        if (available == 0u)
            return Capacity;
        const uint32_t slot = std::countr_zero(available);
        occupied |= static_cast<uint8_t>(1u << slot);
        return slot;
    }

    constexpr uint8_t laneForComponent(uint32_t component)]=]
        "micro VU first-free slot reservation")
    drakengard_replace_pinned(source
        [=[    m_efu = {};
    m_storePipeline = {};
    m_vfWriteSlots = 0;
    m_viWritePipeline = {};
    m_accWritePipeline = {};
    drakengard::resetVuKickProgress(m_xgkick);]=]
        [=[    m_efu = {};
    m_storeSlots = 0;
    m_vfWriteSlots = 0;
    m_viWriteSlots = 0;
    m_accWriteSlots = 0;
    drakengard::resetVuKickProgress(m_xgkick);]=]
        "micro VU writeback reset")
    drakengard_replace_pinned(source
        [=[{
    for (PendingStore &store : m_storePipeline)
    {
        if (!store.valid)
        {
            store.valid = true;
            store.readyCycle = m_cycle + 1u;
            store.address = address;
            store.laneMask = laneMask;
            std::copy(words, words + 4, store.words.begin());
            return;
        }
    }
    reportReservedInstruction(false, 0xFFFFFFFCu);
}]=]
        [=[{
    const uint32_t slot = reserveWriteSlot<kMaxPendingStores>(m_storeSlots);
    if (slot == kMaxPendingStores)
    {
        reportReservedInstruction(false, 0xFFFFFFFCu);
        return;
    }
    auto &store = m_storePipeline[slot];
    store.readyCycle = m_cycle + 1u;
    store.address = address;
    store.laneMask = laneMask;
    std::copy(words, words + 4, store.words.begin());
}]=]
        "micro VU LSU issue")
    drakengard_replace_pinned(source
        [=[        return;
    for (PendingViWrite &write : m_viWritePipeline)
    {
        if (!write.valid)
        {
            write = {};
            write.valid = true;
            write.readyCycle = m_cycle + latency;
            write.sequence = ++m_nextWriteSequence;
            write.reg = reg;
            write.value = value;
            m_viLatestWrite[reg] = write.sequence;
            return;
        }
    }
    reportReservedInstruction(false, 0xFFFFFFF6u);
}]=]
        [=[        return;
    const uint32_t slot = reserveWriteSlot<kMaxPendingViWrites>(m_viWriteSlots);
    if (slot == kMaxPendingViWrites)
    {
        reportReservedInstruction(false, 0xFFFFFFF6u);
        return;
    }
    auto &write = m_viWritePipeline[slot];
    write.readyCycle = m_cycle + latency;
    write.sequence = ++m_nextWriteSequence;
    write.reg = reg;
    write.value = value;
    m_viLatestWrite[reg] = write.sequence;
}]=]
        "micro VU VI issue")
    drakengard_replace_pinned(source
        [=[        return;
    for (PendingAccWrite &write : m_accWritePipeline)
    {
        if (!write.valid)
        {
            write = {};
            write.valid = true;
            write.readyCycle = m_cycle + latency;
            write.sequence = ++m_nextWriteSequence;
            write.laneMask = laneMask;
            std::copy(value, value + 4, write.value.begin());
            for (uint32_t component = 0; component < 4u; ++component)
            {
                if ((laneMask & laneForComponent(component)) != 0u)
                    m_accLatestWrite[component] = write.sequence;
            }
            return;
        }
    }
    reportReservedInstruction(true, 0xFFFFFFF5u);
}]=]
        [=[        return;
    const uint32_t slot = reserveWriteSlot<kMaxPendingAccWrites>(m_accWriteSlots);
    if (slot == kMaxPendingAccWrites)
    {
        reportReservedInstruction(true, 0xFFFFFFF5u);
        return;
    }
    auto &write = m_accWritePipeline[slot];
    write.readyCycle = m_cycle + latency;
    write.sequence = ++m_nextWriteSequence;
    write.laneMask = laneMask;
    std::copy(value, value + 4, write.value.begin());
    for (uint32_t component = 0; component < 4u; ++component)
    {
        if ((laneMask & laneForComponent(component)) != 0u)
            m_accLatestWrite[component] = write.sequence;
    }
}]=]
        "micro VU ACC issue")
    drakengard_replace_pinned(source
        [=[    for (PendingStore &store : m_storePipeline)
    {
        if (!store.valid || store.readyCycle > m_cycle)
            continue;]=]
        [=[    for (uint32_t occupied = m_storeSlots; occupied != 0u; occupied &= occupied - 1u)
    {
        const auto slot = std::countr_zero(occupied);
        const auto &store = m_storePipeline[slot];
        if (store.readyCycle > m_cycle)
            continue;]=]
        "micro VU LSU retire scan")
    drakengard_replace_pinned(source
        [=[        }
        store = {};
    }]=]
        [=[        }
        m_storeSlots &= static_cast<uint8_t>(~(1u << slot));
    }]=]
        "micro VU LSU retirement")
    drakengard_replace_pinned(source
        [=[    for (PendingViWrite &write : m_viWritePipeline)
    {
        if (!write.valid || write.readyCycle > m_cycle)
            continue;]=]
        [=[    for (uint32_t occupied = m_viWriteSlots; occupied != 0u; occupied &= occupied - 1u)
    {
        const auto slot = std::countr_zero(occupied);
        const auto &write = m_viWritePipeline[slot];
        if (write.readyCycle > m_cycle)
            continue;]=]
        "micro VU VI retire scan")
    drakengard_replace_pinned(source
        [=[            m_state.vi[write.reg] = static_cast<int16_t>(write.value);
        write = {};
    }

    for (PendingAccWrite &write : m_accWritePipeline)
    {
        if (!write.valid || write.readyCycle > m_cycle)
            continue;]=]
        [=[            m_state.vi[write.reg] = static_cast<int16_t>(write.value);
        m_viWriteSlots &= static_cast<uint8_t>(~(1u << slot));
    }

    for (uint32_t occupied = m_accWriteSlots; occupied != 0u; occupied &= occupied - 1u)
    {
        const auto slot = std::countr_zero(occupied);
        const auto &write = m_accWritePipeline[slot];
        if (write.readyCycle > m_cycle)
            continue;]=]
        "micro VU VI retirement and ACC scan")
    drakengard_replace_pinned(source
        [=[        }
        write = {};
    }]=]
        [=[        }
        m_accWriteSlots &= static_cast<uint8_t>(~(1u << slot));
    }]=]
        "micro VU ACC retirement")
    drakengard_replace_pinned(source
        [=[            return true;
    for (const PendingStore &store : m_storePipeline)
        if (store.valid)
            return true;
    if (m_vfWriteSlots != 0u)
        return true;
    for (const PendingViWrite &write : m_viWritePipeline)
        if (write.valid)
            return true;
    for (const PendingAccWrite &write : m_accWritePipeline)
        if (write.valid)
            return true;
    return false;
}]=]
        [=[            return true;
    return (m_storeSlots | m_vfWriteSlots | m_viWriteSlots | m_accWriteSlots) != 0u;
}]=]
        "micro VU writeback drain")
    set("${variable}" "${source}" PARENT_SCOPE)
endfunction()
