function(drakengard_add_iop_primitives target)
execute_process(COMMAND git -C "${IOP_ROOT}" rev-parse HEAD
    OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE status)
if(NOT status EQUAL 0 OR NOT revision STREQUAL "eb8688b2fd191129f103a39543002c005b33409c")
    message(FATAL_ERROR "Install the pinned PS2Recomp revision before using this optional probe")
endif()
execute_process(COMMAND git -C "${IOP_ROOT}" status --porcelain
    OUTPUT_VARIABLE changes OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE status)
if(NOT status EQUAL 0 OR NOT changes STREQUAL "")
    message(FATAL_ERROR "The optional IOP probe requires a clean pinned checkout")
endif()
include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../runner/cmake/pinned_patch.cmake")
set(strict_headers "${CMAKE_CURRENT_BINARY_DIR}/${target}_headers")
file(READ "${IOP_ROOT}/src/emulator/core/iop_memory.h" memory_header)
drakengard_replace_pinned(memory_header "#include <cstddef>" "#include <array>\n#include <cstddef>\n#include <cstring>"
    "IOP memory includes")
drakengard_replace_pinned(memory_header
    "        [[nodiscard]] static uint32_t physicalAddress(uint32_t address) noexcept;"
    [=[        [[nodiscard]] static uint32_t physicalAddress(uint32_t address) noexcept { return address & 0x1fffffffu; }

        [[nodiscard]] bool ownsRamWord(uint32_t address) const noexcept
        {
            const auto physical = physicalAddress(address);
            if (physical > RamSize - sizeof(uint32_t)) return false;
            // The ownership array stores 0 for unowned bytes and 1 for owned bytes.
            uint32_t owned;
            std::memcpy(&owned, m_owned.data() + physical, sizeof(owned));
            return owned == 0x01010101u;
        }]=]
    "strict IOP instruction ownership check")
# The DMA engines poll this register window every instruction. Use dense
# storage for its ordinary backing words and keep special IRQ semantics and
# the sparse map for all other addresses.
drakengard_replace_pinned(memory_header "        std::unordered_map<uint32_t, uint32_t> m_hardware;"
    [=[        static constexpr uint32_t DmaWindowBase = 0x1f801080u;
        static constexpr uint32_t DmaWindowBytes = 0x580u;
        std::array<uint32_t, DmaWindowBytes / sizeof(uint32_t)> m_dmaWindow{};
        std::unordered_map<uint32_t, uint32_t> m_hardware;]=]
    "IOP memory backing registers")
file(CONFIGURE OUTPUT "${strict_headers}/core/iop_memory.h" CONTENT "${memory_header}" @ONLY)
# Isolate the bare bootstrap experiment from upstream HLE services. UDNL places
# SYSMEM at start-address + 0x30, which is only 16-byte aligned. Preserve every
# other loader operation and stop configuration if the pinned context changes.
file(READ "${IOP_ROOT}/src/emulator/services/iop_module_loader.cpp" loader_source)
string(REPLACE "base = alignUp(moduleCursor, 0x100u);" "base = alignUp(moduleCursor, 0x10u);"
    bootstrap_loader "${loader_source}")
if(bootstrap_loader STREQUAL loader_source)
    message(FATAL_ERROR "Pinned IOP loader alignment contract changed")
endif()
drakengard_replace_pinned(bootstrap_loader "#include \"../core/iop_memory.h\""
    "#include \"core/iop_memory.h\"" "strict IOP loader memory include")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/private_bootstrap_loader.cpp"
    CONTENT "${bootstrap_loader}" @ONLY)
# Match functional reference cache isolation. Bare-call validation permits only
# reviewed zero stores into cache lines; these must never alter backing RAM.
file(READ "${IOP_ROOT}/src/emulator/core/iop_cpu.cpp" cpu_source)
string(REPLACE "m_memory.write32(address, cpu.gpr[rt]);"
    "if ((cpu.cop0[12] & 0x10000u) == 0u) m_memory.write32(address, cpu.gpr[rt]);"
    isolated_cpu "${cpu_source}")
if(isolated_cpu STREQUAL cpu_source)
    message(FATAL_ERROR "Pinned IOP word-store isolation contract changed")
endif()
string(REPLACE "cpu.cop0[rd] = cpu.gpr[rt];"
    "{ if (rd != 15u) cpu.cop0[rd] = cpu.gpr[rt]; }"
    identified_cpu "${isolated_cpu}")
if(identified_cpu STREQUAL isolated_cpu)
    message(FATAL_ERROR "Pinned IOP read-only CP0.PRId contract changed")
endif()
# MIPS I unaligned loads merge against the preceding pending destination value.
# The pair needs no intervening NOP; the second load retains its normal delay.
# Forward only the merge operand, never the effective-address register or other
# instruction operands. Keep the pinned checkout unchanged.
string(REGEX MATCHALL "const uint32_t old = cpu.gpr\\[rt\\]" merge_operands "${identified_cpu}")
list(LENGTH merge_operands merge_operand_count)
if(NOT merge_operand_count EQUAL 2)
    message(FATAL_ERROR "Pinned IOP LWL/LWR merge operand contract changed")
