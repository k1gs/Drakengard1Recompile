#include "ee_vu_minmax.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {
using Bits=std::array<uint32_t,4>;
__m128 vector(const Bits& b) { return _mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b.data()))); }
Bits bits(__m128 v) { Bits b;_mm_storeu_si128(reinterpret_cast<__m128i*>(b.data()),_mm_castps_si128(v));return b; }
void require(bool ok,const char* message) { if(!ok)throw std::runtime_error(message); }
void ordering() {
    // Explicit numeric order in VU's signed-magnitude comparison domain.
    constexpr std::array<uint32_t,21> ordered{
        0xffffffff,0xffc00000,0xff800001,0xff800000,0xff7fffff,
        0xbf800000,0x80800000,0x807fffff,0x80000001,0x80000000,
        0x00000000,0x00000001,0x007fffff,0x00800000,0x3f800000,
        0x7f7fffff,0x7f800000,0x7f800001,0x7fc00000,0x7ffffffe,0x7fffffff};
    const auto csr=_mm_getcsr();_mm_setcsr(csr&~0x3fu);
    for(unsigned i=0;i<ordered.size();++i)for(unsigned j=0;j<ordered.size();++j) {
        Bits a,b,minimum,maximum;
        for(unsigned c=0;c<4;++c) {
            const auto x=(i+c)%ordered.size(),y=(j+2*c)%ordered.size();
            a[c]=ordered[x];b[c]=ordered[y];minimum[c]=ordered[x<y?x:y];maximum[c]=ordered[x>y?x:y];
        }
        require(bits(drakengard::vuMin(vector(a),vector(b)))==minimum,"VMINI bit order mismatch");
        require(bits(drakengard::vuMax(vector(a),vector(b)))==maximum,"VMAX bit order mismatch");
    }
    const auto exceptions=_mm_getcsr()&0x3fu;_mm_setcsr(csr);
    require(exceptions==0,"VU min/max changed host floating-point exception flags");
}
void activation() {
    // Synthetic box: a PS2 negative-maximum Y bound is not an IEEE NaN.
    const Bits lower{0xc0800000,0xffffffff,0xc1000000,0x3f800000};
    const Bits upper{0x40800000,0,0x41000000,0x3f800000};
    const Bits inside{0x3f800000,0,0x40000000,0x3f800000};
    const auto clamp=[&](const Bits& p) { return bits(drakengard::vuMax(drakengard::vuMin(vector(p),vector(upper)),vector(lower))); };
    require(clamp(inside)==inside,"valid activation point rejected by negative-maximum bound");
    auto outside=inside;outside[0]=0x41800000;
    auto expected=inside;expected[0]=upper[0];
    require(clamp(outside)==expected,"outside point not clamped to boundary");
    require(clamp(lower)==lower && clamp(upper)==upper,"inclusive box boundary changed");
}
}
int main() {
    try { ordering();activation();std::cout<<"VU min/max bit order and activation predicate passed\n";return 0; }
    catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
}
