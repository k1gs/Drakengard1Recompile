#pragma once
#include <array>
#include <cstdint>

namespace drakengard {
// Deterministic internal-clock subset. The caller supplies modeled IOP cycles;
// no host clock, guessed H/V blank pulses or constant counter replies are used.
class IopTimers {
public:
    bool supports(uint32_t address, unsigned bytes, bool write) const;
    uint32_t read(uint32_t address, unsigned bytes);
    void write(uint32_t address, unsigned bytes, uint32_t value);
    uint32_t advance(uint32_t cycles) { // Actual event bits for IOP I_STAT.
        if (cycles > quietRemaining) return advanceThroughEvent(cycles);
        m_cycles += cycles;
        deferred += cycles;
        quietRemaining -= cycles;
        return cycles ? recurringIrqs : 0;
    }
    uint64_t cycles() const { return m_cycles; }
    uint32_t quietCycles() const noexcept { return (togglesEveryCycle || recurringIrqs) ? 0u : quietRemaining; }
private:
    struct Timer {
        uint64_t count{};
        uint32_t target{}, mode{0x400}, prescaleMask{};
        bool armed{}, irqRepeat{}, irqToggle{}, recurringTarget{};
    };
    static unsigned index(uint32_t address);
    static uint32_t divider(unsigned index, uint32_t mode);
    static uint64_t modulus(unsigned index);
    static void rearm(Timer& timer);
    static bool fire(Timer& timer, bool overflow);
    void materialize();
    void schedule();
    uint32_t advanceDense(uint32_t cycles);
    uint32_t advanceThroughEvent(uint32_t cycles);
    std::array<Timer, 6> m_timers{};
    uint64_t m_cycles{};
    uint32_t deferred{}, quietRemaining{}, recurringIrqs{};
    bool togglesEveryCycle{};
};
}
