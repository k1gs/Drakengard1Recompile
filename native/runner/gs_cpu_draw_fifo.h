#pragma once
#include "runtime/gs/gs_types.h"
#include "vif1_phase_time.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <exception>
#include <cstdio>
#include <memory>
#include <mutex>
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
    std::atomic<uint64_t> submitted{}, completed{}, drains{}, capacityWaits{}, highWater{};
    std::atomic<uint64_t> tinyBegins{}, tinyUploads{};
};
inline GsCpuFifoTotals gsCpuFifoTotals;
class GsCpuDrawFifo;
struct GsCpuFifoSession {
    std::recursive_mutex mutex;
    bool accepting{};
    bool tinyTransfers{};
    GsCpuDrawFifo* owner{};
    GsCpuDrawFifo* bindings{};
    std::atomic<unsigned> releasedBindings{};
    std::vector<const void*> reinitializedMemories;
    std::atomic<size_t> reinitializedCount{};
};
inline GsCpuFifoSession gsCpuFifoSession;
struct GsFifoClut { GSTex0Reg tex; GSTexClutReg clut; };
struct GsFifoTextureFlush {};
struct GsFifoTinyBegin { GSTransferCommand transfer; };
struct GsFifoTinyUpload { std::array<uint8_t,64> bytes; };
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

// Every queued command owns its data. The worker never takes a frontend lock.
class GsCpuDrawFifo {
    static constexpr size_t Capacity = 1024, Batch = 32;
    using Execute = void(*)(void*,const GsFifoCommand&);
    struct State {
        std::mutex mutex;
        std::condition_variable ready, progress;
        std::array<GsFifoCommand,Capacity> commands{};
        uint64_t issued{},claimed{},completed{},drains{},capacityWaits{},highWater{};
        std::exception_ptr failure;
        bool closing{};
        std::thread worker;
        void start(void* backend, Execute execute) {
            worker=std::thread([this,backend,execute] {
                try {
                    std::array<GsFifoCommand,Batch> batch;
                    for (;;) {
                        size_t count;
                        {
                            std::unique_lock lock(mutex);
                            ready.wait(lock,[&]{return closing || claimed<issued;});
                            if (claimed==issued) return;
                            count=size_t(std::min<uint64_t>(Batch, issued-claimed));
                            for (size_t i=0;i<count;++i)
                                batch[i]=commands[(claimed+i)%Capacity];
                            claimed+=count;
                        }
                        for (size_t i=0;i<count;++i) execute(backend,batch[i]);
                        {
                            std::lock_guard lock(mutex);
                            completed+=count;
                            gsCpuFifoTotals.completed.fetch_add(count,std::memory_order_relaxed);
                            progress.notify_all();
                        }
                    }
                } catch (...) {
                    std::lock_guard lock(mutex);
                    failure=std::current_exception();
                    progress.notify_all();
                }
            });
        }
        ~State() {
            {
                std::lock_guard lock(mutex);
                closing=true;
                ready.notify_one();
            }
            if (worker.joinable()) worker.join();
        }
    };
    mutable std::mutex creation;
    mutable std::unique_ptr<State> owned;
    mutable std::atomic<State*> published{};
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
        if (!start()) return false;
        gsCpuFifoSession.accepting=true;
        gsCpuFifoSession.tinyTransfers=scale==3 && tinyRequested();
        gsCpuFifoSession.owner=nullptr;
        gsCpuFifoTotals.highWater.store(0,std::memory_order_relaxed);
        return true;
    }
    template<class Stop> static void closeSession(Stop stop) {
        if (!requested()) { stop();return; }
        std::lock_guard lock(gsCpuFifoSession.mutex);
        gsCpuFifoSession.accepting=false;
        gsCpuFifoSession.tinyTransfers=false;
        auto* previous=std::exchange(gsCpuFifoSession.owner,nullptr);
        // The worker never takes the session lock, or the frontend state/lifetime locks.
        // Draining before taking the capture mutex prevents an old draw reaching the next arm.
        try { if (previous) previous->drain(); }
        catch (...) { stop();throw; }
        stop();
    }
    static void beforeBackingRelease(const void* address,const void* reinitializingMemory=nullptr) {
        if (!address || !requested()) return;
        std::lock_guard gate(gsCpuFifoSession.mutex);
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
    bool submit(void* backend,Execute execute,const GsFifoCommand& command,uint64_t* ticket=nullptr) {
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
        std::unique_lock lock(state->mutex);
        if (state->issued-state->completed==Capacity && !state->failure) {
            ++state->capacityWaits;
            gsCpuFifoTotals.capacityWaits.fetch_add(1,std::memory_order_relaxed);
            constexpr std::array sites{Vif1FifoSite::CapacityDraw,Vif1FifoSite::CapacityClut,Vif1FifoSite::CapacityTexFlush,
                                       Vif1FifoSite::CapacityBegin,Vif1FifoSite::CapacityUpload};
            static_assert(sites.size()==std::variant_size_v<GsFifoCommand>);
            const auto vifWait = Vif1WorkTime::fifoWait(sites[command.index()]);
            state->progress.wait(lock,[&]{return state->failure || state->issued-state->completed<Capacity;});
        }
        if (state->failure) std::rethrow_exception(state->failure);
        const bool sleeping=state->claimed==state->issued;
        state->commands[state->issued%Capacity]=command;
        ++state->issued;
        if (ticket) *ticket=state->issued;
        if (gsCpuFifoTotals.submitted.fetch_add(1,std::memory_order_relaxed)==0)
            std::fputs("[gs-cpu-worker] accepted first command\n",stderr);
        state->highWater=std::max(state->highWater,state->issued-state->completed);
        auto high=gsCpuFifoTotals.highWater.load(std::memory_order_relaxed);
        const auto outstanding=state->issued-state->completed;
        while (high<outstanding && !gsCpuFifoTotals.highWater.compare_exchange_weak(
            high,outstanding,std::memory_order_relaxed)) {}
        if (sleeping) state->ready.notify_one();
        return true;
    }
    void drain(Vif1FifoSite site=Vif1FifoSite::Other,uint64_t through=UINT64_MAX) const {
        auto* state=published.load(std::memory_order_acquire);
        if (!state) return;
        std::unique_lock lock(state->mutex);
        const auto target=through==UINT64_MAX ? state->issued : through;
        if (state->completed<target && !state->failure) {
            ++state->drains;
            gsCpuFifoTotals.drains.fetch_add(1,std::memory_order_relaxed);
            const auto vifWait = Vif1WorkTime::fifoWait(site);
            state->progress.wait(lock,[&]{return state->failure || state->completed>=target;});
        }
        if (state->failure) std::rethrow_exception(state->failure);
    }
    Stats stats() const {
        auto* state=published.load(std::memory_order_acquire);
        if (!state) return {};
        std::lock_guard lock(state->mutex);
        return {state->issued,state->completed,state->drains,state->capacityWaits,state->highWater};
    }
};
}
