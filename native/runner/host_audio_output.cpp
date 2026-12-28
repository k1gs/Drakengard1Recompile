#include "host_audio_output.h"
#include "iop_bridge.h"
#include "raylib.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace drakengard {
namespace {
// Adaptive host-side rate-matching resampler. Keeps guest SPU 100% untouched
// at 48 kHz while eliminating harsh 50 Hz zero-padding buzz when emulation
// runs below 100% PAL speed.
struct HostAudioResampler {
    static constexpr size_t StageCap = 4096; // power of 2
    std::array<int16_t, StageCap * 2> stage{};
    size_t stageRead = 0;
    size_t stageWrite = 0;
    double fracPos = 0.0;
    double rate = 1.0;
    int16_t prevL = 0, prevR = 0;
    int16_t currL = 0, currR = 0;
    bool hasCurr = false;
    bool rawMode = false;

    void reset(bool raw) noexcept {
        stageRead = stageWrite = 0;
        fracPos = 0.0;
        rate = 1.0;
        prevL = prevR = currL = currR = 0;
        hasCurr = false;
        rawMode = raw;
    }

    size_t staged() const noexcept { return stageWrite - stageRead; }

    void refill(HostAudioQueue<>& queue) noexcept {
        const size_t avail = size_t(queue.stats().pending);
        const size_t space = StageCap - staged();
        const size_t want = std::min(avail, space);
        if (!want) return;
        size_t done = 0;
        while (done < want) {
            const size_t idx = stageWrite & (StageCap - 1);
            const size_t chunk = std::min(want - done, StageCap - idx);
            const size_t got = queue.consume(stage.data() + idx * 2, chunk);
            stageWrite += got;
            done += got;
            if (got < chunk) break;
        }
    }

    bool popFrame(int16_t& l, int16_t& r) noexcept {
        if (stageRead == stageWrite) return false;
        const size_t idx = stageRead & (StageCap - 1);
        l = stage[idx * 2];
        r = stage[idx * 2 + 1];
        ++stageRead;
        return true;
    }

