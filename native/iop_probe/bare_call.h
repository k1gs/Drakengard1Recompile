#pragma once
#include "core/iop_memory.h"
#include "core/iop_cpu.h"
#include "imports/iop_imports.h"
#include "iop_data_bus.h"
#include "iop_diagnostics.h"
#include "execution_budget.h"

struct BareCallResult { uint32_t value{}; uint64_t instructions{}; bool completed{true}; };
struct BareCallState {
    ps2x::iop::detail::IopCpuState cpu;
    const ps2x::iop::detail::IopMemory* memory{};
    uint64_t instructions{};
    uint32_t codeBegin{}, codeEnd{}, entry{}, gp{}, argument{};
    IopExecutionBudget budget;
};

// Execute owned RAM code or an explicitly enabled, reviewed ROM code window.
// Unknown imports, hardware,
// exceptions and the instruction budget are explicit blockers, never zero returns.
inline BareCallResult bareCall(ps2x::iop::detail::IopMemory& memory, uint32_t entry,
                              uint32_t gp, uint32_t argument, uint32_t codeBegin, uint32_t codeEnd,
                              const IopDevices& devices = {}, BareCallState* resumed = nullptr,
                              uint32_t sliceInstructions = 8000000) {
    using namespace ps2x::iop::detail;
    IopCpuCore core(memory);
    IopImportRegistry imports(memory);
    IopDataBus bus(memory, devices);
    auto* interrupts = devices.interrupts;
    auto* exceptions = devices.exceptions;
    if (!sliceInstructions || sliceInstructions > 8000000 || (!resumed && sliceInstructions != 8000000))
        throw std::runtime_error("Invalid bounded IOP instruction slice");
    BareCallState local;
    auto& state = resumed ? *resumed : local;
    auto& cpu = state.cpu;
    constexpr uint32_t ReturnBoundary = 0xfffffffcu;
    if (!state.memory) {
        state.memory = &memory; state.codeBegin = codeBegin; state.codeEnd = codeEnd;
        state.entry = entry; state.gp = gp; state.argument = argument;
        cpu.pc = entry; cpu.gpr[4] = argument; cpu.gpr[28] = gp;
        cpu.cop0[15] = 0x1f; // Immutable IOP R3000A revision, pinned PCSX2 reset contract.
        cpu.gpr[29] = IopMemory::RamSize - 4096;
        cpu.gpr[31] = ReturnBoundary;
    } else if (state.memory != &memory || state.codeBegin != codeBegin || state.codeEnd != codeEnd ||
               state.entry != entry || state.gp != gp || state.argument != argument) {
        throw std::runtime_error("IOP resume context changed its memory or call contract");
    }
    const uint64_t sliceBegin = state.instructions;
    for (auto& steps = state.instructions; steps < state.budget.deadline() && steps - sliceBegin < sliceInstructions; ++steps) {
        if (cpu.pc == ReturnBoundary) return {cpu.gpr[2], steps};
        if ((state.budget.inReboot() || state.budget.inRuntime()) && steps % 1000000 == 0)
            std::cerr << (state.budget.inRuntime() ? "[iop-runtime-progress] instructions=" : "[iop-reboot-progress] instructions=")
                      << steps << " pc=0x" << std::hex << cpu.pc
                      << " a0=0x" << cpu.gpr[4] << " a1=0x" << cpu.gpr[5] << std::dec << '\n';
        if (interrupts) {
            const bool pending = interrupts->pending(memory);
            if (pending) cpu.cop0[13] |= 0x400u;
            else cpu.cop0[13] &= ~0x400u;
            // Poll at retired instruction boundaries, after any pending load has committed.
            // Branch-delay IRQ entry uses the core's actual BD/EPC handling.
            if (pending && (cpu.cop0[12] & 0x401u) == 0x401u && !cpu.pendingLoad) {
                if (!exceptions || !exceptions->enterInterrupt(memory, cpu, core))
                    interrupts->checkDelivery(memory);
            }
        }
        const uint32_t physical = IopMemory::physicalAddress(cpu.pc);
        const bool vector = exceptions && exceptions->vectorOwns(memory, physical);
        const bool romCode = devices.rom && devices.rom->ownsCode(cpu.pc);
        const bool moduleCode = devices.ramCode && devices.ramCode->allows(memory, cpu.pc);
        if (!romCode && !moduleCode && (((physical < codeBegin || uint64_t(physical) + 4 > codeEnd) && !vector) || (cpu.pc & 3) ||
            !memory.ownsRamWord(physical))) {
            std::cerr << "[bootstrap-execution-blocker] steps=" << steps << " pc=0x" << std::hex << cpu.pc
                      << " physical=0x" << physical << " ra=0x" << cpu.gpr[31]
                      << " a0=0x" << cpu.gpr[4] << " a1=0x" << cpu.gpr[5]
                      << " a2=0x" << cpu.gpr[6] << " a3=0x" << cpu.gpr[7]
                      << " sp=0x" << cpu.gpr[29] << std::dec << '\n';
            throw std::runtime_error("Execution left owned bootstrap code RAM");
        }
        // Fetch uses the core's actual instruction decoder. Undo its temporary
        // backing slot on every exit, including bus/core errors. Nested ROM data
        // staging restores this instruction first, then this scope restores RAM.
        struct FetchRestore {
            IopMemory& memory;
            std::optional<std::pair<uint32_t, uint32_t>> slot;
            ~FetchRestore() { if (slot) memory.write32(slot->first, slot->second); }
        } fetch{memory, {}};
        if (romCode) fetch.slot = devices.rom->stage(memory, cpu.pc, 0x23);
        const uint32_t instruction = memory.read32(cpu.pc);
        // The pinned import decoder only accepts a JR $ra as the first stub word.
        // Use the live word already needed by the bus to skip the usual miss.
        constexpr uint32_t ImportStubJump = 0x03e00008u;
        if (!romCode && instruction == ImportStubJump) {
            if (const auto call = imports.decode(cpu.pc))
                iop_diagnostics::unresolvedImport(memory, cpu, *call, codeBegin, codeEnd);
        }
        // Fast-forward a pure 2-instruction self-branch idle loop (e.g., `b self; nop`,
        // `beq $zero,$zero,self; nop`, `blez $zero,self; nop`, or `j self; nop`) when no
        // IRQ/DMA/timer/SPU-sample event can occur. Preserves exact step count, timer
        // cycles, budget accounting, and PC alignment.
        const bool isSelfBranch = instruction == 0x1000ffffu || instruction == 0x0401ffffu ||
            instruction == 0x1800ffffu ||
            ((instruction >> 26) == 2u &&
             ((((cpu.pc + 4u) & 0xf0000000u) | ((instruction & 0x03ffffffu) << 2u)) == cpu.pc));
        if (!romCode && !cpu.branchPending && !cpu.pendingLoad && isSelfBranch &&
            physical + 8u <= IopMemory::RamSize && memory.ownsRamWord(physical + 4u) &&
            memory.read32(cpu.pc + 4u) == 0u &&
            (moduleCode ? devices.ramCode->allows(memory, cpu.pc + 4u)
                        : ((vector && exceptions->vectorOwns(memory, physical + 4u)) ||
                           (physical >= codeBegin && uint64_t(physical) + 8u <= codeEnd)))) {
            const uint64_t budgetRem = state.budget.deadline() - steps;
            const uint64_t sliceRem = sliceInstructions - (steps - sliceBegin);
            const uint64_t nextLog = (state.budget.inReboot() || state.budget.inRuntime())
                ? (1000000ull - (steps % 1000000ull)) : UINT64_MAX;
            const uint64_t maxSpan = std::min({budgetRem, sliceRem, nextLog, uint64_t{65536u}});
            if (maxSpan >= 4u) {
                const uint32_t quiet = bus.maxQuietIdleCycles(static_cast<uint32_t>(maxSpan));
                const uint32_t pairCycles = quiet & ~1u;
                if (pairCycles >= 2u) {
                    bus.advanceDevicesQuiet(pairCycles);
                    steps += pairCycles - 1u; // loop header increments steps by 1
                    continue;
                }
            }
        }
        const uint32_t previous = cpu.pc;
        bool bootEndRise = false;
        bool running;
        if (IopDataBus::accessesData(instruction)) {
            const auto effects = bus.prepare(cpu, instruction, steps);
            running = core.executeInstruction(cpu);
            bus.complete(cpu, effects);
            bootEndRise = effects.bootEndRise;
        } else {
            running = core.executeInstruction(cpu);
            bus.advanceDevices();
        }
        if (!cpu.exception && bootEndRise && state.budget.inReboot() &&
            devices.sif->observedBootEnds() == 2) {
            state.budget.retiredRebootCompletion(steps + 1);
            std::cerr << "[iop-runtime-budget] begin=" << steps + 1 << " deadline=" << state.budget.deadline()
                      << "; actual post-reboot BOOTEND retired\n";
        }
        if (romCode && previous == 0xbfc4a000 && !cpu.exception && running && !cpu.stopped && !cpu.yielded) {
            std::cerr << "[iop-rom-entry] pc=0xbfc4a000 first instruction retired; steps=" << steps << '\n';
            if (state.budget.retiredRebootEntry(steps + 1))
                std::cerr << "[iop-reboot-budget] begin=" << steps << " deadline=" << state.budget.deadline()
                          << "; monotonic counter, single guest reboot phase\n";
        }
        if (interrupts) {
            if (interrupts->pending(memory)) cpu.cop0[13] |= 0x400u;
            else cpu.cop0[13] &= ~0x400u;
            const bool enabled = (cpu.cop0[12] & 0x401u) == 0x401u;
            if (!exceptions) interrupts->checkDelivery(memory, enabled);
        }
        const bool ownedSyscall = cpu.exception && exceptions && exceptions->enterSyscall(memory, cpu, instruction);
        if (!running || (cpu.exception && !ownedSyscall) || cpu.stopped || cpu.yielded) {
            iop_diagnostics::stoppedCpu(memory, cpu, steps, previous, instruction);
        }
    }
    if (cpu.pc == ReturnBoundary) return {cpu.gpr[2], state.instructions};
    if (state.instructions < state.budget.deadline()) return {0, state.instructions, false};
    std::cerr << "[iop-budget-exhausted] phase=" << (state.budget.inRuntime() ? "runtime" : state.budget.inReboot() ? "reboot" : "boot")
              << " instructions=" << state.instructions << " deadline=" << state.budget.deadline() << '\n';
    iop_diagnostics::exhaustedBudget(memory, cpu, devices.cache ? devices.cache->isolatedStores : 0);
}
