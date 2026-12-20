#include "iop_timers.h"
#include <iostream>
#include <stdexcept>

namespace {
void check(bool result) { if (!result) throw std::runtime_error("Synthetic IOP timer contract failed"); }
template<class Action> void rejects(Action action) {
    try { action(); } catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Unsupported timer operation accepted");
}
}
int main() {
    try {
        constexpr uint32_t Timer5 = 0x1f8014a0, Timer0 = 0x1f801100;
        drakengard::IopTimers timers;
        timers.advance(16); check(timers.read(Timer5, 4) == 16);
        timers.write(Timer5 + 4, 2, 0x2000); timers.advance(7);
        check(timers.read(Timer5, 4) == 0); timers.advance(1); check(timers.read(Timer5, 4) == 1);
        timers.write(Timer5 + 8, 4, 3); timers.write(Timer5 + 4, 2, 0x58);
        check(timers.advance(2) == 0 && timers.read(Timer5, 4) == 2);
        check(timers.advance(1) == (1u << 16) && timers.read(Timer5, 4) == 0);
        const auto mode = timers.read(Timer5 + 4, 2);
        check((mode & 0x800) && !(timers.read(Timer5 + 4, 2) & 0x1800));
        check(timers.advance(3) == (1u << 16));
        timers.read(Timer5 + 4, 2); timers.write(Timer5 + 4, 2, 0x10);
        check(timers.advance(3) == (1u << 16)); check(timers.advance(10) == 0);
        timers.write(Timer0 + 4, 2, 0x20); timers.write(Timer0, 2, 0xfffe);
        check(timers.advance(1) == 0); check(timers.advance(1) == (1u << 4));
        check(timers.read(Timer0, 2) == 0 && (timers.read(Timer0 + 4, 2) & 0x1000));
        timers.write(Timer5, 4, 0x12345678);
        check(timers.read(Timer5 + 2, 2) == 0x1234 && timers.read(Timer5, 2) == 0x5678);
        rejects([&] { timers.write(Timer0 + 4, 2, 0x100); });
        rejects([&] { timers.write(Timer5 + 2, 2, 7); });
        rejects([&] { timers.read(Timer5 + 4, 1); });
        rejects([&] { timers.advance(1000001); });

        drakengard::IopTimers phase;
        phase.advance(13);
        phase.write(Timer5 + 4, 2, 0x4000); // Divide by 16, phase already at 13.
        check(phase.advance(2) == 0 && phase.read(Timer5, 4) == 0);
        check(phase.advance(1) == 0 && phase.read(Timer5, 4) == 1);
        phase.advance(1);
        phase.write(Timer5 + 4, 2, 0x6001); // Paused gate, divide by 256.
        phase.write(Timer5, 4, 9);
        check(phase.advance(239) == 0 && phase.read(Timer5, 4) == 9);
        phase.advance(1);
        phase.write(Timer5 + 4, 2, 0x6003); // Running gate at cycle 257.
        check(phase.advance(254) == 0 && phase.read(Timer5, 4) == 0);
        check(phase.advance(1) == 0 && phase.read(Timer5, 4) == 1);
        drakengard::IopTimers recurring;
        recurring.write(Timer0 + 8, 2, 1);
        recurring.write(Timer0 + 4, 2, 0x58); // Repeated pulse; reset count at target.
        check(recurring.advance(1) == (1u << 4));
        check(recurring.advance(0) == 0 && recurring.advance(321) == (1u << 4));
        check(recurring.read(Timer0, 2) == 0 && (recurring.read(Timer0 + 4, 2) & 0x800));
        check(recurring.advance(1) == (1u << 4));
        recurring.write(Timer5 + 4, 2, 5); // Paused; reset only when a real cycle occurs.
        recurring.write(Timer5, 4, 19);
        check(recurring.advance(0) == 0 && recurring.read(Timer5, 4) == 19);
        check(recurring.advance(1) == (1u << 4) && recurring.read(Timer5, 4) == 0);
        std::cout << "Internal timer count, prescale, target/overflow IRQ, flags and bounds passed\n";
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
