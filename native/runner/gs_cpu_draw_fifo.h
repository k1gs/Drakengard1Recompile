#pragma once
#include "runtime/gs/gs_types.h"
#include "vif1_phase_time.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <cstdio>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace drakengard {
struct GsFifoTransferView {
    uint32_t direction,totalPixels;
    static GsFifoTransferView from(const GSTransferSnapshot& s) noexcept { return {s.direction,s.totalPixels}; }
};
static_assert(std::atomic<GsFifoTransferView>::is_always_lock_free);
struct GsFifoPublishTransfer {
    std::atomic<GsFifoTransferView>& view;
    const GSTransferSnapshot& actual;
    ~GsFifoPublishTransfer() { view.store(GsFifoTransferView::from(actual),std::memory_order_relaxed); }
};
struct GsCpuFifoTotals {
    alignas(64) std::atomic<uint64_t> submitted{};
    std::atomic<uint64_t> drains{}, capacityWaits{}, highWater{};
    alignas(64) std::atomic<uint64_t> completed{};
    std::atomic<uint64_t> tinyBegins{}, tinyUploads{};
};
inline GsCpuFifoTotals gsCpuFifoTotals;
class GsCpuDrawFifo;
struct GsCpuFifoSession {
    std::recursive_mutex mutex;
    alignas(64) std::atomic<uint32_t> fastGate{0x80000000u};
    bool accepting{};
    bool tinyTransfers{};
    uint8_t hostTransferDpsm{};
    uint32_t hostTransferTotalPixels{};
    uint32_t hostTransferCopiedPixels{};
    GsCpuDrawFifo* owner{};
    GsCpuDrawFifo* bindings{};
    std::atomic<unsigned> releasedBindings{};
    std::vector<const void*> reinitializedMemories;
    std::atomic<size_t> reinitializedCount{};
    void blockFast() noexcept {
        fastGate.fetch_or(0x80000000u, std::memory_order_acq_rel);
        while ((fastGate.load(std::memory_order_acquire) & 0x7FFFFFFFu) != 0u) {}
    }
    void unblockFast() noexcept {
        fastGate.fetch_and(0x7FFFFFFFu, std::memory_order_release);
    }
};
inline GsCpuFifoSession gsCpuFifoSession;
struct GsFifoClut { GSTex0Reg tex; GSTexClutReg clut; };
struct GsFifoTextureFlush {};
struct GsFifoUploadBytes {
    std::array<uint8_t,64> inlineBytes{};
    const uint8_t* externalData = nullptr;
    uint32_t length = 64;
    const uint8_t* data() const noexcept { return externalData ? externalData : inlineBytes.data(); }
    uint32_t size() const noexcept { return length; }
    uint8_t& back() noexcept { return inlineBytes.back(); }
    const uint8_t& back() const noexcept { return inlineBytes.back(); }
    void fill(uint8_t value) noexcept {
        inlineBytes.fill(value);
        externalData = nullptr;
        length = 64;
    }
};
struct GsFifoTinyBegin {
    GSTransferCommand transfer;
    GsFifoTransferView expected{0,16};
};
struct GsFifoTinyUpload {
    GsFifoUploadBytes bytes{};
    GsFifoTransferView expected{3,0};
};
using GsFifoCommand = std::variant<GSPrimitiveBatch,GsFifoClut,GsFifoTextureFlush,GsFifoTinyBegin,GsFifoTinyUpload>;
static_assert(sizeof(GsFifoCommand) == sizeof(std::variant<GSPrimitiveBatch,GsFifoClut,GsFifoTextureFlush>));
static_assert(std::is_trivially_copyable_v<GsFifoCommand>);

inline Vif1FifoSite gsTransferWaitSite(unsigned direction) noexcept {
    constexpr std::array sites{Vif1FifoSite::BeginHostToLocal,Vif1FifoSite::BeginLocalToHost,
                               Vif1FifoSite::BeginLocalToLocal,Vif1FifoSite::BeginDisabled};
    return direction < sites.size() ? sites[direction] : Vif1FifoSite::Other;
}

inline bool gsTransferSourceAliases(const uint8_t* source, size_t size, const uint8_t* vram, size_t vramSize) noexcept {
    if (!source || !vram || !size || !vramSize) return false;
    const auto a = reinterpret_cast<uintptr_t>(source);
    const auto b = reinterpret_cast<uintptr_t>(vram);
    return a <= b ? b-a < size : a-b < vramSize;
}

