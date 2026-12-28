#include "ee_mmi_halfword.h"
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
struct Context { uint64_t hi{},lo{},hi1{},lo1{}; };
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
uint32_t interpolate(uint32_t a,uint32_t b,int16_t factor){
    Context ctx;
    const auto zero=_mm_setzero_si128();
    const auto start=_mm_unpacklo_epi8(_mm_cvtsi32_si128(static_cast<int32_t>(a)),zero);
    const auto end=_mm_unpacklo_epi8(_mm_cvtsi32_si128(static_cast<int32_t>(b)),zero);
    const auto even=drakengard::eePmulth(&ctx,_mm_sub_epi16(end,start),_mm_set1_epi16(factor));
    const auto odd=drakengard::eePmfhlUw(&ctx);
    const auto delta=drakengard::eePinteh(_mm_srai_epi32(odd,12),_mm_srai_epi32(even,12));
    const auto result=_mm_min_epi16(_mm_max_epi16(_mm_adds_epi16(start,delta),zero),_mm_set1_epi16(255));
    return static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_packus_epi16(result,zero)));
}
}
int main(){
    try {
        constexpr std::array<int16_t,8> a{-32768,32767,-300,1,1234,-45,99,-2};
        constexpr std::array<int16_t,8> b{-32768,-32768,400,-2,-2345,-30,88,32767};
        std::array<int32_t,8> expected{};
        for(unsigned i=0;i<8;++i)expected[i]=static_cast<int32_t>(a[i])*b[i];
        __m128i rs,rt;std::memcpy(&rs,a.data(),16);std::memcpy(&rt,b.data(),16);
        Context ctx;const auto even=drakengard::eePmulth(&ctx,rs,rt);const auto odd=drakengard::eePmfhlUw(&ctx);
        std::array<int32_t,4> evenWords,oddWords;std::memcpy(evenWords.data(),&even,16);std::memcpy(oddWords.data(),&odd,16);
        for(unsigned i=0;i<4;++i){check(evenWords[i]==expected[i*2],"PMULTH lost independent signed even product");check(oddWords[i]==expected[i*2+1],"PMFHL.UW lost odd product or secondary accumulator half");}
        std::array<uint64_t,4> packed{ctx.lo,ctx.hi,ctx.lo1,ctx.hi1};
        std::array<int32_t,8> all;std::memcpy(all.data(),packed.data(),32);check(all==expected,"PMULTH HI/LO mapping disagrees with all eight products");
        rs=drakengard::eePmulth(&ctx,rs,rt);std::array<int32_t,4> aliased;std::memcpy(aliased.data(),&rs,16);check(aliased==evenWords,"PMULTH destination/source alias changed products");
        __m128i va,vb;std::memcpy(&va,a.data(),16);std::memcpy(&vb,b.data(),16);const auto interleaved=drakengard::eePinteh(va,vb);
        std::array<int16_t,8> h;std::memcpy(h.data(),&interleaved,16);
        for(unsigned i=0;i<4;++i){check(h[2*i]==b[2*i] && h[2*i+1]==a[2*i],"PINTEH did not interleave even halfwords");}
        check(interpolate(0x00808080,0x80808080,4096)==0x80808080,"Opaque interpolation endpoint lost alpha");
        uint32_t seed=0x51e27019;
        for(unsigned n=0;n<64;++n){seed=seed*1664525u+1013904223u;const uint32_t start=seed;seed=seed*1664525u+1013904223u;const uint32_t end=seed;
            for(int16_t factor:std::array<int16_t,8>{-4096,0,1,2048,4095,4096,8192,16384}){
                uint32_t scalar=0;for(unsigned c=0;c<4;++c){int s=(start>>(8*c))&255,e=(end>>(8*c))&255;int value=s+((e-s)*factor>>12);if(value<0)value=0;if(value>255)value=255;scalar|=static_cast<uint32_t>(value)<<(8*c);}
                check(interpolate(start,end,factor)==scalar,"Packed interpolation disagrees with signed fixed-point channel semantics");
            }
        }
        std::cout<<"PASS independent signed lane products/full HI-LO state/alias/even interleave/opaque alpha and clamped fixed-point channels\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