    void process(HostAudioQueue<>& queue, int16_t* out, size_t requested) noexcept {
        if (rawMode) {
            queue.consume(out, requested);
            return;
        }
        refill(queue);
        const size_t totalAvail = staged() + size_t(queue.stats().pending);
        constexpr double targetFill = 2400.0; // ~50 ms at 48 kHz
        constexpr double minRate = 0.25;
        constexpr double maxRate = 1.25;

        if (totalAvail < 32 && !hasCurr) {
            // Genuine silence / boot before audio starts: ramp smoothly to 0.
            for (size_t i = 0; i < requested; ++i) {
                prevL = int16_t((int32_t(prevL) * 63) / 64);
                prevR = int16_t((int32_t(prevR) * 63) / 64);
                out[i * 2] = prevL;
                out[i * 2 + 1] = prevR;
            }
            return;
        }

        // Proportional rate controller around targetFill so the ring never
        // starves into hard zero-padding and never overflows on bursts.
        const double error = (double(totalAvail) - targetFill) / targetFill;
        double desiredRate = 1.0 + error * 0.45;
        if (totalAvail < requested) {
            desiredRate = std::min(desiredRate, std::max(minRate, double(totalAvail) / double(std::max<size_t>(requested, 1)) * 0.85));
        }
        desiredRate = std::clamp(desiredRate, minRate, maxRate);
        rate = rate * 0.92 + desiredRate * 0.08;
        if (std::abs(rate - 1.0) < 0.012 && totalAvail > 1600 && totalAvail < 4000) {
            rate = 1.0;
        }

        if (!hasCurr) {
            if (popFrame(currL, currR)) {
                prevL = currL;
                prevR = currR;
                hasCurr = true;
            }
        }

        for (size_t i = 0; i < requested; ++i) {
            while (fracPos >= 1.0) {
                fracPos -= 1.0;
                prevL = currL;
                prevR = currR;
                if (!popFrame(currL, currR)) {
                    refill(queue);
                    if (!popFrame(currL, currR)) {
                        // Gentle decay instead of abrupt hard-zero click.
                        currL = int16_t((int32_t(prevL) * 31) / 32);
                        currR = int16_t((int32_t(prevR) * 31) / 32);
                        fracPos = 0.0;
                        break;
                    }
                }
            }
            const double t = fracPos;
            const double l = double(prevL) + (double(currL) - double(prevL)) * t;
            const double r = double(prevR) + (double(currR) - double(prevR)) * t;
            out[i * 2] = int16_t(std::clamp(int(std::lrint(l)), -32768, 32767));
            out[i * 2 + 1] = int16_t(std::clamp(int(std::lrint(r)), -32768, 32767));
            fracPos += rate;
        }
    }
};

std::atomic<HostAudioQueue<>*> callbackQueue{};
HostAudioResampler callbackResampler{};

void audioCallback(void* buffer,unsigned frames) noexcept {
    if(!buffer || !frames) return;
    auto* pcm=static_cast<int16_t*>(buffer);
    if(auto* queue=callbackQueue.load(std::memory_order_acquire)) callbackResampler.process(*queue,pcm,frames);
    else for(size_t i=0;i<size_t(frames)*2;++i) pcm[i]=0;
}
}
struct HostAudioOutput::Impl {
    // A copied producer closure can keep the closed queue alive during error
    // cleanup; it never retains this object or a backend stream pointer.
    std::shared_ptr<HostAudioQueue<>> queue=std::make_shared<HostAudioQueue<>>();
    AudioStream stream{};
    bool loaded{},ownsCallback{},callbackInstalled{},sourceBound{};
    bool reportedProduction{};
    uint64_t nextNonzeroReport{1};
    Impl() {
        if(!IsAudioDeviceReady()) throw std::runtime_error("SPU host audio device is unavailable");
        try {
            stream=LoadAudioStream(HostAudioQueue<>::SampleRate,16,2);loaded=stream.buffer!=nullptr;
            if(!IsAudioStreamValid(stream)) throw std::runtime_error("Cannot create SPU PCM16 stereo stream");
            HostAudioQueue<>* empty=nullptr;
            if(!callbackQueue.compare_exchange_strong(empty,queue.get()))
                throw std::runtime_error("SPU host audio already has an output owner");
            ownsCallback=true;
            const char* rawEnv = std::getenv("DRAKENGARD_AUDIO_RAW");
            callbackResampler.reset(rawEnv && std::string_view(rawEnv) == "1");
            SetAudioStreamCallback(stream,audioCallback);callbackInstalled=true;
            setCooperativeAudioSink([shared=queue](std::array<int32_t,2> pcm) noexcept { shared->push(pcm); });
            sourceBound=true;
            PlayAudioStream(stream);
            if(!IsAudioStreamPlaying(stream)) throw std::runtime_error("Cannot start SPU host audio stream");
            std::cerr<<"[host-spu-audio] rate=48000 sample_bits=16 channels=2 capacity_frames="<<HostAudioQueue<>::CapacityFrames<<"\n";
        } catch(...) { close();throw; }
    }
    void close() noexcept {
        if(sourceBound) {
            try {setCooperativeAudioSink({});}
            catch(const std::exception& e) {std::cerr<<"[host-spu-audio-detach-error] "<<e.what()<<'\n';}
            sourceBound=false;
        }
        queue->close();
        if(loaded) {
            StopAudioStream(stream);
            // In the pinned raylib backend both device callbacks and callback
            // replacement hold AUDIO.System.lock. This is the in-flight barrier:
            // after it returns no callback can still use the borrowed queue.
            if(callbackInstalled) {SetAudioStreamCallback(stream,nullptr);callbackInstalled=false;}
        }
        if(ownsCallback) {callbackQueue.store(nullptr,std::memory_order_release);ownsCallback=false;}
        if(loaded) {UnloadAudioStream(stream);loaded=false;}
    }
    ~Impl() {
        close();
        const auto s=queue->stats();
        std::cerr<<"[host-spu-audio-result] produced="<<s.produced<<" callback_consumed="<<s.consumed
            <<" nonzero_produced="<<s.nonzeroProduced<<" nonzero_consumed="<<s.nonzeroConsumed
            <<" overflow_dropped="<<s.overflow<<" underrun_silence="<<s.underrun
            <<" writes_after_close="<<s.closedWrites<<" pending_at_stop="<<s.pending<<'\n';
    }
};
HostAudioOutput::HostAudioOutput():impl(std::make_unique<Impl>()) {}
HostAudioOutput::~HostAudioOutput()=default;
HostAudioQueue<>::Stats HostAudioOutput::stats() const noexcept {return impl->queue->stats();}
void HostAudioOutput::reportProgress() {
    const auto s=impl->queue->stats();
    if((!impl->reportedProduction && s.produced) || s.nonzeroConsumed>=impl->nextNonzeroReport) {
        impl->reportedProduction=true;
        if(s.nonzeroConsumed) impl->nextNonzeroReport=s.nonzeroConsumed>UINT64_MAX/2?UINT64_MAX:s.nonzeroConsumed*2;
        std::cerr<<"[host-spu-audio-progress] produced="<<s.produced<<" callback_consumed="<<s.consumed
            <<" nonzero_produced="<<s.nonzeroProduced<<" nonzero_consumed="<<s.nonzeroConsumed
            <<" overflow_dropped="<<s.overflow<<" underrun_silence="<<s.underrun<<'\n';
    }
}
}