struct alignas(64) GsCpuFifoBatchHooks {
    std::atomic<void(*)(void*)> enter{nullptr};
    std::atomic<void(*)(void*)> leave{nullptr};
};
inline GsCpuFifoBatchHooks gsCpuFifoBatchHooks;

// Every queued command owns its data. The worker never takes a frontend lock.
class GsCpuDrawFifo {
    static constexpr size_t Capacity = 16384, Batch = 32;
    static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of two");
    using Execute = void(*)(void*,const GsFifoCommand&);
    struct State {
        std::mutex mutex;
        std::condition_variable ready, progress;
        std::array<GsFifoCommand,Capacity> commands{};
        std::array<std::vector<uint8_t>,Capacity> bulkPayloads{};
        std::atomic<GsFifoTransferView> activeExpected{{3,0}};
        alignas(64) std::atomic<uint64_t> issued{0};
        uint64_t cachedCompleted{};
        uint64_t flushedSubmitted{};
        std::atomic<uint64_t> highWater{0};
        alignas(64) std::atomic<uint64_t> completed{0};
        uint64_t claimed{};
        alignas(64) std::atomic<bool> workerSleeping{false};
        std::atomic<uint32_t> progressWaiters{0};
        std::atomic<bool> hasFailure{false};
        std::atomic<bool> closing{false};
        uint64_t drains{}, capacityWaits{};
        std::exception_ptr failure;
        std::thread worker;
        void start(void* backend, Execute execute) {
            worker=std::thread([this,backend,execute] {
                try {
                    constexpr size_t Mask = Capacity - 1;
                    for (;;) {
                        uint64_t avail = issued.load(std::memory_order_acquire);
                        if (claimed == avail) {
                            std::unique_lock lock(mutex);
                            workerSleeping.store(true, std::memory_order_seq_cst);
                            avail = issued.load(std::memory_order_seq_cst);
                            if (claimed == avail) {
                                if (closing.load(std::memory_order_acquire)) {
                                    workerSleeping.store(false, std::memory_order_relaxed);
                                    return;
                                }
                                ready.wait(lock, [&]{
                                    return closing.load(std::memory_order_acquire) ||
                                           claimed < issued.load(std::memory_order_acquire);
                                });
                                avail = issued.load(std::memory_order_acquire);
                                if (claimed == avail) {
                                    workerSleeping.store(false, std::memory_order_relaxed);
                                    return;
                                }
                            }
                            workerSleeping.store(false, std::memory_order_relaxed);
                        }
                        const uint64_t batchStart = claimed;
                        const size_t count = size_t(std::min<uint64_t>(Batch, avail - batchStart));
                        claimed = batchStart + count;
                        bool anyBulk = false;
                        {
                            struct BatchScope {
                                void* b;
                                void (*leaveFn)(void*);
                                ~BatchScope() { if (leaveFn) leaveFn(b); }
                            };
                            auto enterFn = gsCpuFifoBatchHooks.enter.load(std::memory_order_acquire);
                            auto leaveFn = gsCpuFifoBatchHooks.leave.load(std::memory_order_acquire);
                            if (enterFn && leaveFn) enterFn(backend);
                            else leaveFn = nullptr;
                            BatchScope scope{backend, leaveFn};
                            for (size_t i = 0; i < count; ++i) {
                                const auto& cmd = commands[size_t((batchStart + i) & Mask)];
                                if (const auto* begin = std::get_if<GsFifoTinyBegin>(&cmd))
                                    activeExpected.store(begin->expected, std::memory_order_relaxed);
                                else if (const auto* upload = std::get_if<GsFifoTinyUpload>(&cmd)) {
                                    activeExpected.store(upload->expected, std::memory_order_relaxed);
                                    if (upload->bytes.externalData != nullptr) anyBulk = true;
                                }
                                execute(backend, cmd);
                            }
                        }
                        if (anyBulk) {
                            for (size_t i = 0; i < count; ++i) {
                                auto& buf = bulkPayloads[size_t((batchStart + i) & Mask)];
                                if (buf.capacity() > 4096u) std::vector<uint8_t>{}.swap(buf);
                            }
                        }
                        completed.store(batchStart + count, std::memory_order_seq_cst);
                        gsCpuFifoTotals.completed.fetch_add(count, std::memory_order_relaxed);
                        if (progressWaiters.load(std::memory_order_seq_cst) > 0u) {
                            std::lock_guard lock(mutex);
                            progress.notify_all();
                        }
                    }
                } catch (...) {
                    std::lock_guard lock(mutex);
                    failure = std::current_exception();
                    hasFailure.store(true, std::memory_order_release);
                    progress.notify_all();
                }
            });
        }
        ~State() {
            const uint64_t rem = issued.load(std::memory_order_relaxed) - flushedSubmitted;
            if (rem) gsCpuFifoTotals.submitted.fetch_add(rem, std::memory_order_relaxed);
            {
                std::lock_guard lock(mutex);
                closing.store(true, std::memory_order_release);
                ready.notify_one();
            }
            if (worker.joinable()) worker.join();
        }
    };
    mutable std::mutex creation;
    mutable std::unique_ptr<State> owned;
    mutable std::atomic<State*> published{};
    State* packetScopeState{};
    uint64_t packetLocalIssued{};
    bool unavailable{};
    GsCpuDrawFifo* nextBinding{};
    void* boundObject{};
    const void* backingAddress{};
    const void* boundFrontend{};
    using ReleaseBacking = void(*)(void*);
    ReleaseBacking releaseBacking{};
    bool released{};
    void clearReleased() {
        if (std::exchange(released,false)) gsCpuFifoSession.releasedBindings.fetch_sub(1,std::memory_order_release);
    }
public:
    struct Stats { uint64_t submitted{}, completed{}, drains{}, capacityWaits{}, highWater{}; };
    static Stats globalStats() {
        return {gsCpuFifoTotals.submitted.load(std::memory_order_relaxed),
                gsCpuFifoTotals.completed.load(std::memory_order_relaxed),
                gsCpuFifoTotals.drains.load(std::memory_order_relaxed),
                gsCpuFifoTotals.capacityWaits.load(std::memory_order_relaxed),
                gsCpuFifoTotals.highWater.load(std::memory_order_relaxed)};
    }
    GsCpuDrawFifo()=default;
    GsCpuDrawFifo(const GsCpuDrawFifo&)=delete;
    GsCpuDrawFifo& operator=(const GsCpuDrawFifo&)=delete;
    ~GsCpuDrawFifo() { shutdown(); }
    void shutdown() noexcept {
        if (!requested()) return;
        std::lock_guard session(gsCpuFifoSession.mutex);
        gsCpuFifoSession.blockFast();
        if (gsCpuFifoSession.owner==this) gsCpuFifoSession.owner=nullptr;
        if (boundObject) {
            auto** link=&gsCpuFifoSession.bindings;
            while (*link != this) link=&(*link)->nextBinding;
            *link=nextBinding;
            boundObject=nullptr;
            clearReleased();
        }
        owned.reset();
        published.store(nullptr,std::memory_order_release);
    }
    static bool requested() {
        static const bool enabled=[] {
            const char* value=std::getenv("DRAKENGARD_CPU_GS_WORKER");
            return value && std::string_view(value)=="1" && !std::getenv("DRAKENGARD_GS_METRICS_OUTPUT") &&
                   !std::getenv("DRAKENGARD_GS_FRAGMENT_OUTPUT") && !std::getenv("DRAKENGARD_GIF_SOURCE_OUTPUT") &&
                   !std::getenv("DRAKENGARD_GIF_WRITE_PROBE");
        }();
        return enabled;
    }
    static bool tinyRequested() noexcept {
        static const bool enabled=[] {
            const auto* value=std::getenv("DRAKENGARD_GS_DIRECT_TINY");
            return value && std::string_view(value)=="1" && requested();
        }();
        return enabled;
    }
    static std::array<uint64_t,2> tinyCounts() noexcept {
        return {gsCpuFifoTotals.tinyBegins.load(std::memory_order_relaxed),
                gsCpuFifoTotals.tinyUploads.load(std::memory_order_relaxed)};
    }
    static auto tinyOrder() {
        std::unique_lock gate(gsCpuFifoSession.mutex,std::defer_lock);
        if (tinyRequested()) gate.lock();
        return gate;
    }
    static auto backingChange() {
        std::unique_lock gate(gsCpuFifoSession.mutex,std::defer_lock);
        if (requested()) gate.lock();
        return gate;
    }
    template<class Bind> void bindBacking(void* backend,const void* address,ReleaseBacking release,Bind bind) {
        if (!requested()) {bind();return;}
        auto gate=backingChange();
        gsCpuFifoSession.blockFast();
        drain();
        bind();
        if (!boundObject) {
            nextBinding=gsCpuFifoSession.bindings;
            gsCpuFifoSession.bindings=this;
        }
        boundObject=backend;
        backingAddress=address;
        releaseBacking=release;
        clearReleased();
    }
    void setFrontend(const void* frontend,bool needsBinding=false) {
        if (!requested()) return;
        auto gate=backingChange();
        boundFrontend=frontend;
        if (needsBinding && !released) {
            released=true;
            gsCpuFifoSession.releasedBindings.fetch_add(1,std::memory_order_release);
        }
    }
    static bool requiresRebind(const void* frontend) {
        if (!requested() || !gsCpuFifoSession.releasedBindings.load(std::memory_order_acquire)) return false;
        auto gate=backingChange();
        for (auto* b=gsCpuFifoSession.bindings; b; b=b->nextBinding)
            if (b->boundFrontend==frontend && b->released) return true;
        return false;
    }
    static bool memoryNeedsBind(const void* owner) {
        if (!requested() || !gsCpuFifoSession.reinitializedCount.load(std::memory_order_acquire)) return false;
        auto gate=backingChange();
        const auto& pending=gsCpuFifoSession.reinitializedMemories;
        return std::find(pending.begin(),pending.end(),owner)!=pending.end();
    }
    static void memoryBound(const void* owner) {
        if (!requested() || !gsCpuFifoSession.reinitializedCount.load(std::memory_order_acquire)) return;
        auto gate=backingChange();
        auto& pending=gsCpuFifoSession.reinitializedMemories;
        std::erase(pending,owner);
        gsCpuFifoSession.reinitializedCount.store(pending.size(),std::memory_order_release);
    }
    template<class Start> static bool beginSession(Start start,unsigned scale=0) {
        if (!requested()) return start();
        std::lock_guard lock(gsCpuFifoSession.mutex);
        gsCpuFifoSession.blockFast();
        if (!start()) return false;
        gsCpuFifoSession.accepting=true;
        gsCpuFifoSession.tinyTransfers=scale==3 && tinyRequested();
        gsCpuFifoSession.hostTransferDpsm=0;
        gsCpuFifoSession.hostTransferTotalPixels=0;
        gsCpuFifoSession.hostTransferCopiedPixels=0;
        gsCpuFifoSession.owner=nullptr;
        gsCpuFifoTotals.highWater.store(0,std::memory_order_relaxed);
        return true;
    }
    template<class Stop> static void closeSession(Stop stop) {
        if (!requested()) { stop();return; }
        std::lock_guard lock(gsCpuFifoSession.mutex);
        gsCpuFifoSession.blockFast();
        gsCpuFifoSession.accepting=false;
        gsCpuFifoSession.tinyTransfers=false;
        gsCpuFifoSession.hostTransferDpsm=0;
        gsCpuFifoSession.hostTransferTotalPixels=0;
        gsCpuFifoSession.hostTransferCopiedPixels=0;
        auto* previous=std::exchange(gsCpuFifoSession.owner,nullptr);
        // The worker never takes the session lock, or the frontend state/lifetime locks.
        // Draining before taking the capture mutex prevents an old draw reaching the next arm.
        try {
            if (previous) {
                previous->drain();
                if (auto* st = previous->published.load(std::memory_order_acquire)) {
                    const uint64_t cur = st->issued.load(std::memory_order_relaxed);
                    if (cur > st->flushedSubmitted) {
                        gsCpuFifoTotals.submitted.fetch_add(cur - st->flushedSubmitted, std::memory_order_relaxed);
                        st->flushedSubmitted = cur;
                    }
                }
            }
        }
        catch (...) { stop();throw; }
        stop();
    }
    static void beforeBackingRelease(const void* address,const void* reinitializingMemory=nullptr) {
        if (!address || !requested()) return;
        std::lock_guard gate(gsCpuFifoSession.mutex);
        gsCpuFifoSession.blockFast();
        if (reinitializingMemory && !memoryNeedsBind(reinitializingMemory)) {
            gsCpuFifoSession.reinitializedMemories.push_back(reinitializingMemory);
            gsCpuFifoSession.reinitializedCount.store(gsCpuFifoSession.reinitializedMemories.size(),std::memory_order_release);
        }
        std::exception_ptr firstFailure;
        for (auto* b=gsCpuFifoSession.bindings; b; b=b->nextBinding) {
            if (b->backingAddress!=address) continue;
            if (gsCpuFifoSession.owner==b) gsCpuFifoSession.owner=nullptr;
            b->backingAddress=nullptr;
            b->released=true;
            gsCpuFifoSession.releasedBindings.fetch_add(1,std::memory_order_release);
            try { b->drain(); } catch (...) { if (!firstFailure) firstFailure=std::current_exception(); }
            b->releaseBacking(b->boundObject);
        }
        if (firstFailure) std::rethrow_exception(firstFailure);
    }
    template<class EmplaceFn>
    bool submitImpl(void* backend, Execute execute, EmplaceFn&& emplace, uint64_t* ticket, size_t cmdIndex) {
        const uint32_t gateBefore = gsCpuFifoSession.fastGate.fetch_add(1u, std::memory_order_acquire);
        if ((gateBefore & 0x80000000u) == 0u && backingAddress && boundObject == backend &&
            gsCpuFifoSession.owner == this) {
            auto* state = published.load(std::memory_order_relaxed);
            if (state && !state->hasFailure.load(std::memory_order_relaxed)) {
                const uint64_t curIssued = state->issued.load(std::memory_order_relaxed);
                bool hasRoom = (curIssued - state->cachedCompleted) < Capacity;
                if (!hasRoom) {
                    state->cachedCompleted = state->completed.load(std::memory_order_acquire);
                    hasRoom = (curIssued - state->cachedCompleted) < Capacity;
                }
                if (hasRoom) {
                    emplace(state->commands[size_t(curIssued & (Capacity - 1))]);
                    const uint64_t nextIssued = curIssued + 1;
                    state->issued.store(nextIssued, std::memory_order_seq_cst);
                    if (ticket) *ticket = nextIssued;
                    if (nextIssued - state->flushedSubmitted >= 256u) {
                        gsCpuFifoTotals.submitted.fetch_add(nextIssued - state->flushedSubmitted, std::memory_order_relaxed);
                        state->flushedSubmitted = nextIssued;
                    }
                    const auto outstanding = nextIssued - state->cachedCompleted;
                    const auto prevHigh = state->highWater.load(std::memory_order_relaxed);
                    if (outstanding > prevHigh) {
                        state->cachedCompleted = state->completed.load(std::memory_order_relaxed);
                        const auto exactOutstanding = nextIssued - state->cachedCompleted;
                        if (exactOutstanding > prevHigh) {
                            state->highWater.store(exactOutstanding, std::memory_order_relaxed);
                            auto high = gsCpuFifoTotals.highWater.load(std::memory_order_relaxed);
                            while (high < exactOutstanding && !gsCpuFifoTotals.highWater.compare_exchange_weak(
                                high, exactOutstanding, std::memory_order_relaxed)) {}
                        }
                    }
                    if (state->workerSleeping.load(std::memory_order_seq_cst)) {
                        std::lock_guard lock(state->mutex);
                        state->ready.notify_one();
                    }
                    gsCpuFifoSession.fastGate.fetch_sub(1u, std::memory_order_release);
                    return true;
                }
            }
        }
        gsCpuFifoSession.fastGate.fetch_sub(1u, std::memory_order_release);
        std::unique_lock session(gsCpuFifoSession.mutex);
        if (!backingAddress || boundObject!=backend || !gsCpuFifoSession.accepting ||
            (gsCpuFifoSession.owner && gsCpuFifoSession.owner!=this))
            return false;
        auto* state=published.load(std::memory_order_acquire);
        if (!state) {
            std::lock_guard lock(creation);
            if (unavailable) return false;
            if (!owned) {
                try {
                    auto next=std::make_unique<State>();
                    next->start(backend,execute);
                    owned=std::move(next);
                } catch (const std::system_error&) { unavailable=true;return false; }
                catch (const std::bad_alloc&) { unavailable=true;return false; }
                published.store(owned.get(),std::memory_order_release);
            }
            state=owned.get();
        }
        gsCpuFifoSession.owner=this;
        gsCpuFifoSession.unblockFast();
        const uint64_t curIssued = state->issued.load(std::memory_order_relaxed);
        if (curIssued - state->cachedCompleted == Capacity) {
            state->cachedCompleted = state->completed.load(std::memory_order_acquire);
            if (curIssued - state->cachedCompleted == Capacity && !state->hasFailure.load(std::memory_order_acquire)) {
                std::unique_lock lock(state->mutex);
                state->progressWaiters.fetch_add(1, std::memory_order_seq_cst);
                state->cachedCompleted = state->completed.load(std::memory_order_seq_cst);
                if (curIssued - state->cachedCompleted == Capacity && !state->hasFailure.load(std::memory_order_acquire)) {
                    ++state->capacityWaits;
                    gsCpuFifoTotals.capacityWaits.fetch_add(1,std::memory_order_relaxed);
                    constexpr std::array sites{Vif1FifoSite::CapacityDraw,Vif1FifoSite::CapacityClut,Vif1FifoSite::CapacityTexFlush,
                                               Vif1FifoSite::CapacityBegin,Vif1FifoSite::CapacityUpload};
                    static_assert(sites.size()==std::variant_size_v<GsFifoCommand>);
                    const auto vifWait = Vif1WorkTime::fifoWait(sites[cmdIndex]);
                    state->progress.wait(lock,[&]{
                        return state->hasFailure.load(std::memory_order_acquire) ||
                               curIssued - state->completed.load(std::memory_order_acquire) < Capacity;
                    });
                    state->cachedCompleted = state->completed.load(std::memory_order_acquire);
                }
                state->progressWaiters.fetch_sub(1, std::memory_order_relaxed);
            }
        }
        if (state->hasFailure.load(std::memory_order_acquire)) {
            std::lock_guard lock(state->mutex);
            if (state->failure) std::rethrow_exception(state->failure);
        }
        emplace(state->commands[size_t(curIssued & (Capacity - 1))]);
        const uint64_t nextIssued = curIssued + 1;
        state->issued.store(nextIssued, std::memory_order_seq_cst);
        if (ticket) *ticket = nextIssued;
        if (nextIssued == 1u) {
            static std::atomic<bool> loggedFirst{false};
            if (!loggedFirst.exchange(true, std::memory_order_relaxed))
                std::fputs("[gs-cpu-worker] accepted first command\n",stderr);
        }
        if (nextIssued - state->flushedSubmitted >= 256u) {
            gsCpuFifoTotals.submitted.fetch_add(nextIssued - state->flushedSubmitted, std::memory_order_relaxed);
            state->flushedSubmitted = nextIssued;
        }
        const auto outstanding = nextIssued - state->cachedCompleted;
        const auto prevHigh = state->highWater.load(std::memory_order_relaxed);
        if (outstanding > prevHigh) {
            state->cachedCompleted = state->completed.load(std::memory_order_relaxed);
            const auto exactOutstanding = nextIssued - state->cachedCompleted;
            if (exactOutstanding > prevHigh) {
                state->highWater.store(exactOutstanding, std::memory_order_relaxed);
                auto high = gsCpuFifoTotals.highWater.load(std::memory_order_relaxed);
                while (high < exactOutstanding && !gsCpuFifoTotals.highWater.compare_exchange_weak(
                    high, exactOutstanding, std::memory_order_relaxed)) {}
            }
        }
        if (state->workerSleeping.load(std::memory_order_seq_cst)) {
            std::lock_guard lock(state->mutex);
            state->ready.notify_one();
        }
        return true;
    }
    void flushPacketScope() noexcept {
        if (!packetScopeState) return;
        State* state = packetScopeState;
        const uint64_t nextIssued = packetLocalIssued;
        if (nextIssued > state->issued.load(std::memory_order_relaxed)) {
            state->issued.store(nextIssued, std::memory_order_seq_cst);
            if (nextIssued - state->flushedSubmitted >= 256u) {
                gsCpuFifoTotals.submitted.fetch_add(nextIssued - state->flushedSubmitted, std::memory_order_relaxed);
                state->flushedSubmitted = nextIssued;
            }
            const auto outstanding = nextIssued - state->cachedCompleted;
            const auto prevHigh = state->highWater.load(std::memory_order_relaxed);
            if (outstanding > prevHigh) {
                state->cachedCompleted = state->completed.load(std::memory_order_relaxed);
                const auto exactOutstanding = nextIssued - state->cachedCompleted;
                if (exactOutstanding > prevHigh) {
                    state->highWater.store(exactOutstanding, std::memory_order_relaxed);
                    auto high = gsCpuFifoTotals.highWater.load(std::memory_order_relaxed);
                    while (high < exactOutstanding && !gsCpuFifoTotals.highWater.compare_exchange_weak(
                        high, exactOutstanding, std::memory_order_relaxed)) {}
                }
            }
            if (state->workerSleeping.load(std::memory_order_seq_cst)) {
                std::lock_guard lock(state->mutex);
                state->ready.notify_one();
            }
        }
    }
    class PacketScope {
        GsCpuDrawFifo* fifo{};
        bool active{};
    public:
        PacketScope(GsCpuDrawFifo* f, void* backend) noexcept : fifo(f) {
            if (!fifo || fifo->packetScopeState) return;
            const uint32_t g = gsCpuFifoSession.fastGate.fetch_add(1u, std::memory_order_acquire);
            if ((g & 0x80000000u) == 0u && fifo->backingAddress && fifo->boundObject == backend &&
                gsCpuFifoSession.owner == fifo) {
                auto* state = fifo->published.load(std::memory_order_relaxed);
                if (state && !state->hasFailure.load(std::memory_order_relaxed)) {
                    fifo->packetScopeState = state;
                    fifo->packetLocalIssued = state->issued.load(std::memory_order_relaxed);
                    active = true;
                    return;
                }
            }
            gsCpuFifoSession.fastGate.fetch_sub(1u, std::memory_order_release);
        }
        bool isActive() const noexcept { return active; }
        void releaseEarly() noexcept {
            if (!active) return;
            fifo->flushPacketScope();
            fifo->packetScopeState = nullptr;
            gsCpuFifoSession.fastGate.fetch_sub(1u, std::memory_order_release);
            active = false;
        }
        ~PacketScope() { releaseEarly(); }
        PacketScope(const PacketScope&) = delete;
        PacketScope& operator=(const PacketScope&) = delete;
    };
    bool submitBatchInPacket(const GSPrimitiveBatch& batch) noexcept {
        State* state = packetScopeState;
        if (!state) return false;
        const uint64_t curIssued = packetLocalIssued;
        if (curIssued - state->cachedCompleted >= Capacity) {
            state->cachedCompleted = state->completed.load(std::memory_order_acquire);
            if (curIssued - state->cachedCompleted >= Capacity) return false;
        }
        state->commands[size_t(curIssued & (Capacity - 1))].emplace<GSPrimitiveBatch>(batch);
        packetLocalIssued = curIssued + 1u;
        if ((packetLocalIssued & 63u) == 0u) flushPacketScope();
        return true;
    }
    bool submitBatch(void* backend, Execute execute, const GSPrimitiveBatch& batch, uint64_t* ticket=nullptr) {
        if (packetScopeState && !ticket && submitBatchInPacket(batch)) return true;
        return submitImpl(backend, execute, [&](GsFifoCommand& dst) { dst.emplace<GSPrimitiveBatch>(batch); }, ticket, 0u);
    }
    bool submit(void* backend,Execute execute,const GsFifoCommand& command,uint64_t* ticket=nullptr) {
        return submitImpl(backend, execute, [&](GsFifoCommand& dst) { dst = command; }, ticket, command.index());
    }
    GsFifoTransferView currentExpectedTransfer(GsFifoTransferView fallback) const noexcept {
        if (auto* state=published.load(std::memory_order_acquire))
            return state->activeExpected.load(std::memory_order_relaxed);
        return fallback;
    }
    bool submitUpload(void* backend,Execute execute,std::span<const uint8_t> payload,
                      GsFifoTransferView expectedView,uint64_t* ticket=nullptr) {
        std::unique_lock session(gsCpuFifoSession.mutex);
        if (!backingAddress || boundObject!=backend || !gsCpuFifoSession.accepting ||
            (gsCpuFifoSession.owner && gsCpuFifoSession.owner!=this))
            return false;
        auto* state=published.load(std::memory_order_acquire);
        if (!state) {
            std::lock_guard lock(creation);
            if (unavailable) return false;
            if (!owned) {
                try {
                    auto next=std::make_unique<State>();
                    next->start(backend,execute);
                    owned=std::move(next);
                } catch (const std::system_error&) { unavailable=true;return false; }
                catch (const std::bad_alloc&) { unavailable=true;return false; }
                published.store(owned.get(),std::memory_order_release);
            }
            state=owned.get();
        }
        gsCpuFifoSession.owner=this;
        const uint64_t curIssued = state->issued.load(std::memory_order_relaxed);
        if (curIssued - state->cachedCompleted == Capacity) {
            state->cachedCompleted = state->completed.load(std::memory_order_acquire);
            if (curIssued - state->cachedCompleted == Capacity && !state->hasFailure.load(std::memory_order_acquire)) {
                std::unique_lock lock(state->mutex);
                state->progressWaiters.fetch_add(1, std::memory_order_seq_cst);
                state->cachedCompleted = state->completed.load(std::memory_order_seq_cst);
                if (curIssued - state->cachedCompleted == Capacity && !state->hasFailure.load(std::memory_order_acquire)) {
                    ++state->capacityWaits;
                    gsCpuFifoTotals.capacityWaits.fetch_add(1,std::memory_order_relaxed);
                    const auto vifWait = Vif1WorkTime::fifoWait(Vif1FifoSite::CapacityUpload);
                    state->progress.wait(lock,[&]{
                        return state->hasFailure.load(std::memory_order_acquire) ||
                               curIssued - state->completed.load(std::memory_order_acquire) < Capacity;
                    });
                    state->cachedCompleted = state->completed.load(std::memory_order_acquire);
                }
                state->progressWaiters.fetch_sub(1, std::memory_order_relaxed);
            }
        }
        if (state->hasFailure.load(std::memory_order_acquire)) {
            std::lock_guard lock(state->mutex);
            if (state->failure) std::rethrow_exception(state->failure);
        }
        const size_t slot=size_t(curIssued & (Capacity - 1));
        GsFifoTinyUpload cmd{};
        cmd.expected=expectedView;
        cmd.bytes.length=static_cast<uint32_t>(payload.size());
        if (payload.size()<=cmd.bytes.inlineBytes.size()) {
            if (!payload.empty()) std::memcpy(cmd.bytes.inlineBytes.data(),payload.data(),payload.size());
            cmd.bytes.externalData=nullptr;
        } else {
            auto& buf=state->bulkPayloads[slot];
            buf.assign(payload.begin(),payload.end());
            cmd.bytes.externalData=buf.data();
        }
        state->commands[slot]=cmd;
        const uint64_t nextIssued = curIssued + 1;
        state->issued.store(nextIssued, std::memory_order_seq_cst);
        if (ticket) *ticket = nextIssued;
        if (nextIssued == 1u) {
            static std::atomic<bool> loggedFirst{false};
            if (!loggedFirst.exchange(true, std::memory_order_relaxed))
                std::fputs("[gs-cpu-worker] accepted first command\n",stderr);
        }
        if (nextIssued - state->flushedSubmitted >= 256u) {
            gsCpuFifoTotals.submitted.fetch_add(nextIssued - state->flushedSubmitted, std::memory_order_relaxed);
            state->flushedSubmitted = nextIssued;
        }
        const auto outstanding = nextIssued - state->cachedCompleted;
        const auto prevHigh = state->highWater.load(std::memory_order_relaxed);
        if (outstanding > prevHigh) {
            state->cachedCompleted = state->completed.load(std::memory_order_relaxed);
            const auto exactOutstanding = nextIssued - state->cachedCompleted;
            if (exactOutstanding > prevHigh) {
                state->highWater.store(exactOutstanding, std::memory_order_relaxed);
                auto high = gsCpuFifoTotals.highWater.load(std::memory_order_relaxed);
                while (high < exactOutstanding && !gsCpuFifoTotals.highWater.compare_exchange_weak(
                    high, exactOutstanding, std::memory_order_relaxed)) {}
            }
        }
        if (state->workerSleeping.load(std::memory_order_seq_cst)) {
            std::lock_guard lock(state->mutex);
            state->ready.notify_one();
        }
        return true;
    }
    void drain(Vif1FifoSite site=Vif1FifoSite::Other,uint64_t through=UINT64_MAX) const {
        auto* state=published.load(std::memory_order_acquire);
        if (!state) return;
        const auto target=through==UINT64_MAX ? state->issued.load(std::memory_order_acquire) : through;
        if (state->completed.load(std::memory_order_acquire) < target && !state->hasFailure.load(std::memory_order_acquire)) {
            std::unique_lock lock(state->mutex);
            state->progressWaiters.fetch_add(1, std::memory_order_seq_cst);
            if (state->completed.load(std::memory_order_seq_cst) < target && !state->hasFailure.load(std::memory_order_acquire)) {
                ++state->drains;
                gsCpuFifoTotals.drains.fetch_add(1,std::memory_order_relaxed);
                const auto vifWait = Vif1WorkTime::fifoWait(site);
                state->progress.wait(lock,[&]{
                    return state->hasFailure.load(std::memory_order_acquire) ||
                           state->completed.load(std::memory_order_acquire) >= target;
                });
            }
            state->progressWaiters.fetch_sub(1, std::memory_order_relaxed);
        }
        if (state->hasFailure.load(std::memory_order_acquire)) {
            std::lock_guard lock(state->mutex);
            if (state->failure) std::rethrow_exception(state->failure);
        }
    }
    Stats stats() const {
        auto* state=published.load(std::memory_order_acquire);
        if (!state) return {};
        std::lock_guard lock(state->mutex);
        return {state->issued.load(std::memory_order_relaxed),
                state->completed.load(std::memory_order_relaxed),
                state->drains,state->capacityWaits,
                state->highWater.load(std::memory_order_relaxed)};
    }
};
}