endif()
string(REPLACE "const uint32_t old = cpu.gpr[rt];"
    "const uint32_t old = cpu.pendingLoad && cpu.pendingLoadReg == rt ? cpu.pendingLoadValue : cpu.gpr[rt];"
    merged_cpu "${identified_cpu}")
drakengard_replace_pinned(merged_cpu "#include \"iop_memory.h\""
    "#include \"core/iop_memory.h\"" "strict IOP CPU memory include")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/private_isolated_cpu.cpp"
    CONTENT "${merged_cpu}" @ONLY)
# Bare devices own SPU DMA. The upstream HLE memory map clears STR and creates
# a completion timer without copying samples; remove that path in this target.
file(READ "${IOP_ROOT}/src/emulator/core/iop_memory.cpp" memory_source)
string(FIND "${memory_source}" "        if ((address != kDmaSpu0Chcr" dma_stub_begin)
string(FIND "${memory_source}" "\n    }\n\n    std::optional<IopMemory::DmaStart>" dma_stub_end)
if(dma_stub_begin LESS 0 OR dma_stub_end LESS dma_stub_begin)
    message(FATAL_ERROR "Pinned IOP HLE DMA completion block changed")
endif()
string(SUBSTRING "${memory_source}" 0 ${dma_stub_begin} memory_prefix)
string(SUBSTRING "${memory_source}" ${dma_stub_end} -1 memory_suffix)
set(strict_memory "${memory_prefix}${memory_suffix}")
drakengard_replace_pinned(strict_memory "#include \"iop_memory.h\""
    "#include \"core/iop_memory.h\"" "strict IOP memory include")
drakengard_replace_pinned(strict_memory
    "    uint32_t IopMemory::physicalAddress(uint32_t address) noexcept\n    {\n        return address & 0x1FFFFFFFu;\n    }\n\n"
    "" "strict IOP inline address mask")
drakengard_replace_pinned(strict_memory "        m_hardware.clear();"
    "        m_dmaWindow.fill(0);\n        m_hardware.clear();" "IOP register reset")
drakengard_replace_pinned(strict_memory "        const auto value = m_hardware.find(address);"
    [=[        const auto dmaOffset = address - DmaWindowBase;
        if (dmaOffset < DmaWindowBytes)
            return m_dmaWindow[dmaOffset / sizeof(uint32_t)];
        const auto value = m_hardware.find(address);]=]
    "IOP register read")
drakengard_replace_pinned(strict_memory "        m_hardware[address] = value;"
    [=[        const auto dmaOffset = address - DmaWindowBase;
        if (dmaOffset < DmaWindowBytes) {
            m_dmaWindow[dmaOffset / sizeof(uint32_t)] = value;
            return;
        }
        m_hardware[address] = value;]=]
    "IOP register write")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/private_strict_iop_memory.cpp"
    CONTENT "${strict_memory}" @ONLY)
# Resolve all strict consumers against the generated layout. Upstream HLE
# retains its own header and memory implementation in the separate target.
file(READ "${IOP_ROOT}/src/emulator/imports/iop_imports.cpp" strict_imports)
drakengard_replace_pinned(strict_imports "#include \"../core/iop_memory.h\""
    "#include \"core/iop_memory.h\"" "strict IOP import memory include")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/private_strict_iop_imports.cpp"
    CONTENT "${strict_imports}" @ONLY)
add_library(${target} STATIC
    "${IOP_ROOT}/src/ps2_path.cpp"
    "${CMAKE_BINARY_DIR}/private_strict_iop_memory.cpp"
    "${CMAKE_BINARY_DIR}/private_isolated_cpu.cpp"
    "${CMAKE_BINARY_DIR}/private_strict_iop_imports.cpp"
    "${REPO_ROOT}/native/runner/iso_media.cpp"
    "${REPO_ROOT}/native/runner/cdvd_device.cpp"
    "${REPO_ROOT}/native/runner/iop_timers.cpp"
    "${CMAKE_BINARY_DIR}/private_bootstrap_loader.cpp")
target_include_directories(${target} BEFORE PUBLIC "${strict_headers}")
target_include_directories(${target} PRIVATE "${IOP_ROOT}/src/emulator/imports")
target_include_directories(${target} PUBLIC
    "${IOP_ROOT}/include" "${IOP_ROOT}/src/emulator"
    "${IOP_ROOT}/src/emulator/services" "${IOP_ROOT}/src/emulator/core" "${REPO_ROOT}/native/runner")
target_compile_features(${target} PUBLIC cxx_std_20)
if(WIN32)
    target_link_libraries(${target} PUBLIC bcrypt)
endif()

endfunction()
