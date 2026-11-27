#include "gs_cpu_draw_fifo.h"

#include <algorithm>
#include <atomic>
#include <initializer_list>
#include <iostream>
#include <latch>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using Fifo = drakengard::GsCpuDrawFifo;
using Command = drakengard::GsFifoCommand;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Receiver {
    std::latch entered{1}, resume{1};
    std::atomic<bool> revoked{};
    std::mutex mutex;
    std::vector<unsigned> events;

    void record(unsigned value) {
        std::lock_guard lock(mutex);
        events.push_back(value);
    }

    bool matches(std::initializer_list<unsigned> expected) {
        std::lock_guard lock(mutex);
        return std::ranges::equal(events, expected);
    }

    static void execute(void* object, const Command& command) {
        auto& self = *static_cast<Receiver*>(object);
        if (auto* draw = std::get_if<GSPrimitiveBatch>(&command)) {
            if (draw->vertices[0].r == 1) {
                self.entered.count_down();
                self.resume.wait();
            }
            self.record(draw->vertices[0].r);
        } else if (auto* clut = std::get_if<drakengard::GsFifoClut>(&command)) {
            self.record(clut->tex.cbp);
        } else if (std::holds_alternative<drakengard::GsFifoTextureFlush>(command)) {
            self.record(3);
        } else if (auto* begin = std::get_if<drakengard::GsFifoTinyBegin>(&command)) {
            self.record(begin->transfer.trxreg.rrw);
        } else {
            self.record(std::get<drakengard::GsFifoTinyUpload>(command).bytes.back());
        }
    }

    static void release(void* object) {
        auto& self = *static_cast<Receiver*>(object);
        self.record(0);
        self.revoked.store(true);
    }
};

void sameAddressRebind() {
    Receiver receiver;
    Fifo fifo;
    int backing{}, memory{}, frontend{}, foreign{};
    fifo.bindBacking(&receiver, &backing, Receiver::release, [] {});
    fifo.setFrontend(&frontend);
    require(Fifo::beginSession([] { return true; }), "Session did not open");
    GSPrimitiveBatch draw{};
    draw.vertices[0].r = 1;
    require(fifo.submit(&receiver, Receiver::execute, draw), "First draw was refused");
    receiver.entered.wait();
    drakengard::GsFifoClut clut{};
    clut.tex.cbp = 2;
    const bool queuedClut = fifo.submit(&receiver, Receiver::execute, clut);
    clut.tex.cbp = 99;
    const bool queuedFlush = fifo.submit(&receiver, Receiver::execute, drakengard::GsFifoTextureFlush{});
    drakengard::GsFifoTinyBegin begin{};
    begin.transfer.trxreg.rrw = 8;
    const bool queuedBegin = fifo.submit(&receiver, Receiver::execute, begin);
    begin.transfer.trxreg.rrw = 11;
    drakengard::GsFifoTinyUpload upload{};
    upload.bytes.back() = 64;
    const bool queuedUpload = fifo.submit(&receiver, Receiver::execute, upload);
    upload.bytes.fill(0);

    std::thread release([&] { Fifo::beforeBackingRelease(&backing, &memory); });
    while (!fifo.stats().drains && !receiver.revoked.load()) std::this_thread::yield();
    receiver.resume.count_down();
    release.join();
    fifo.drain();
    require(queuedClut && queuedFlush && queuedBegin && queuedUpload && receiver.matches({1, 2, 3, 8, 64, 0}),
            "A command lost its data or backing release overtook it");
    require(Fifo::requiresRebind(&frontend) && Fifo::memoryNeedsBind(&memory) &&
            !Fifo::requiresRebind(&foreign) && !Fifo::memoryNeedsBind(&foreign), "Wrong owner invalidated");
    require(!fifo.submit(&receiver, Receiver::execute, draw), "Withdrawn backing accepted a draw");

    // An allocator can return the same numerical address for its next generation.
    // Rebinding the renderer and acknowledging the memory owner's bind are separate.
    fifo.bindBacking(&receiver, &backing, Receiver::release, [] {});
    require(!Fifo::requiresRebind(&frontend) && Fifo::memoryNeedsBind(&memory), "Renderer hid the memory rebind");
    Fifo::memoryBound(&memory);
    draw.vertices[0].r = 4;
    require(!Fifo::memoryNeedsBind(&memory) && fifo.submit(&receiver, Receiver::execute, draw),
            "Reused backing did not reopen after binding");
    Fifo::closeSession([] {});
    require(receiver.matches({1, 2, 3, 8, 64, 0, 4}), "Closing the session missed the new draw");
}

void completedTransferBeforeLaterDraw() {
    Receiver receiver;
    Fifo fifo;
    int backing{};
    fifo.bindBacking(&receiver, &backing, Receiver::release, [] {});
    Fifo::beginSession([] { return true; });
    uint64_t transferTicket{};
    drakengard::GsFifoTinyUpload upload{};
    require(fifo.submit(&receiver, Receiver::execute, upload, &transferTicket) && transferTicket,
            "Transfer did not receive a ticket");
    fifo.drain(drakengard::Vif1FifoSite::PublicTransfer, transferTicket);

    GSPrimitiveBatch draw{};
    draw.vertices[0].r = 1;
    require(fifo.submit(&receiver, Receiver::execute, draw), "Later draw was refused");
    receiver.entered.wait();
    const auto previousDrains = fifo.stats().drains;
    std::atomic<bool> returned{};
    std::thread reader([&] {
        fifo.drain(drakengard::Vif1FifoSite::PublicTransfer, transferTicket);
        returned.store(true);
    });
    while (!returned.load() && fifo.stats().drains == previousDrains) std::this_thread::yield();
    const bool observedWhileDrawBlocked = returned.load();
    receiver.resume.count_down();
    reader.join();
    Fifo::closeSession([] {});
    require(observedWhileDrawBlocked, "Completed transfer waited for a subsequent draw");
}

void failedRelease() {
    struct WorkerError {};
    Fifo fifo;
    bool revoked{};
    fifo.bindBacking(&revoked, &revoked, [](void* p) { *static_cast<bool*>(p) = true; }, [] {});
    Fifo::beginSession([] { return true; });
    require(fifo.submit(&revoked, [](void*, const Command&) { throw WorkerError{}; },
                        drakengard::GsFifoTextureFlush{}), "Faulting command was refused");
    bool caught{};
    try { Fifo::beforeBackingRelease(&revoked); }
    catch (const WorkerError&) { caught = true; }
    Fifo::closeSession([] {});
    require(caught && revoked, "Worker failure must reach the caller after revoking the backing");
}
}

int main() try {
    require(Fifo::requested(), "CPU GS worker was not enabled for this test");
    sameAddressRebind();
    completedTransferBeforeLaterDraw();
    failedRelease();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
