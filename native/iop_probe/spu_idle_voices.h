#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <iostream>
#include <functional>
#include <utility>
#include <stdexcept>
#include <type_traits>
#include "spu_envelope.h"
#include "spu_ram_write_port.h"
#include "spu_adpcm.h"
#include "spu_gaussian.h"
#include "spu_reverb_setup.h"
#include "spu_core_mix.h"

// Functional ADPCM voice state. Noise and volume sweeps remain fail-closed.
// Decoded PCM is observable here; no host audio output is established.
class SpuIdleVoices {
    struct Voice {
        std::array<uint16_t,6> parameters{0,0,0x3fff,0,0,0};
        std::array<uint32_t,3> addresses{0x2800,0x2800,0x2801};
        bool loopMode{};
        SpuEnvelope envelope;
        uint32_t pitchFraction{}, decoded{}, consumed{};
        SpuAdpcmDecoder decoder;
        SpuAdpcmDecoder::Samples blockPcm{};
        std::array<int16_t,32> fifo{};
        bool blockLoaded{};
        int32_t output{}, interpolated{};
        bool started{};
    };
    struct Core {
        std::array<Voice,24> voices{};
        std::array<uint32_t,6> masks{0,0,0xffffff,0xffffff,0xffffff,0xffffff};
        uint32_t keyOn{}, keyOff{}, endx{0xffffff}, startedMask{};
        uint16_t mmix{};
        std::array<int32_t,2> input{};
    };
    std::array<Core,2> cores{};
    static constexpr uint32_t CyclesPerSample = 768;
    uint64_t cycle{}, samples{}, released{};
    uint32_t fraction{}, stores{};
    bool enabled{};
    const SpuRamWritePort* ram{};
    uint64_t nonzeroSamples{};
    const SpuVolumeRegisters* mixerVolumes{};
    SpuRamWritePort* outputRam{};
    std::array<SpuCoreMix::Stereo,2> coreOutput{},routedWet{};
    std::function<void(SpuCoreMix::Stereo)> sampleSink;
    bool sinkBound{};
    bool validBlock(uint32_t address,uint8_t* flags=nullptr) const {
        if (!ram) return false;
        const auto base=address&0xffff8;
        const auto header=ram->peek(base);
        const auto blockFlags=uint8_t(header>>8);
        if ((blockFlags&~uint8_t(7)) || ((header>>4)&15)>4) return false;
        if (flags) *flags=blockFlags;
        return true;
    }
    static bool mapped(uint32_t address) {
        if (address<0x1f900000 || address>=0x1f900800 || (address&1)) return false;
        const auto reg=address&0x3ff;
        return reg<0x19a || (reg>=0x1a0 && reg<=0x1a6) ||
            (reg>=0x1c0 && reg<0x2e0) || reg==0x340 || reg==0x342;
    }
    static uint32_t half(uint32_t original,uint32_t reg,uint16_t value) {
        const unsigned shift=(reg&2)*8;
        return (original&~(0xffffu<<shift))|(uint32_t(value)<<shift);
    }
    static uint16_t directGain(uint16_t raw) { return uint16_t(uint32_t(raw)*2); }
public:
    struct Access { uint32_t address,physical; uint16_t value,previous; bool write; };
    SpuIdleVoices() { cores[0].mmix=0xff0; cores[1].mmix=0xffc; }
    void enable(uint64_t modeledCycle,const SpuRamWritePort* memory=nullptr) {
        if (enabled) throw std::runtime_error("Stopped SPU voices already enabled");
        enabled=true; cycle=modeledCycle; ram=memory;
    }
    void bindMixer(const SpuVolumeRegisters& volumes,SpuRamWritePort& memory) {
        if(!enabled || mixerVolumes || ram!=&memory || samples)
            throw std::runtime_error("SPU mixer requires one binding before sample execution");
        mixerVolumes=&volumes;outputRam=&memory;
    }
    const SpuCoreMix::Stereo& mixedPcm(unsigned core) const { return coreOutput.at(core); }
    void bindSampleSink(std::function<void(SpuCoreMix::Stereo)> sink) {
        if(!sink || sinkBound || samples) throw std::runtime_error("SPU sample sink requires one fresh binding");
        sampleSink=std::move(sink);sinkBound=true;
    }
    void clearSampleSink() noexcept { sampleSink=nullptr; }
    const SpuCoreMix::Stereo& wetInput(unsigned core) const { return routedWet.at(core); }
    int32_t voiceOutput(unsigned core,unsigned voice) const { return cores.at(core).voices.at(voice).output; }
    bool allows(uint32_t address,uint32_t opcode,uint32_t value=0) const {
        if (!enabled || !mapped(address)) return false;
        if (opcode==0x21 || opcode==0x25) return true;
        if (opcode!=0x29) return false;
        const auto reg=address&0x3ff;
        if (reg<0x180) {
            const auto field=(reg&15)/2;
            if (field<2) return !(value&0x8000);
            if (field==5) return uint16_t(value)==0;
        }
        if (reg==0x1a0 || reg==0x1a2) {
            const auto& core=cores[(address>>10)&1];
            const uint32_t mask=uint32_t(uint16_t(value))<<((reg&2)*8);
            if (mask&core.masks[1]) {
                std::cerr << "[spu-unsupported-key-on] core=" << ((address>>10)&1)
                          << " mask=0x" << std::hex << mask << " noise=0x" << core.masks[1] << std::dec << '\n';
                return false; // Noise needs a real generator.
            }
            for (unsigned v=0;v<24;++v)
                if ((mask&(1u<<v)) && !validBlock(core.voices[v].addresses[0])) {
                    const auto start=core.voices[v].addresses[0];
                    std::cerr << "[spu-unsupported-key-on] core=" << ((address>>10)&1) << " voice=" << v
                              << " start=0x" << std::hex << start;
                    if (ram) for (unsigned word=0;word<8;++word)
                        std::cerr << " word" << word << "=0x" << ram->peek(((start&0xffff8)+word)&0xfffff);
                    std::cerr << std::dec << '\n';
                    return false;
                }
        }
        return true;
    }
    uint16_t read(uint32_t address) const {
        if (!allows(address,0x25)) throw std::runtime_error("Unsupported stopped-voice read");
        const auto reg=address&0x3ff; const auto& core=cores[(address>>10)&1];
        if (reg<0x180) {
            const auto& voice=core.voices[reg/16]; const auto field=(reg&15)/2;
            return field==5 ? uint16_t(voice.envelope.value) : field<6 ? voice.parameters[field] : directGain(voice.parameters[field-6]);
        }
        if (reg<0x198) return uint16_t(core.masks[(reg-0x180)/4]>>((reg&2)*8));
        if (reg==0x198) return core.mmix;
        if (reg==0x1a0 || reg==0x1a2) return uint16_t(core.keyOn>>((reg&2)*8));
        if (reg==0x1a4 || reg==0x1a6) return uint16_t(core.keyOff>>((reg&2)*8));
        if (reg>=0x1c0 && reg<0x2e0) {
            const auto at=reg-0x1c0, field=(at%12)/2;
            return uint16_t(core.voices[at/12].addresses[field/2]>>((field&1)?0:16));
        }
        return uint16_t(core.endx>>((reg&2)*8));
    }
    uint32_t pendingKeyOff(unsigned core) const { return cores.at(core).keyOff; }
    uint64_t sampleCount() const { return samples; }
    uint64_t stoppedReleaseCount() const { return released; }
    uint32_t retiredStores() const { return stores; }
    int32_t pcm(unsigned core,unsigned voice) const { return cores.at(core).voices.at(voice).interpolated; }
    uint64_t nonzeroSampleCount() const { return nonzeroSamples; }
    const std::array<int32_t,2>& inputPcm(unsigned core) const { return cores.at(core).input; }
    // The IOP timer advances monotonically. Keep the elapsed fraction in the
    // clock until there is a sample to consume, rather than updating it per instruction.
    bool needsSampleAdvance(uint64_t modeledCycle) const {
        return enabled && (modeledCycle < cycle || modeledCycle - cycle >= CyclesPerSample - fraction);
    }
    uint32_t cyclesUntilNextSample(uint64_t modeledCycle) const noexcept {
        if (!enabled) return UINT32_MAX;
        if (modeledCycle < cycle) return 0u;
        const uint64_t elapsed = (modeledCycle - cycle) + fraction;
        if (elapsed >= CyclesPerSample) return 0u;
        return static_cast<uint32_t>(CyclesPerSample - elapsed);
    }
    template<class Input=std::nullptr_t>
    void advanceTo(uint64_t modeledCycle,SpuReverbSetup* effects=nullptr,Input input={}) {
        if (!enabled) return;
        if (modeledCycle<cycle) throw std::runtime_error("SPU sample clock moved backwards");
        const uint64_t elapsed=modeledCycle-cycle+fraction;
        cycle=modeledCycle; fraction=uint32_t(elapsed%CyclesPerSample);
        const uint64_t ticks=elapsed/CyclesPerSample;
        if (!ticks) return;
        const uint64_t firstSample=samples;
        samples+=ticks;
        static const auto gaussian=spuGaussianTable();
        for (uint64_t tick=0;tick<ticks;++tick) {
            std::array<SpuCoreMix::Routed,2> voiceMix{};
            const uint32_t outPos=uint32_t((firstSample+tick)&511);
            std::array<std::array<int32_t,2>,2> inputFrame{};
            if constexpr (!std::is_same_v<Input,std::nullptr_t>)
                for (unsigned c=0;c<2;++c) inputFrame[c]=input(c,firstSample+tick);
            for (auto& core:cores) {
            core.input=inputFrame[unsigned(&core-cores.data())];
            std::array<int32_t,2> wet{}, dry{};
            released+=std::popcount(core.keyOff&0xffffffu);
            core.endx&=~core.keyOn;
            uint32_t activeMask = (core.startedMask | core.keyOn | core.keyOff) & 0xffffffu;
            if (outputRam) {
                if (!(activeMask & (1u << 1)))
                    outputRam->writeWord(((&core==&cores[0])?0x400u:0xc00u)+outPos,0u);
                if (!(activeMask & (1u << 3)))
                    outputRam->writeWord(((&core==&cores[0])?0x600u:0xe00u)+outPos,0u);
            }
            while (activeMask) {
                const unsigned n = unsigned(std::countr_zero(activeMask));
                activeMask &= activeMask - 1u;
                auto& voice=core.voices[n]; const auto bit=1u<<n;
                if (core.keyOff&bit) voice.envelope.release();
                if (core.keyOn&bit) {
                    if ((core.masks[1]&bit) || !validBlock(voice.addresses[0]))
                        throw std::runtime_error("SPU key-on sample changed before retirement boundary");
                    voice.envelope.attack(); voice.loopMode=false;
                    voice.addresses[2]=voice.addresses[0]|1;
                    voice.pitchFraction=voice.decoded=voice.consumed=0; voice.started=true;
                    core.startedMask|=bit;
                    voice.decoder.reset(); voice.fifo.fill(0); voice.blockLoaded=false;
                    voice.output=voice.interpolated=0;
                }
                const auto captureVoice=[&](int32_t value) {
                    if(outputRam && (n==1 || n==3))
                        outputRam->writeWord(((&core==&cores[0])?0x400u:0xc00u)+(n==3?0x200u:0u)+outPos,uint16_t(value));
                };
                if (!voice.started) { captureVoice(0);continue; }
                uint8_t flags{};
                // A released voice still clocks NAX and loop bits. Its former
                // sample RAM may already hold unrelated data. Only a running
                // decoder consumes the ADPCM predictor and sample payload.
                if (!voice.envelope.phase && ram) {
                    flags = uint8_t((ram->peek(voice.addresses[2] & 0xffff8u) >> 8) & 7u);
                } else if ((core.masks[1]&bit) || !validBlock(voice.addresses[2],&flags)) {
                    std::cerr << "[spu-unsupported-stream] core=" << (&core-cores.data()) << " voice=" << n
                              << " phase=" << voice.envelope.phase << " env=" << voice.envelope.value
                              << " pitch=0x" << std::hex << voice.parameters[2]
                              << " start=0x" << voice.addresses[0] << " loop=0x" << voice.addresses[1]
                              << " next=0x" << voice.addresses[2];
                    if (ram) for (unsigned word=0;word<8;++word)
                        std::cerr << " word" << word << "=0x" << ram->peek(((voice.addresses[2]&0xffff8)+word)&0xfffff);
                    std::cerr << std::dec << '\n';
                    throw std::runtime_error("Unsupported SPU ADPCM stream header/noise");
                }
                const auto block=voice.addresses[2]&0xffff8;
                if ((flags&4) && !voice.loopMode)
                    voice.addresses[1]=block;
                if (int32_t(voice.decoded-voice.consumed)<=12) {
                    if (voice.envelope.phase) {
                        if (!voice.blockLoaded) {
                            std::array<uint16_t,8> words{};
                            for (unsigned i=0;i<8;++i) words[i]=ram->peek((block+i)&0xfffff);
                            const auto decoded=voice.decoder.decode(words);
                            if (!decoded) throw std::runtime_error("Unsupported SPU ADPCM block");
                            voice.blockPcm=*decoded; voice.blockLoaded=true;
                        }
                        const unsigned offset=((voice.addresses[2]&7)-1)*4;
                        for (unsigned i=0;i<4;++i)
                            voice.fifo[(voice.decoded+i)%32]=voice.blockPcm.at(offset+i);
                    }
                    voice.decoded+=4;
                    voice.addresses[2]=(voice.addresses[2]+1)&0xfffff;
                    if (!(voice.addresses[2]&7)) {
                        voice.blockLoaded=false;
                        if (flags&1) {
                            core.endx|=bit;
                            voice.addresses[2]=(voice.addresses[1]+1)&0xfffff;
                            if (!(flags&2)) {
                                voice.envelope.phase=0;
                                voice.envelope.value=0;
                            }
                        } else {
                            voice.addresses[2]=(block+9)&0xfffff;
                        }
                    }
                }
                voice.interpolated=0;
                if (voice.envelope.phase) {
                    const auto& coefficients=gaussian[(voice.pitchFraction&0xff0)>>4];
                    for (unsigned i=0;i<4;++i)
                        voice.interpolated+=(int32_t(coefficients[i])*voice.fifo[(voice.consumed+i)%32])>>15;
                }
                voice.envelope.tick(voice.parameters[3],voice.parameters[4]);
                voice.output=(voice.interpolated*voice.envelope.value)>>15;
                captureVoice(voice.output);
                if (voice.output && ++nonzeroSamples<=8)
                    std::cerr << "[spu-adpcm-pcm] core=" << (&core-cores.data()) << " voice=" << n
                              << " pcm=" << voice.interpolated << " envelope=" << voice.envelope.value
                              << " output=" << voice.output << '\n';
                for (unsigned side=0;side<2;++side) {
                    const auto value=(voice.output*int32_t(int16_t(directGain(voice.parameters[side]))))>>15;
                    if (core.masks[3+side*2]&bit) wet[side]+=value;
                    if (core.masks[2+side*2]&bit) dry[side]+=value;
                }
                int32_t pitch=std::min(voice.parameters[2],uint16_t(0x3fff));
                if (n && (core.masks[0]&bit))
                    pitch=std::clamp((pitch*(32768+core.voices[n-1].output))>>15,0,0x3fff);
                voice.pitchFraction+=pitch;
                voice.consumed+=voice.pitchFraction>>12; voice.pitchFraction&=0xfff;
            }
            voiceMix[unsigned(&core-cores.data())]={dry,wet};
            core.keyOn=core.keyOff=0;
            }
            // Both cores decode voices before core0 FX/output writes can affect
            // the SPU RAM seen by core1's decoder in the next sample.
            for(unsigned c=0;c<2;++c) {
            auto& core=cores[c];
            const auto& [dry,wet]=voiceMix[c];
            if(mixerVolumes) {
                for(unsigned side=0;side<2;++side) {
                    outputRam->writeWord(0x1000+c*0x800+side*0x200+outPos,uint16_t(SpuCoreMix::clip(dry[side])));
                    outputRam->writeWord(0x1400+c*0x800+side*0x200+outPos,uint16_t(SpuCoreMix::clip(wet[side])));
                }
                const auto external=c?SpuCoreMix::scale(coreOutput[0],*mixerVolumes,1,4):SpuCoreMix::Stereo{};
                const auto routed=SpuCoreMix::route(dry,wet,core.input,external,core.mmix);
                routedWet[c]=routed.wet;
                if(effects) effects->observeInput(c,routed.wet[0],routed.wet[1]);
                else if(routed.wet[0] || routed.wet[1])
                    throw std::runtime_error("SPU mixed wet input requires an FX owner");
                coreOutput[c]=SpuCoreMix::finish(routed.dry,effects?effects->output(c):SpuCoreMix::Stereo{},*mixerVolumes,c);
                if(!c) for(unsigned side=0;side<2;++side)
                    outputRam->writeWord(0x800+side*0x200+outPos,uint16_t(coreOutput[0][side]));
                continue;
            }
            // Standalone voice-only probes retain their strict zero-input
            // admission guard when the core mixer/volume owner is not bound.
            // Without that binding, never assert zero wet input when it could carry
            // a real nonzero dry signal into core1 (including FX-off history).
            if (effects && &core==&cores[0])
                for (unsigned side=0;side<2;++side)
                    if (((core.mmix&(side?0x400:0x800))?dry[side]:0)+
                        ((core.mmix&(side?0x40:0x80))?core.input[side]:0))
                        if (cores[1].mmix&(side?1:2))
                            throw std::runtime_error("SPU nonzero core0 external wet mixing is unsupported");
            if (effects) effects->observeInput(unsigned(&core-cores.data()),
                std::clamp(((core.mmix&0x200)?wet[0]:0)+((core.mmix&0x20)?core.input[0]:0),-32768,32767),
                std::clamp(((core.mmix&0x100)?wet[1]:0)+((core.mmix&0x10)?core.input[1]:0),-32768,32767));
            if (effects && &core==&cores[0]) for (unsigned side=0;side<2;++side)
                if (effects->output(0)[side] && (cores[1].mmix&(side?1:2)))
                    throw std::runtime_error("SPU nonzero core0 FX external mixing is unsupported");
            }
            if(sampleSink) {
                if(!mixerVolumes) throw std::runtime_error("SPU sample sink requires a bound core mixer");
                sampleSink(coreOutput[1]);
            }
        }
    }
    template<class Memory> Access stage(Memory& memory,uint32_t address,uint32_t physical,
                                       uint32_t opcode,uint32_t value) const {
        if (!allows(physical,opcode,value)) throw std::runtime_error("Unsupported stopped-voice access");
        Access access{address,physical,uint16_t(value),memory.read16(address),opcode==0x29};
        if (!access.write) memory.write16(address,read(physical));
        return access;
    }
    template<class Memory> void complete(Memory& memory,const Access& access,bool exception) {
        memory.write16(access.address,access.previous);
        if (exception || !access.write) return;
        const auto reg=access.physical&0x3ff; auto& core=cores[(access.physical>>10)&1];
        if (reg<0x180) {
            auto& voice=core.voices[reg/16]; const auto field=(reg&15)/2;
            if (field<6) voice.parameters[field]=access.value; // Current-volume writes are ignored by reference.
            if (field==5) voice.envelope.value=access.value;
        } else if (reg<0x198) {
            auto& mask=core.masks[(reg-0x180)/4]; mask=half(mask,reg,access.value);
        } else if (reg==0x198) core.mmix=access.value;
        else if (reg==0x1a0 || reg==0x1a2) core.keyOn=half(core.keyOn,reg,access.value);
        else if (reg==0x1a4 || reg==0x1a6) core.keyOff=half(core.keyOff,reg,access.value);
        else if (reg>=0x1c0 && reg<0x2e0) {
            const auto at=reg-0x1c0, field=(at%12)/2; auto& voice=core.voices[at/12];
            auto& target=voice.addresses[field/2];
            target=(field&1) ? (target&0xf0000)|(access.value&0xfff8) : (uint32_t(access.value&15)<<16)|(target&0xfff8);
            if (field/2==1) voice.loopMode=true;
            if (field/2==2) { target|=1; voice.blockLoaded=false; }
        } else if (reg==0x340) core.endx&=0xff0000;
        else if (reg==0x342) core.endx&=0xffff;
        ++stores;
        if (stores<=16 || stores%256==0)
            std::cerr << "[spu-stopped-voice-store] address=0x" << std::hex << access.physical << " value=0x" << access.value
                      << std::dec << " count=" << stores << "; guest SH retired\n";
    }
};
