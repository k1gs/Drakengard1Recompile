#pragma once

#include "runtime/ps2_vu1.h"
#include "vu_upper_operands.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#if defined(_WIN32) && defined(_M_X64)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#define DRAKENGARD_VU1_JIT_SUPPORTED 1
#else
#define DRAKENGARD_VU1_JIT_SUPPORTED 0
#endif

namespace drakengard {

#if DRAKENGARD_VU1_JIT_SUPPORTED

// ============================================================================
// Minimal x86-64 / SSE2 machine-code emitter (Windows x64 ABI)
// ============================================================================
class X64Emitter {
public:
    enum Reg : uint8_t {
        RAX = 0, RCX = 1, RDX = 2, RBX = 3,
        RSP = 4, RBP = 5, RSI = 6, RDI = 7,
        R8  = 8, R9  = 9, R10 = 10, R11 = 11,
        R12 = 12, R13 = 13, R14 = 14, R15 = 15
    };
    enum Xmm : uint8_t {
        XMM0 = 0, XMM1 = 1, XMM2 = 2, XMM3 = 3,
        XMM4 = 4, XMM5 = 5, XMM6 = 6, XMM7 = 7,
        XMM8 = 8, XMM9 = 9, XMM10 = 10, XMM11 = 11,
        XMM12 = 12, XMM13 = 13, XMM14 = 14, XMM15 = 15
    };
    enum Cond : uint8_t {
        CC_E  = 0x4, CC_NE = 0x5,
        CC_B  = 0x2, CC_AE = 0x3, CC_BE = 0x6, CC_A = 0x7,
        CC_L  = 0xC, CC_GE = 0xD, CC_LE = 0xE, CC_G = 0xF
    };

    struct Fixup {
        size_t patchOffset;
        uint32_t labelId;
    };

    std::vector<uint8_t> code;
    std::vector<size_t> labels;
    std::vector<Fixup> fixups;

    X64Emitter() { code.reserve(16384); }

    uint32_t createLabel() {
        const uint32_t id = static_cast<uint32_t>(labels.size());
        labels.push_back(SIZE_MAX);
        return id;
    }
    void bind(uint32_t id) { labels[id] = code.size(); }

    bool patchAll() {
        for (const auto& f : fixups) {
            if (f.labelId >= labels.size() || labels[f.labelId] == SIZE_MAX)
                return false;
            const int64_t rel = static_cast<int64_t>(labels[f.labelId]) - static_cast<int64_t>(f.patchOffset + 4);
            if (rel < INT32_MIN || rel > INT32_MAX) return false;
            const int32_t rel32 = static_cast<int32_t>(rel);
            std::memcpy(code.data() + f.patchOffset, &rel32, 4);
        }
        return true;
    }

    void u8(uint8_t v) { code.push_back(v); }
    void u32(uint32_t v) {
        const size_t p = code.size();
        code.resize(p + 4);
        std::memcpy(code.data() + p, &v, 4);
    }
    void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
    void u64(uint64_t v) {
        const size_t p = code.size();
        code.resize(p + 8);
        std::memcpy(code.data() + p, &v, 8);
    }

    void rex(bool w, bool r, bool x, bool b, bool force = false) {
        const uint8_t v = 0x40u | (w ? 8u : 0u) | (r ? 4u : 0u) | (x ? 2u : 0u) | (b ? 1u : 0u);
        if (v != 0x40u || force) u8(v);
    }
    void modrm(uint8_t mod, uint8_t reg, uint8_t rm) {
        u8(static_cast<uint8_t>((mod << 6) | ((reg & 7u) << 3) | (rm & 7u)));
    }
    void sib(uint8_t scale, uint8_t idx, uint8_t base) {
        u8(static_cast<uint8_t>((scale << 6) | ((idx & 7u) << 3) | (base & 7u)));
    }
    void emitMem(uint8_t reg, Reg base, int32_t disp) {
        const uint8_t b = base & 7u;
        if (disp == 0 && b != 5u) {
            modrm(0, reg, b);
            if (b == 4u) sib(0, 4, 4);
        } else if (disp >= -128 && disp <= 127) {
            modrm(1, reg, b);
            if (b == 4u) sib(0, 4, 4);
            u8(static_cast<uint8_t>(static_cast<int8_t>(disp)));
        } else {
            modrm(2, reg, b);
            if (b == 4u) sib(0, 4, 4);
            i32(disp);
        }
    }
    void emitMemIdx(uint8_t reg, Reg base, Reg idx, uint8_t scaleShift, int32_t disp) {
        const uint8_t b = base & 7u;
        const uint8_t x = idx & 7u;
        if (disp == 0 && b != 5u) {
            modrm(0, reg, 4);
            sib(scaleShift, x, b);
        } else if (disp >= -128 && disp <= 127) {
            modrm(1, reg, 4);
            sib(scaleShift, x, b);
            u8(static_cast<uint8_t>(static_cast<int8_t>(disp)));
        } else {
            modrm(2, reg, 4);
            sib(scaleShift, x, b);
            i32(disp);
        }
    }

    // Prologue / Epilogue / Control
    void push(Reg r) { if (r >= 8) u8(0x41); u8(static_cast<uint8_t>(0x50 + (r & 7))); }
    void pop(Reg r)  { if (r >= 8) u8(0x41); u8(static_cast<uint8_t>(0x58 + (r & 7))); }
    void ret()       { u8(0xC3); }

    void sub_rsp(int32_t imm) { rex(true, false, false, false); u8(0x81); modrm(3, 5, RSP); i32(imm); }
    void add_rsp(int32_t imm) { rex(true, false, false, false); u8(0x81); modrm(3, 0, RSP); i32(imm); }

    // 64-bit GPR
    void mov64_rr(Reg dst, Reg src) { rex(true, src >= 8, false, dst >= 8); u8(0x89); modrm(3, src, dst); }
    void mov64_ri(Reg dst, uint64_t imm) { rex(true, false, false, dst >= 8); u8(static_cast<uint8_t>(0xB8 + (dst & 7))); u64(imm); }
    void mov64_rm(Reg dst, Reg base, int32_t disp) { rex(true, dst >= 8, false, base >= 8); u8(0x8B); emitMem(dst, base, disp); }
    void mov64_mr(Reg base, int32_t disp, Reg src) { rex(true, src >= 8, false, base >= 8); u8(0x89); emitMem(src, base, disp); }
    void mov64_rm_idx(Reg dst, Reg base, Reg idx, uint8_t scaleShift, int32_t disp = 0) {
        rex(true, dst >= 8, idx >= 8, base >= 8); u8(0x8B); emitMemIdx(dst, base, idx, scaleShift, disp);
    }
    void lea64(Reg dst, Reg base, int32_t disp) { rex(true, dst >= 8, false, base >= 8); u8(0x8D); emitMem(dst, base, disp); }
    void add64_ri(Reg dst, int32_t imm) { rex(true, false, false, dst >= 8); u8(0x81); modrm(3, 0, dst); i32(imm); }
    void sub64_ri(Reg dst, int32_t imm) { rex(true, false, false, dst >= 8); u8(0x81); modrm(3, 5, dst); i32(imm); }
    void add64_mr(Reg base, int32_t disp, int32_t imm) { rex(true, false, false, base >= 8); u8(0x81); emitMem(0, base, disp); i32(imm); }
    void test64_rr(Reg a, Reg b) { rex(true, b >= 8, false, a >= 8); u8(0x85); modrm(3, b, a); }

    // 32-bit GPR
    void mov32_rr(Reg dst, Reg src) { rex(false, src >= 8, false, dst >= 8); u8(0x89); modrm(3, src, dst); }
    void mov32_ri(Reg dst, uint32_t imm) { rex(false, false, false, dst >= 8); u8(static_cast<uint8_t>(0xB8 + (dst & 7))); u32(imm); }
    void mov32_rm(Reg dst, Reg base, int32_t disp) { rex(false, dst >= 8, false, base >= 8); u8(0x8B); emitMem(dst, base, disp); }
    void mov32_mr(Reg base, int32_t disp, Reg src) { rex(false, src >= 8, false, base >= 8); u8(0x89); emitMem(src, base, disp); }
    void mov32_mi(Reg base, int32_t disp, uint32_t imm) { rex(false, false, false, base >= 8); u8(0xC7); emitMem(0, base, disp); u32(imm); }
    void mov32_rm_idx(Reg dst, Reg base, Reg idx, int32_t disp = 0) {
        rex(false, dst >= 8, idx >= 8, base >= 8); u8(0x8B); emitMemIdx(dst, base, idx, 0, disp);
    }
    void mov32_mr_idx(Reg base, Reg idx, int32_t disp, Reg src) {
        rex(false, src >= 8, idx >= 8, base >= 8); u8(0x89); emitMemIdx(src, base, idx, 0, disp);
    }
    void movsx16_rr(Reg dst, Reg src) { rex(false, dst >= 8, false, src >= 8); u8(0x0F); u8(0xBF); modrm(3, dst, src); }
    void movzx16_rr(Reg dst, Reg src) { rex(false, dst >= 8, false, src >= 8); u8(0x0F); u8(0xB7); modrm(3, dst, src); }
    void add32_rr(Reg dst, Reg src) { rex(false, src >= 8, false, dst >= 8); u8(0x01); modrm(3, src, dst); }
    void sub32_rr(Reg dst, Reg src) { rex(false, src >= 8, false, dst >= 8); u8(0x29); modrm(3, src, dst); }
    void and32_rr(Reg dst, Reg src) { rex(false, src >= 8, false, dst >= 8); u8(0x21); modrm(3, src, dst); }
    void or32_rr(Reg dst, Reg src)  { rex(false, src >= 8, false, dst >= 8); u8(0x09); modrm(3, src, dst); }
    void xor32_rr(Reg dst, Reg src) { rex(false, src >= 8, false, dst >= 8); u8(0x31); modrm(3, src, dst); }
    void add32_ri(Reg dst, int32_t imm) { rex(false, false, false, dst >= 8); u8(0x81); modrm(3, 0, dst); i32(imm); }
    void sub32_ri(Reg dst, int32_t imm) { rex(false, false, false, dst >= 8); u8(0x81); modrm(3, 5, dst); i32(imm); }
    void and32_ri(Reg dst, uint32_t imm) { rex(false, false, false, dst >= 8); u8(0x81); modrm(3, 4, dst); u32(imm); }
    void or32_ri(Reg dst, uint32_t imm)  { rex(false, false, false, dst >= 8); u8(0x81); modrm(3, 1, dst); u32(imm); }
    void shl32_ri(Reg dst, uint8_t imm) { rex(false, false, false, dst >= 8); u8(0xC1); modrm(3, 4, dst); u8(imm); }
    void shr32_ri(Reg dst, uint8_t imm) { rex(false, false, false, dst >= 8); u8(0xC1); modrm(3, 5, dst); u8(imm); }
    void cmp32_rr(Reg a, Reg b) { rex(false, b >= 8, false, a >= 8); u8(0x39); modrm(3, b, a); }
    void cmp32_ri(Reg a, int32_t imm) { rex(false, false, false, a >= 8); u8(0x81); modrm(3, 7, a); i32(imm); }
    void test32_rr(Reg a, Reg b) { rex(false, b >= 8, false, a >= 8); u8(0x85); modrm(3, b, a); }
    void test32_ri(Reg a, uint32_t imm) { rex(false, false, false, a >= 8); u8(0xF7); modrm(3, 0, a); u32(imm); }
    void setcc(Cond cc, Reg dst) {
        rex(false, false, false, dst >= 8, dst >= 4);
        u8(0x0F); u8(static_cast<uint8_t>(0x90 + cc)); modrm(3, 0, dst);
    }
    void movzx8_rr(Reg dst, Reg src) {
        rex(false, dst >= 8, false, src >= 8, src >= 4);
        u8(0x0F); u8(0xB6); modrm(3, dst, src);
    }

    // Branches & calls
    void jmp(uint32_t labelId) {
        u8(0xE9);
        fixups.push_back({code.size(), labelId});
        i32(0);
    }
    void jcc(Cond cc, uint32_t labelId) {
        u8(0x0F); u8(static_cast<uint8_t>(0x80 + cc));
        fixups.push_back({code.size(), labelId});
        i32(0);
    }
    void jmp_r(Reg r) { rex(false, false, false, r >= 8); u8(0xFF); modrm(3, 4, r); }
    void call_m(Reg base, int32_t disp) { rex(false, false, false, base >= 8); u8(0xFF); emitMem(2, base, disp); }

    // MXCSR
    void stmxcsr(Reg base, int32_t disp) { rex(false, false, false, base >= 8); u8(0x0F); u8(0xAE); emitMem(3, base, disp); }
    void ldmxcsr(Reg base, int32_t disp) { rex(false, false, false, base >= 8); u8(0x0F); u8(0xAE); emitMem(2, base, disp); }

    // SSE2
    void movups_xm(Xmm dst, Reg base, int32_t disp) { rex(false, dst >= 8, false, base >= 8); u8(0x0F); u8(0x10); emitMem(dst, base, disp); }
    void movups_mx(Reg base, int32_t disp, Xmm src) { rex(false, src >= 8, false, base >= 8); u8(0x0F); u8(0x11); emitMem(src, base, disp); }
    void movups_xm_idx(Xmm dst, Reg base, Reg idx, int32_t disp = 0) {
        rex(false, dst >= 8, idx >= 8, base >= 8); u8(0x0F); u8(0x10); emitMemIdx(dst, base, idx, 0, disp);
    }
    void movups_mx_idx(Reg base, Reg idx, int32_t disp, Xmm src) {
        rex(false, src >= 8, idx >= 8, base >= 8); u8(0x0F); u8(0x11); emitMemIdx(src, base, idx, 0, disp);
    }
    void movaps_xx(Xmm dst, Xmm src) { rex(false, dst >= 8, false, src >= 8); u8(0x0F); u8(0x28); modrm(3, dst, src); }
    void movss_xm(Xmm dst, Reg base, int32_t disp) { u8(0xF3); rex(false, dst >= 8, false, base >= 8); u8(0x0F); u8(0x10); emitMem(dst, base, disp); }
    void movss_mx(Reg base, int32_t disp, Xmm src) { u8(0xF3); rex(false, src >= 8, false, base >= 8); u8(0x0F); u8(0x11); emitMem(src, base, disp); }
    void movss_xx(Xmm dst, Xmm src) { u8(0xF3); rex(false, dst >= 8, false, src >= 8); u8(0x0F); u8(0x10); modrm(3, dst, src); }
    void movd_xr(Xmm dst, Reg src) { u8(0x66); rex(false, dst >= 8, false, src >= 8); u8(0x0F); u8(0x6E); modrm(3, dst, src); }
    void movd_rx(Reg dst, Xmm src) { u8(0x66); rex(false, src >= 8, false, dst >= 8); u8(0x0F); u8(0x7E); modrm(3, src, dst); }

    void sse2_op(uint8_t op, Xmm dst, Xmm src) { rex(false, dst >= 8, false, src >= 8); u8(0x0F); u8(op); modrm(3, dst, src); }
    void addps(Xmm d, Xmm s)  { sse2_op(0x58, d, s); }
    void subps(Xmm d, Xmm s)  { sse2_op(0x5C, d, s); }
    void mulps(Xmm d, Xmm s)  { sse2_op(0x59, d, s); }
    void andps(Xmm d, Xmm s)  { sse2_op(0x54, d, s); }
    void andnps(Xmm d, Xmm s) { sse2_op(0x55, d, s); }
    void orps(Xmm d, Xmm s)   { sse2_op(0x56, d, s); }
    void xorps(Xmm d, Xmm s)  { sse2_op(0x57, d, s); }
    void shufps(Xmm d, Xmm s, uint8_t imm) { sse2_op(0xC6, d, s); u8(imm); }
    void pshufd(Xmm d, Xmm s, uint8_t imm) { u8(0x66); rex(false, d >= 8, false, s >= 8); u8(0x0F); u8(0x70); modrm(3, d, s); u8(imm); }
    void cmpps(Xmm d, Xmm s, uint8_t imm)  { sse2_op(0xC2, d, s); u8(imm); } // 0=EQ, 1=LT, 6=NLE(GT)
    void movmskps(Reg dst, Xmm src) { rex(false, dst >= 8, false, src >= 8); u8(0x0F); u8(0x50); modrm(3, dst, src); }
    void cvtdq2ps(Xmm d, Xmm s) { sse2_op(0x5B, d, s); }
    void cvtdq2ps_xm(Xmm dst, Reg base, int32_t disp) { rex(false, dst >= 8, false, base >= 8); u8(0x0F); u8(0x5B); emitMem(dst, base, disp); }
    void pand(Xmm d, Xmm s)   { u8(0x66); sse2_op(0xDB, d, s); }
    void pandn(Xmm d, Xmm s)  { u8(0x66); sse2_op(0xDF, d, s); }
    void por(Xmm d, Xmm s)    { u8(0x66); sse2_op(0xEB, d, s); }
    void pxor(Xmm d, Xmm s)   { u8(0x66); sse2_op(0xEF, d, s); }
    void pcmpeqd(Xmm d, Xmm s){ u8(0x66); sse2_op(0x76, d, s); }
};

// ============================================================================
// VU1 JIT Runtime Context
// ============================================================================
enum VuJitExitReason : uint32_t {
    VU_JIT_EXIT_ENDED    = 0u,
    VU_JIT_EXIT_BUDGET   = 1u,
    VU_JIT_EXIT_FALLBACK = 2u
};

struct alignas(16) VuJitContext {
    VU1State* state = nullptr;
    uint8_t* vuData = nullptr;
    uint32_t dataMask = 0x3FFFu;
    uint32_t codeMask = 0x3FF8u;
    int64_t remainingCycles = 0;
    uint64_t cyclesExecuted = 0;
    void* interpreter = nullptr;
    void* const* jumpTable = nullptr;
    uint32_t jumpTableCount = 0;
    uint32_t exitPc = 0;
    uint32_t exitReason = VU_JIT_EXIT_FALLBACK;
    uint32_t branchTaken = 0;
    uint32_t branchTarget = 0;
    float pendingQ = 0.0f;
    uint32_t qCountdown = 0;
    uint32_t qStatusDi = 0;
    uint32_t macPipe[4]{};
    uint32_t clipPipe[4]{};
    int32_t savedVi = 0;
    uint32_t savedViReg = 0;
    uint32_t savedViValid = 0;
    uint32_t pad0 = 0;

    // C++ callbacks
    void (*fnXgkick)(VuJitContext* ctx, uint32_t qwordAddr, uint32_t pc) = nullptr;
    void (*fnDiv)(VuJitContext* ctx, float num, float den) = nullptr;
    void (*fnSqrt)(VuJitContext* ctx, float val) = nullptr;
    void (*fnRsqrt)(VuJitContext* ctx, float num, float rad) = nullptr;
    void (*fnFtoi)(float* dst, const float* src, uint32_t scaleIdx, uint32_t destMask) = nullptr;
    void (*fnClip)(VuJitContext* ctx, const float* fs, float ftW) = nullptr;

    // SSE2 constants
    alignas(16) uint32_t destMasks[16][4]{};
    alignas(16) float itofScales[4][4]{};
    alignas(16) uint32_t absMask[4]{};
    alignas(16) uint32_t expMask[4]{};
    alignas(16) uint32_t signMask[4]{};
    alignas(16) uint32_t maxMag[4]{};
    alignas(16) uint32_t vf0Const[4]{};
    alignas(16) uint32_t zeroVec[4]{};

    VuJitContext() {
        for (uint32_t m = 0; m < 16u; ++m) {
            destMasks[m][0] = (m & 8u) ? 0xFFFFFFFFu : 0u;
            destMasks[m][1] = (m & 4u) ? 0xFFFFFFFFu : 0u;
            destMasks[m][2] = (m & 2u) ? 0xFFFFFFFFu : 0u;
            destMasks[m][3] = (m & 1u) ? 0xFFFFFFFFu : 0u;
        }
        const float scales[4] = {1.0f, 1.0f / 16.0f, 1.0f / 4096.0f, 1.0f / 32768.0f};
        for (int s = 0; s < 4; ++s)
            for (int c = 0; c < 4; ++c) itofScales[s][c] = scales[s];
        for (int c = 0; c < 4; ++c) {
            absMask[c]  = 0x7FFFFFFFu;
            expMask[c]  = 0x7F800000u;
            signMask[c] = 0x80000000u;
            maxMag[c]   = 0x7F7FFFFFu;
            zeroVec[c]  = 0u;
        }
        vf0Const[0] = 0u;
        vf0Const[1] = 0u;
        vf0Const[2] = 0u;
        vf0Const[3] = 0x3F800000u;
    }
};

// Bit-exact C++ helpers invoked by JIT for rare/tricky ops
inline float vuJitNormalizeResultScalar(float value) noexcept {
    uint32_t bits = std::bit_cast<uint32_t>(value);
    const uint32_t exp = bits & 0x7F800000u;
    if (exp == 0u)
        bits &= 0x80000000u;
    else if (exp == 0x7F800000u)
        bits = (bits & 0x80000000u) | 0x7F7FFFFFu;
    return std::bit_cast<float>(bits);
}

inline void vuJitHelperDiv(VuJitContext* ctx, float numRaw, float denRaw) noexcept {
    if (ctx->qCountdown > 0u) {
        ctx->state->q = ctx->pendingQ;
        ctx->qCountdown = 0u;
    }
    const float num = normalizeVuOperand(numRaw);
    const float den = normalizeVuOperand(denRaw);
    uint32_t statusDi = 0u;
    float result = 0.0f;
    if (den == 0.0f) {
        statusDi = num == 0.0f ? 0x10u : 0x20u;
        result = std::signbit(num) != std::signbit(den)
                     ? -std::numeric_limits<float>::max()
                     : std::numeric_limits<float>::max();
    } else {
        result = num / den;
    }
    ctx->pendingQ = vuJitNormalizeResultScalar(result);
    ctx->qCountdown = 7u;
    ctx->qStatusDi = statusDi;
}

inline void vuJitHelperSqrt(VuJitContext* ctx, float valRaw) noexcept {
    if (ctx->qCountdown > 0u) {
        ctx->state->q = ctx->pendingQ;
        ctx->qCountdown = 0u;
    }
    const float val = normalizeVuOperand(valRaw);
    ctx->pendingQ = std::sqrt(std::fabs(val));
    ctx->qCountdown = 7u;
    ctx->qStatusDi = val < 0.0f ? 0x10u : 0u;
}

inline void vuJitHelperRsqrt(VuJitContext* ctx, float numRaw, float radRaw) noexcept {
    if (ctx->qCountdown > 0u) {
        ctx->state->q = ctx->pendingQ;
        ctx->qCountdown = 0u;
    }
    const float num = normalizeVuOperand(numRaw);
    const float rad = normalizeVuOperand(radRaw);
    const float den = std::sqrt(std::fabs(rad));
    uint32_t statusDi = rad < 0.0f ? 0x10u : 0u;
    float result = 0.0f;
    if (den != 0.0f) {
        result = num / den;
    } else {
        statusDi = num == 0.0f ? 0x10u : 0x20u;
        result = std::signbit(num)
                     ? -std::numeric_limits<float>::max()
                     : std::numeric_limits<float>::max();
    }
    ctx->pendingQ = vuJitNormalizeResultScalar(result);
    ctx->qCountdown = 13u;
    ctx->qStatusDi = statusDi;
}

inline void vuJitHelperFtoi(float* dst, const float* src, uint32_t scaleIdx, uint32_t destMask) noexcept {
    static constexpr double kScales[4] = {1.0, 16.0, 4096.0, 32768.0};
    const double scale = kScales[scaleIdx & 3u];
    for (int c = 0; c < 4; ++c) {
        if (!(destMask & (8u >> c))) continue;
        const float v = normalizeVuOperand(src[c]);
        const double scaled = static_cast<double>(v) * scale;
        int32_t iv;
        if (scaled >= static_cast<double>(std::numeric_limits<int32_t>::max()))
            iv = std::numeric_limits<int32_t>::max();
        else if (scaled <= static_cast<double>(std::numeric_limits<int32_t>::min()))
            iv = std::numeric_limits<int32_t>::min();
        else
            iv = static_cast<int32_t>(scaled);
        std::memcpy(&dst[c], &iv, 4);
    }
}

inline void vuJitHelperClip(VuJitContext* ctx, const float* fs, float ftW) noexcept {
    uint32_t wBits = std::bit_cast<uint32_t>(ftW);
    const int32_t limit = (wBits & 0x7F800000u) != 0u
                              ? static_cast<int32_t>(wBits & 0x7FFFFFFFu)
                              : 0x007FFFFF;
    auto exceeds = [limit](float value, uint32_t signMask) noexcept -> bool {
        uint32_t bits = std::bit_cast<uint32_t>(value) ^ signMask;
        return static_cast<int32_t>(bits) > limit;
    };
    uint32_t flags = 0u;
    if (exceeds(fs[0], 0x00000000u)) flags |= 0x01u;
    if (exceeds(fs[0], 0x80000000u)) flags |= 0x02u;
    if (exceeds(fs[1], 0x00000000u)) flags |= 0x04u;
    if (exceeds(fs[1], 0x80000000u)) flags |= 0x08u;
    if (exceeds(fs[2], 0x00000000u)) flags |= 0x10u;
    if (exceeds(fs[2], 0x80000000u)) flags |= 0x20u;
    // Queue into 4-cycle clipPipe (slot 3 -> lands in 4 cycles)
    ctx->clipPipe[3] = 0x01000000u | (flags & 0x3Fu);
}

// ============================================================================
// Compiled VU1 Program Container
// ============================================================================
struct Vu1CompiledProgram {
    using EntryFn = void (*)(VuJitContext* ctx, uint32_t startPairIdx);

    void* execMem = nullptr;
    size_t execSize = 0;
    EntryFn entry = nullptr;
    std::vector<void*> jumpTable;
    uint32_t pairCount = 0;
    uint64_t codeGeneration = 0;
    const uint8_t* codePtr = nullptr;
    uint32_t codeSize = 0;
    bool valid = false;
    bool usesMacPipe = false;
    bool usesClipPipe = false;
    bool usesQPipe = false;

    Vu1CompiledProgram() = default;
    ~Vu1CompiledProgram() { release(); }
    Vu1CompiledProgram(const Vu1CompiledProgram&) = delete;
    Vu1CompiledProgram& operator=(const Vu1CompiledProgram&) = delete;

    void release() {
        if (execMem) {
            VirtualFree(execMem, 0, MEM_RELEASE);
            execMem = nullptr;
            execSize = 0;
        }
        entry = nullptr;
        jumpTable.clear();
        valid = false;
    }
};

// ============================================================================
// VU1-to-x86-64/SSE2 Compiler
// ============================================================================
class Vu1JitCompiler {
public:
    static bool compile(const uint8_t* vuCode, uint32_t codeSize, uint64_t generation, Vu1CompiledProgram& out) {
        out.release();
        if (!vuCode || codeSize < 8u || (codeSize & 7u) != 0u || codeSize > 0x4000u)
            return false;

        const uint32_t pairCount = codeSize >> 3;
        // Pre-scan code for MAC/STATUS/CLIP/FDIV usage
        bool readsMac = false;
        bool readsStatus = false;
        bool usesClip = false;
        bool usesQ = false;

        struct PairInfo {
            uint32_t lo = 0;
            uint32_t hi = 0;
            bool iBit = false;
            bool eBit = false;
            bool dBit = false;
            bool tBit = false;
            bool isBranch = false;
            bool isUpperNop = false;
            bool isLowerNop = false;
            bool delaysNextBranchRead = false;
            uint8_t lowerViWrite = 0;
            uint8_t upperVfWrite = 0;
            uint8_t lowerVfWrite = 0;
            bool lowerReadsUpperVf = false;
            bool supported = true;
        };

        std::vector<PairInfo> pairs(pairCount);
        for (uint32_t i = 0; i < pairCount; ++i) {
            uint32_t lo = 0, hi = 0;
            std::memcpy(&lo, vuCode + i * 8u, 4);
            std::memcpy(&hi, vuCode + i * 8u + 4u, 4);
            auto& p = pairs[i];
            p.lo = lo;
            p.hi = hi;
            p.iBit = (hi & 0x80000000u) != 0u;
            p.eBit = (hi & 0x40000000u) != 0u;
            p.dBit = (hi & 0x10000000u) != 0u;
            p.tBit = (hi & 0x08000000u) != 0u;

            const uint8_t uop = static_cast<uint8_t>(hi & 0x3Fu);
            const uint8_t uspec = static_cast<uint8_t>((hi & 3u) | ((hi >> 4) & 0x7Cu));
            p.isUpperNop = (uop >= 0x3Cu && (uspec == 0x2Fu || uspec == 0x30u));
            if (uop >= 0x3Cu && uspec == 0x1Fu) usesClip = true;

            p.upperVfWrite = getUpperVfWrite(hi);
            p.isLowerNop = p.iBit || lo == 0x00000000u || lo == 0x8000033Cu;

            if (!p.iBit) {
                const uint8_t top7 = static_cast<uint8_t>((lo >> 25) & 0x7Fu);
                if (top7 == 0x14u || top7 == 0x15u || top7 == 0x16u || top7 == 0x17u)
                    readsStatus = true;
                if (top7 == 0x18u || top7 == 0x1Au || top7 == 0x1Bu)
                    readsMac = true;
                if (top7 == 0x10u || top7 == 0x11u || top7 == 0x12u || top7 == 0x13u || top7 == 0x1Cu)
                    usesClip = true;
                if (top7 == 0x20u || top7 == 0x21u || top7 == 0x24u || top7 == 0x25u ||
                    top7 == 0x28u || top7 == 0x29u || top7 == 0x2Cu || top7 == 0x2Du ||
                    top7 == 0x2Eu || top7 == 0x2Fu)
                    p.isBranch = true;
                if (top7 == 0x40u) {
                    const uint8_t funct = static_cast<uint8_t>(lo & 0x3Fu);
                    if (funct >= 0x3Cu) {
                        const uint8_t lspec = static_cast<uint8_t>((lo & 3u) | ((lo >> 4) & 0x7Cu));
                        if (lspec == 0x38u || lspec == 0x39u || lspec == 0x3Au || lspec == 0x3Bu)
                            usesQ = true;
                    }
                }
                p.lowerViWrite = getLowerViWrite(lo, p.delaysNextBranchRead);
                p.lowerVfWrite = getLowerVfWrite(lo);
                p.lowerReadsUpperVf = (p.upperVfWrite != 0u) && lowerReadsVf(lo, p.upperVfWrite);
            }
            p.supported = !p.dBit && !p.tBit && isUpperSupported(hi) && (p.iBit || isLowerSupported(lo));
        }

        // If STATUS flags are read (FSEQ/FSSET/FSAND/FSOR), bail to interpreter for now (fail-closed)
        if (readsStatus) return false;

        X64Emitter a;
        const uint32_t lblEpilogue = a.createLabel();
        std::vector<uint32_t> pairLabels(pairCount);
        for (uint32_t i = 0; i < pairCount; ++i) pairLabels[i] = a.createLabel();

        // ====================================================================
        // Prologue: entry(rcx = VuJitContext*, edx = startPairIdx)
        // Save callee-saved GPRs (8 regs -> 64 bytes) + XMM6..XMM15 (160 bytes) + shadow (32) + scratch (16)
        // Stack alignment: entry RSP is 8 mod 16. 8 pushes = 64 -> 8 mod 16. sub rsp, 0xD8 (216) -> 0 mod 16!
        // [rsp + 0x00..0x1F]: 32-byte Win64 shadow space
        // [rsp + 0x20]: saved MXCSR (4 bytes)
        // [rsp + 0x24]: new MXCSR (4 bytes)
        // [rsp + 0x28..0x2F]: scratch
        // [rsp + 0x30..0xCF]: XMM6..XMM15 (10 * 16 = 160 bytes)
        // Total = 0xD0? Wait: 8 mod 16 + 0xD8 = 0 mod 16! Let's use 0xD8, XMM6 at 0x30..0xCF (0x30 is 16-byte aligned!).
        // ====================================================================
        a.push(X64Emitter::RBX);
        a.push(X64Emitter::RBP);
        a.push(X64Emitter::RSI);
        a.push(X64Emitter::RDI);
        a.push(X64Emitter::R12);
        a.push(X64Emitter::R13);
        a.push(X64Emitter::R14);
        a.push(X64Emitter::R15);
        a.sub_rsp(0xD8);

        for (int i = 0; i < 10; ++i)
            a.movups_mx(X64Emitter::RSP, 0x30 + i * 16, static_cast<X64Emitter::Xmm>(6 + i));

        // Save MXCSR and set RZ (0x6000) | FTZ (0x8000) | DAZ (0x0040)
        a.stmxcsr(X64Emitter::RSP, 0x20);
        a.mov32_rm(X64Emitter::RAX, X64Emitter::RSP, 0x20);
        a.and32_ri(X64Emitter::RAX, ~0x6000u);
        a.or32_ri(X64Emitter::RAX, 0xE040u);
        a.mov32_mr(X64Emitter::RSP, 0x24, X64Emitter::RAX);
        a.ldmxcsr(X64Emitter::RSP, 0x24);

        // Pin permanent registers:
        // R15 = VuJitContext*
        // RBX = VU1State*
        // R12 = uint8_t* vuData
        // R13 = uint32_t dataMask
        // R14 = int64_t remainingCycles
        // XMM12 = expMask, XMM13 = signMask, XMM14 = maxMag, XMM15 = zeroVec
        a.mov64_rr(X64Emitter::R15, X64Emitter::RCX);
        a.mov64_rm(X64Emitter::RBX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, state)));
        a.mov64_rm(X64Emitter::R12, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, vuData)));
        a.mov32_rm(X64Emitter::R13, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, dataMask)));
        a.mov64_rm(X64Emitter::R14, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, remainingCycles)));
        a.movups_xm(X64Emitter::XMM12, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, expMask)));
        a.movups_xm(X64Emitter::XMM13, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, signMask)));
        a.movups_xm(X64Emitter::XMM14, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, maxMag)));
        a.pxor(X64Emitter::XMM15, X64Emitter::XMM15);

        // Jump to jumpTable[startPairIdx (edx)]
        a.mov64_rm(X64Emitter::RAX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, jumpTable)));
        a.mov32_rr(X64Emitter::RDX, X64Emitter::RDX); // zero-extend edx -> rdx
        a.mov64_rm_idx(X64Emitter::RAX, X64Emitter::RAX, X64Emitter::RDX, 3, 0);
        a.jmp_r(X64Emitter::RAX);

        // ====================================================================
        // Helpers to emit common sequences
        // ====================================================================
        auto emitExit = [&](uint32_t pcBytes, uint32_t reason) {
            a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, exitPc)), pcBytes);
            a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, exitReason)), reason);
            a.jmp(lblEpilogue);
        };

        auto emitNormalizeXmm = [&](X64Emitter::Xmm reg) {
            // Exact PS2 VU operand normalization (subnormals -> signed zero, Inf/NaN -> signed FLT_MAX):
            // With DAZ+FTZ in MXCSR, subnormals are already flushed by arithmetic, but normalizing
            // ensures Inf/NaN & bit-exact signed zero on inputs too.
            // XMM4 = exp = reg & XMM12 (expMask)
            // XMM5 = isInfNan = pcmpeqd(XMM4, XMM12)
            // XMM4 = isZero   = pcmpeqd(XMM4, XMM15)
            // XMM6 = sign     = reg & XMM13 (signMask)
            // XMM7 = clamped  = sign | XMM14 (maxMag)
            a.movaps_xx(X64Emitter::XMM4, reg);
            a.pand(X64Emitter::XMM4, X64Emitter::XMM12);
            a.movaps_xx(X64Emitter::XMM5, X64Emitter::XMM4);
            a.pcmpeqd(X64Emitter::XMM5, X64Emitter::XMM12); // isInfNan
            a.pcmpeqd(X64Emitter::XMM4, X64Emitter::XMM15); // isZero
            a.movaps_xx(X64Emitter::XMM6, reg);
            a.pand(X64Emitter::XMM6, X64Emitter::XMM13);    // sign
            a.movaps_xx(X64Emitter::XMM7, X64Emitter::XMM6);
            a.por(X64Emitter::XMM7, X64Emitter::XMM14);     // clamped = sign | FLT_MAX
            // nonZero = (isInfNan & clamped) | (~isInfNan & reg)
            a.pand(X64Emitter::XMM7, X64Emitter::XMM5);
            a.pandn(X64Emitter::XMM5, reg);
            a.por(X64Emitter::XMM5, X64Emitter::XMM7);
            // out = (isZero & sign) | (~isZero & nonZero)
            a.pand(X64Emitter::XMM6, X64Emitter::XMM4);
            a.pandn(X64Emitter::XMM4, X64Emitter::XMM5);
            a.movaps_xx(reg, X64Emitter::XMM6);
            a.por(reg, X64Emitter::XMM4);
        };

        auto emitStoreMaskedVf = [&](int32_t dstOff, uint8_t destMask, X64Emitter::Xmm src) {
            if (destMask == 0u) return;
            if (destMask == 0xFu) {
                a.movups_mx(X64Emitter::RBX, dstOff, src);
                return;
            }
            if (destMask == 0x8u) {
                a.movss_mx(X64Emitter::RBX, dstOff, src);
                return;
            }
            // Branchless mask blend using destMasks[destMask]
            const int32_t maskOff = static_cast<int32_t>(offsetof(VuJitContext, destMasks)) + static_cast<int32_t>(destMask) * 16;
            a.movups_xm(X64Emitter::XMM4, X64Emitter::R15, maskOff);
            a.movups_xm(X64Emitter::XMM5, X64Emitter::RBX, dstOff);
            a.andps(src, X64Emitter::XMM4);
            a.andnps(X64Emitter::XMM4, X64Emitter::XMM5);
            a.orps(src, X64Emitter::XMM4);
            a.movups_mx(X64Emitter::RBX, dstOff, src);
        };

        // Emit MAC flag computation for FMAC result in XMM0 (with destMask) -> ctx->macPipe[3]
        auto emitUpdateMacPipe = [&](uint8_t destMask) {
            if (!readsMac || destMask == 0u) return;
            // Normalize result XMM0 first (clamps Inf/NaN -> +/-FLT_MAX, subnormals -> +/-0)
            // Compute Z (eq 0) and S (sign bit) for each lane:
            // movmskps gives bit0=X, bit1=Y, bit2=Z, bit3=W.
            // PS2 MAC layout: Zw=0, Zz=1, Zy=2, Zx=3, Sw=4, Sz=5, Sy=6, Sx=7
            // Wait: let's reverse 4-bit mask cleanly via lookup or bit ops!
            // Actually, shufps XMM0 -> {W, Z, Y, X} (0x1B) makes movmskps bit0=W, bit1=Z, bit2=Y, bit3=X!
            // That matches PS2 MAC bit order (W=0, Z=1, Y=2, X=3) DIRECTLY!
            a.movaps_xx(X64Emitter::XMM4, X64Emitter::XMM0);
            a.shufps(X64Emitter::XMM4, X64Emitter::XMM4, 0x1B); // {W, Z, Y, X}
            a.movmskps(X64Emitter::RAX, X64Emitter::XMM4);      // S flags in bits 0..3 (W..X)
            a.and32_ri(X64Emitter::RAX, destMask);
            a.shl32_ri(X64Emitter::RAX, 4);                     // S flags in bits 4..7
            a.movaps_xx(X64Emitter::XMM5, X64Emitter::XMM4);
            a.cmpps(X64Emitter::XMM5, X64Emitter::XMM15, 0);    // EQ 0.0f
            a.movmskps(X64Emitter::RCX, X64Emitter::XMM5);      // Z flags in bits 0..3 (W..X)
            a.and32_ri(X64Emitter::RCX, destMask);
            a.or32_rr(X64Emitter::RAX, X64Emitter::RCX);
            a.or32_ri(X64Emitter::RAX, 0x10000u);               // valid bit
            a.mov32_mr(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, macPipe) + 12), X64Emitter::RAX);
        };

        // Advance per-cycle pipelines (MAC, CLIP, Q) by stepCycles (1 + static VF RAW stall)
        auto emitAdvancePipelines = [&](int32_t stepCycles) {
            if (readsMac) {
                const int32_t mp = static_cast<int32_t>(offsetof(VuJitContext, macPipe));
                const uint32_t lblNoMac = a.createLabel();
                a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, mp);
                a.test32_ri(X64Emitter::RAX, 0x10000u);
                a.jcc(X64Emitter::CC_E, lblNoMac);
                a.and32_ri(X64Emitter::RAX, 0xFFFFu);
                a.mov32_mr(X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, mac)), X64Emitter::RAX);
                a.bind(lblNoMac);
                a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, mp + 4);
                a.mov32_mr(X64Emitter::R15, mp, X64Emitter::RAX);
                a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, mp + 8);
                a.mov32_mr(X64Emitter::R15, mp + 4, X64Emitter::RAX);
                a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, mp + 12);
                a.mov32_mr(X64Emitter::R15, mp + 8, X64Emitter::RAX);
                a.mov32_mi(X64Emitter::R15, mp + 12, 0u);
            }
            if (usesClip) {
                const int32_t cp = static_cast<int32_t>(offsetof(VuJitContext, clipPipe));
                const uint32_t lblNoClip = a.createLabel();
                a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, cp);
                a.test32_ri(X64Emitter::RAX, 0x03000000u);
                a.jcc(X64Emitter::CC_E, lblNoClip);
                // Bit 24 = CLIPw shift-in (6 bits), Bit 25 = FCSET (24 bits)
                const uint32_t lblFcset = a.createLabel();
                const uint32_t lblClipDone = a.createLabel();
                a.test32_ri(X64Emitter::RAX, 0x02000000u);
                a.jcc(X64Emitter::CC_NE, lblFcset);
                a.mov32_rm(X64Emitter::RCX, X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, clip)));
                a.shl32_ri(X64Emitter::RCX, 6);
                a.and32_ri(X64Emitter::RAX, 0x3Fu);
                a.or32_rr(X64Emitter::RCX, X64Emitter::RAX);
                a.and32_ri(X64Emitter::RCX, 0xFFFFFFu);
                a.mov32_mr(X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, clip)), X64Emitter::RCX);
                a.jmp(lblClipDone);
                a.bind(lblFcset);
                a.and32_ri(X64Emitter::RAX, 0xFFFFFFu);
                a.mov32_mr(X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, clip)), X64Emitter::RAX);
                a.bind(lblClipDone);
                a.bind(lblNoClip);
                a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, cp + 4);
                a.mov32_mr(X64Emitter::R15, cp, X64Emitter::RAX);
                a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, cp + 8);
                a.mov32_mr(X64Emitter::R15, cp + 4, X64Emitter::RAX);
                a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, cp + 12);
                a.mov32_mr(X64Emitter::R15, cp + 8, X64Emitter::RAX);
                a.mov32_mi(X64Emitter::R15, cp + 12, 0u);
            }
            if (usesQ) {
                const uint32_t lblNoQ = a.createLabel();
                a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, qCountdown)));
                a.test32_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.jcc(X64Emitter::CC_E, lblNoQ);
                a.sub32_ri(X64Emitter::RAX, stepCycles);
                const uint32_t lblStoreQ = a.createLabel();
                a.cmp32_ri(X64Emitter::RAX, 0);
                a.jcc(X64Emitter::CC_LE, lblStoreQ);
                a.mov32_mr(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, qCountdown)), X64Emitter::RAX);
                a.jmp(lblNoQ);
                a.bind(lblStoreQ);
                a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, qCountdown)), 0u);
                a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, pendingQ)));
                a.mov32_mr(X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, q)), X64Emitter::RAX);
                a.bind(lblNoQ);
            }
        };

        // Emit single Upper instruction
        auto emitUpper = [&](uint32_t hi) {
            const uint8_t op = static_cast<uint8_t>(hi & 0x3Fu);
            const uint8_t dest = static_cast<uint8_t>((hi >> 21) & 0xFu);
            const uint8_t ft = static_cast<uint8_t>((hi >> 16) & 0x1Fu);
            const uint8_t fs = static_cast<uint8_t>((hi >> 11) & 0x1Fu);
            const uint8_t fd = static_cast<uint8_t>((hi >> 6) & 0x1Fu);
            const int32_t fsOff = static_cast<int32_t>(offsetof(VU1State, vf)) + fs * 16;
            const int32_t ftOff = static_cast<int32_t>(offsetof(VU1State, vf)) + ft * 16;
            const int32_t fdOff = static_cast<int32_t>(offsetof(VU1State, vf)) + fd * 16;
            const int32_t accOff = static_cast<int32_t>(offsetof(VU1State, acc));

            auto loadVs = [&]() {
                a.movups_xm(X64Emitter::XMM0, X64Emitter::RBX, fsOff);
                emitNormalizeXmm(X64Emitter::XMM0);
            };
            auto loadVt = [&]() {
                a.movups_xm(X64Emitter::XMM1, X64Emitter::RBX, ftOff);
                emitNormalizeXmm(X64Emitter::XMM1);
            };
            auto loadVtBc = [&](uint8_t bc) {
                a.movss_xm(X64Emitter::XMM1, X64Emitter::RBX, ftOff + bc * 4);
                a.shufps(X64Emitter::XMM1, X64Emitter::XMM1, 0x00);
                emitNormalizeXmm(X64Emitter::XMM1);
            };
            auto loadScalar = [&](int32_t scalarOff) {
                a.movss_xm(X64Emitter::XMM1, X64Emitter::RBX, scalarOff);
                a.shufps(X64Emitter::XMM1, X64Emitter::XMM1, 0x00);
                emitNormalizeXmm(X64Emitter::XMM1);
            };
            auto loadAcc = [&]() {
                a.movups_xm(X64Emitter::XMM2, X64Emitter::RBX, accOff);
                emitNormalizeXmm(X64Emitter::XMM2);
            };
            auto commitFmac = [&](int32_t targetOff, bool isVf0) {
                emitNormalizeXmm(X64Emitter::XMM0);
                emitUpdateMacPipe(dest);
                if (!isVf0) emitStoreMaskedVf(targetOff, dest, X64Emitter::XMM0);
            };

            if (op < 0x3Cu) {
                switch (op) {
                case 0x00: case 0x01: case 0x02: case 0x03: // ADDbc
                    loadVs(); loadVtBc(op & 3u); a.addps(X64Emitter::XMM0, X64Emitter::XMM1);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x04: case 0x05: case 0x06: case 0x07: // SUBbc
                    loadVs(); loadVtBc(op & 3u); a.subps(X64Emitter::XMM0, X64Emitter::XMM1);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x08: case 0x09: case 0x0A: case 0x0B: // MADDbc
                    loadVs(); loadVtBc(op & 3u); loadAcc();
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1);
                    a.addps(X64Emitter::XMM0, X64Emitter::XMM2);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x0C: case 0x0D: case 0x0E: case 0x0F: // MSUBbc
                    loadVs(); loadVtBc(op & 3u); loadAcc();
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1);
                    a.subps(X64Emitter::XMM2, X64Emitter::XMM0);
                    a.movaps_xx(X64Emitter::XMM0, X64Emitter::XMM2);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x10: case 0x11: case 0x12: case 0x13: // MAXbc
                    if (fd == 0u) return;
                    loadVs(); loadVtBc(op & 3u);
                    a.movaps_xx(X64Emitter::XMM2, X64Emitter::XMM0);
                    a.cmpps(X64Emitter::XMM2, X64Emitter::XMM1, 6); // GT (NLE)
                    a.andps(X64Emitter::XMM0, X64Emitter::XMM2);
                    a.andnps(X64Emitter::XMM2, X64Emitter::XMM1);
                    a.orps(X64Emitter::XMM0, X64Emitter::XMM2);
                    emitStoreMaskedVf(fdOff, dest, X64Emitter::XMM0); return;
                case 0x14: case 0x15: case 0x16: case 0x17: // MINIbc
                    if (fd == 0u) return;
                    loadVs(); loadVtBc(op & 3u);
                    a.movaps_xx(X64Emitter::XMM2, X64Emitter::XMM0);
                    a.cmpps(X64Emitter::XMM2, X64Emitter::XMM1, 1); // LT
                    a.andps(X64Emitter::XMM0, X64Emitter::XMM2);
                    a.andnps(X64Emitter::XMM2, X64Emitter::XMM1);
                    a.orps(X64Emitter::XMM0, X64Emitter::XMM2);
                    emitStoreMaskedVf(fdOff, dest, X64Emitter::XMM0); return;
                case 0x18: case 0x19: case 0x1A: case 0x1B: // MULbc
                    loadVs(); loadVtBc(op & 3u); a.mulps(X64Emitter::XMM0, X64Emitter::XMM1);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x1C: // MULq
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, q)));
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x1D: // MAXi
                    if (fd == 0u) return;
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i)));
                    a.movaps_xx(X64Emitter::XMM2, X64Emitter::XMM0);
                    a.cmpps(X64Emitter::XMM2, X64Emitter::XMM1, 6);
                    a.andps(X64Emitter::XMM0, X64Emitter::XMM2);
                    a.andnps(X64Emitter::XMM2, X64Emitter::XMM1);
                    a.orps(X64Emitter::XMM0, X64Emitter::XMM2);
                    emitStoreMaskedVf(fdOff, dest, X64Emitter::XMM0); return;
                case 0x1E: // MULi
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i)));
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x1F: // MINIi
                    if (fd == 0u) return;
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i)));
                    a.movaps_xx(X64Emitter::XMM2, X64Emitter::XMM0);
                    a.cmpps(X64Emitter::XMM2, X64Emitter::XMM1, 1);
                    a.andps(X64Emitter::XMM0, X64Emitter::XMM2);
                    a.andnps(X64Emitter::XMM2, X64Emitter::XMM1);
                    a.orps(X64Emitter::XMM0, X64Emitter::XMM2);
                    emitStoreMaskedVf(fdOff, dest, X64Emitter::XMM0); return;
                case 0x20: // ADDq
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, q)));
                    a.addps(X64Emitter::XMM0, X64Emitter::XMM1); commitFmac(fdOff, fd == 0u); return;
                case 0x21: // MADDq
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, q))); loadAcc();
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.addps(X64Emitter::XMM0, X64Emitter::XMM2);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x22: // ADDi
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i)));
                    a.addps(X64Emitter::XMM0, X64Emitter::XMM1); commitFmac(fdOff, fd == 0u); return;
                case 0x23: // MADDi
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i))); loadAcc();
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.addps(X64Emitter::XMM0, X64Emitter::XMM2);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x24: // SUBq
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, q)));
                    a.subps(X64Emitter::XMM0, X64Emitter::XMM1); commitFmac(fdOff, fd == 0u); return;
                case 0x25: // MSUBq
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, q))); loadAcc();
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.subps(X64Emitter::XMM2, X64Emitter::XMM0);
                    a.movaps_xx(X64Emitter::XMM0, X64Emitter::XMM2); commitFmac(fdOff, fd == 0u); return;
                case 0x26: // SUBi
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i)));
                    a.subps(X64Emitter::XMM0, X64Emitter::XMM1); commitFmac(fdOff, fd == 0u); return;
                case 0x27: // MSUBi
                    loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i))); loadAcc();
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.subps(X64Emitter::XMM2, X64Emitter::XMM0);
                    a.movaps_xx(X64Emitter::XMM0, X64Emitter::XMM2); commitFmac(fdOff, fd == 0u); return;
                case 0x28: // ADD
                    loadVs(); loadVt(); a.addps(X64Emitter::XMM0, X64Emitter::XMM1);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x29: // MADD
                    loadVs(); loadVt(); loadAcc();
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.addps(X64Emitter::XMM0, X64Emitter::XMM2);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x2A: // MUL
                    loadVs(); loadVt(); a.mulps(X64Emitter::XMM0, X64Emitter::XMM1);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x2B: // MAX
                    if (fd == 0u) return;
                    loadVs(); loadVt();
                    a.movaps_xx(X64Emitter::XMM2, X64Emitter::XMM0);
                    a.cmpps(X64Emitter::XMM2, X64Emitter::XMM1, 6);
                    a.andps(X64Emitter::XMM0, X64Emitter::XMM2);
                    a.andnps(X64Emitter::XMM2, X64Emitter::XMM1);
                    a.orps(X64Emitter::XMM0, X64Emitter::XMM2);
                    emitStoreMaskedVf(fdOff, dest, X64Emitter::XMM0); return;
                case 0x2C: // SUB
                    loadVs(); loadVt(); a.subps(X64Emitter::XMM0, X64Emitter::XMM1);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x2D: // MSUB
                    loadVs(); loadVt(); loadAcc();
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.subps(X64Emitter::XMM2, X64Emitter::XMM0);
                    a.movaps_xx(X64Emitter::XMM0, X64Emitter::XMM2); commitFmac(fdOff, fd == 0u); return;
                case 0x2E: // OPMSUB: {acc.x - vs.y*vt.z, acc.y - vs.z*vt.x, acc.z - vs.x*vt.y, 0}
                    loadVs(); loadVt(); loadAcc();
                    a.shufps(X64Emitter::XMM0, X64Emitter::XMM0, 0xC9); // {y, z, x, w}
                    a.shufps(X64Emitter::XMM1, X64Emitter::XMM1, 0xD2); // {z, x, y, w}
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1);
                    a.subps(X64Emitter::XMM2, X64Emitter::XMM0);
                    a.movaps_xx(X64Emitter::XMM0, X64Emitter::XMM2);
                    // force w = 0
                    a.movups_xm(X64Emitter::XMM1, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, destMasks)) + 0xE * 16);
                    a.andps(X64Emitter::XMM0, X64Emitter::XMM1);
                    commitFmac(fdOff, fd == 0u); return;
                case 0x2F: // MINI
                    if (fd == 0u) return;
                    loadVs(); loadVt();
                    a.movaps_xx(X64Emitter::XMM2, X64Emitter::XMM0);
                    a.cmpps(X64Emitter::XMM2, X64Emitter::XMM1, 1);
                    a.andps(X64Emitter::XMM0, X64Emitter::XMM2);
                    a.andnps(X64Emitter::XMM2, X64Emitter::XMM1);
                    a.orps(X64Emitter::XMM0, X64Emitter::XMM2);
                    emitStoreMaskedVf(fdOff, dest, X64Emitter::XMM0); return;
                default: return;
                }
            }

            // Upper special (0x3C..0x3F)
            const uint8_t spec = static_cast<uint8_t>((hi & 3u) | ((hi >> 4) & 0x7Cu));
            switch (spec) {
            case 0x00: case 0x01: case 0x02: case 0x03: // ADDAbc
                loadVs(); loadVtBc(spec & 3u); a.addps(X64Emitter::XMM0, X64Emitter::XMM1);
                commitFmac(accOff, false); return;
            case 0x04: case 0x05: case 0x06: case 0x07: // SUBAbc
                loadVs(); loadVtBc(spec & 3u); a.subps(X64Emitter::XMM0, X64Emitter::XMM1);
                commitFmac(accOff, false); return;
            case 0x08: case 0x09: case 0x0A: case 0x0B: // MADDAbc
                loadVs(); loadVtBc(spec & 3u); loadAcc();
                a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.addps(X64Emitter::XMM0, X64Emitter::XMM2);
                commitFmac(accOff, false); return;
            case 0x0C: case 0x0D: case 0x0E: case 0x0F: // MSUBAbc
                loadVs(); loadVtBc(spec & 3u); loadAcc();
                a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.subps(X64Emitter::XMM2, X64Emitter::XMM0);
                a.movaps_xx(X64Emitter::XMM0, X64Emitter::XMM2); commitFmac(accOff, false); return;
            case 0x10: case 0x11: case 0x12: case 0x13: // ITOF0/4/12/15 -> writes ft
                if (ft == 0u) return;
                a.cvtdq2ps_xm(X64Emitter::XMM0, X64Emitter::RBX, fsOff);
                if ((spec & 3u) != 0u) {
                    a.movups_xm(X64Emitter::XMM1, X64Emitter::R15,
                                static_cast<int32_t>(offsetof(VuJitContext, itofScales)) + static_cast<int32_t>(spec & 3u) * 16);
                    a.mulps(X64Emitter::XMM0, X64Emitter::XMM1);
                }
                emitStoreMaskedVf(ftOff, dest, X64Emitter::XMM0); return;
            case 0x14: case 0x15: case 0x16: case 0x17: // FTOI0/4/12/15 -> writes ft (via C++ helper for exact saturation)
                if (ft == 0u) return;
                a.lea64(X64Emitter::RCX, X64Emitter::RBX, ftOff);
                a.lea64(X64Emitter::RDX, X64Emitter::RBX, fsOff);
                a.mov32_ri(X64Emitter::R8, spec & 3u);
                a.mov32_ri(X64Emitter::R9, dest);
                a.call_m(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, fnFtoi)));
                return;
            case 0x18: case 0x19: case 0x1A: case 0x1B: // MULAbc
                loadVs(); loadVtBc(spec & 3u); a.mulps(X64Emitter::XMM0, X64Emitter::XMM1);
                commitFmac(accOff, false); return;
            case 0x1C: // MULAq
                loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, q)));
                a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); commitFmac(accOff, false); return;
            case 0x1D: // ABS -> writes ft
                if (ft == 0u) return;
                loadVs();
                a.movups_xm(X64Emitter::XMM1, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, absMask)));
                a.andps(X64Emitter::XMM0, X64Emitter::XMM1);
                emitStoreMaskedVf(ftOff, dest, X64Emitter::XMM0); return;
            case 0x1E: // MULAi
                loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i)));
                a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); commitFmac(accOff, false); return;
            case 0x1F: // CLIPw -> helper
                a.mov64_rr(X64Emitter::RCX, X64Emitter::R15);
                a.lea64(X64Emitter::RDX, X64Emitter::RBX, fsOff);
                a.movss_xm(X64Emitter::XMM2, X64Emitter::RBX, ftOff + 12);
                a.call_m(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, fnClip)));
                return;
            case 0x20: // ADDAq
                loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, q)));
                a.addps(X64Emitter::XMM0, X64Emitter::XMM1); commitFmac(accOff, false); return;
            case 0x21: // MADDAq
                loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, q))); loadAcc();
                a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.addps(X64Emitter::XMM0, X64Emitter::XMM2);
                commitFmac(accOff, false); return;
            case 0x22: // ADDAi
                loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i)));
                a.addps(X64Emitter::XMM0, X64Emitter::XMM1); commitFmac(accOff, false); return;
            case 0x23: // MADDAi
                loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i))); loadAcc();
                a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.addps(X64Emitter::XMM0, X64Emitter::XMM2);
                commitFmac(accOff, false); return;
            case 0x24: // SUBAq
                loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, q)));
                a.subps(X64Emitter::XMM0, X64Emitter::XMM1); commitFmac(accOff, false); return;
            case 0x25: // MSUBAq
                loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, q))); loadAcc();
                a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.subps(X64Emitter::XMM2, X64Emitter::XMM0);
                a.movaps_xx(X64Emitter::XMM0, X64Emitter::XMM2); commitFmac(accOff, false); return;
            case 0x26: // SUBAi
                loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i)));
                a.subps(X64Emitter::XMM0, X64Emitter::XMM1); commitFmac(accOff, false); return;
            case 0x27: // MSUBAi
                loadVs(); loadScalar(static_cast<int32_t>(offsetof(VU1State, i))); loadAcc();
                a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.subps(X64Emitter::XMM2, X64Emitter::XMM0);
                a.movaps_xx(X64Emitter::XMM0, X64Emitter::XMM2); commitFmac(accOff, false); return;
            case 0x28: // ADDA
                loadVs(); loadVt(); a.addps(X64Emitter::XMM0, X64Emitter::XMM1);
                commitFmac(accOff, false); return;
            case 0x29: // MADDA
                loadVs(); loadVt(); loadAcc();
                a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.addps(X64Emitter::XMM0, X64Emitter::XMM2);
                commitFmac(accOff, false); return;
            case 0x2A: // MULA
                loadVs(); loadVt(); a.mulps(X64Emitter::XMM0, X64Emitter::XMM1);
                commitFmac(accOff, false); return;
            case 0x2C: // SUBA
                loadVs(); loadVt(); a.subps(X64Emitter::XMM0, X64Emitter::XMM1);
                commitFmac(accOff, false); return;
            case 0x2D: // MSUBA
                loadVs(); loadVt(); loadAcc();
                a.mulps(X64Emitter::XMM0, X64Emitter::XMM1); a.subps(X64Emitter::XMM2, X64Emitter::XMM0);
                a.movaps_xx(X64Emitter::XMM0, X64Emitter::XMM2); commitFmac(accOff, false); return;
            case 0x2E: // OPMULA
                loadVs(); loadVt();
                a.shufps(X64Emitter::XMM0, X64Emitter::XMM0, 0xC9);
                a.shufps(X64Emitter::XMM1, X64Emitter::XMM1, 0xD2);
                a.mulps(X64Emitter::XMM0, X64Emitter::XMM1);
                a.movups_xm(X64Emitter::XMM1, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, destMasks)) + 0xE * 16);
                a.andps(X64Emitter::XMM0, X64Emitter::XMM1);
                commitFmac(accOff, false); return;
            case 0x2F: case 0x30: // NOP
            default: return;
            }
        };

        // Helper: load VI[reg] into dst GPR, respecting savedViValid if reading for a branch
        auto emitLoadBranchVi = [&](X64Emitter::Reg dst, uint8_t reg) {
            if (reg == 0u) {
                a.xor32_rr(dst, dst);
                return;
            }
            const int32_t viOff = static_cast<int32_t>(offsetof(VU1State, vi)) + reg * 4;
            a.mov32_rm(dst, X64Emitter::RBX, viOff);
            const uint32_t lblNormal = a.createLabel();
            a.mov32_rm(X64Emitter::R10, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, savedViValid)));
            a.test32_rr(X64Emitter::R10, X64Emitter::R10);
            a.jcc(X64Emitter::CC_E, lblNormal);
            a.mov32_rm(X64Emitter::R10, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, savedViReg)));
            a.cmp32_ri(X64Emitter::R10, reg);
            a.jcc(X64Emitter::CC_NE, lblNormal);
            a.mov32_rm(dst, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, savedVi)));
            a.bind(lblNormal);
            a.movsx16_rr(dst, dst);
        };

        // Emit single Lower instruction (non-I-bit). If suppressVfWrite is true, skip VF write (upper won conflict).
        auto emitLower = [&](uint32_t lo, uint32_t pcBytes, bool suppressVfWrite, bool& setsBranchTaken, bool& isIndirectJump) {
            setsBranchTaken = false;
            isIndirectJump = false;
            if (lo == 0x00000000u || lo == 0x8000033Cu) return;

            const uint8_t opHi = static_cast<uint8_t>((lo >> 25) & 0x7Fu);
            const uint8_t dest = static_cast<uint8_t>((lo >> 21) & 0xFu);
            const uint8_t ft = static_cast<uint8_t>((lo >> 16) & 0x1Fu);
            const uint8_t fs = static_cast<uint8_t>((lo >> 11) & 0x1Fu);
            const uint8_t vit = static_cast<uint8_t>((lo >> 16) & 0xFu);
            const uint8_t vis = static_cast<uint8_t>((lo >> 11) & 0xFu);
            const uint8_t vid = static_cast<uint8_t>((lo >> 6) & 0xFu);
            const int16_t imm11 = static_cast<int16_t>(static_cast<int32_t>((lo & 0x7FFu) << 21) >> 21);
            const int32_t viBase = static_cast<int32_t>(offsetof(VU1State, vi));
            const int32_t vfBase = static_cast<int32_t>(offsetof(VU1State, vf));

            auto emitStoreMemMasked = [&](uint8_t dMask, X64Emitter::Xmm src) {
                if (dMask == 0u) return;
                if (dMask == 0xFu) {
                    a.movups_mx_idx(X64Emitter::R12, X64Emitter::RAX, 0, src);
                    return;
                }
                const int32_t maskOff = static_cast<int32_t>(offsetof(VuJitContext, destMasks)) + static_cast<int32_t>(dMask) * 16;
                a.movups_xm(X64Emitter::XMM4, X64Emitter::R15, maskOff);
                a.movups_xm_idx(X64Emitter::XMM5, X64Emitter::R12, X64Emitter::RAX, 0);
                a.andps(src, X64Emitter::XMM4);
                a.andnps(X64Emitter::XMM4, X64Emitter::XMM5);
                a.orps(src, X64Emitter::XMM4);
                a.movups_mx_idx(X64Emitter::R12, X64Emitter::RAX, 0, src);
            };

            switch (opHi) {
            case 0x00: // LQ
                if (ft == 0u || suppressVfWrite) return;
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                if (imm11 != 0) a.add32_ri(X64Emitter::RAX, imm11);
                a.shl32_ri(X64Emitter::RAX, 4);
                a.and32_rr(X64Emitter::RAX, X64Emitter::R13);
                a.movups_xm_idx(X64Emitter::XMM0, X64Emitter::R12, X64Emitter::RAX, 0);
                emitStoreMaskedVf(vfBase + ft * 16, dest, X64Emitter::XMM0);
                return;
            case 0x01: // SQ
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vit * 4);
                if (imm11 != 0) a.add32_ri(X64Emitter::RAX, imm11);
                a.shl32_ri(X64Emitter::RAX, 4);
                a.and32_rr(X64Emitter::RAX, X64Emitter::R13);
                a.movups_xm(X64Emitter::XMM0, X64Emitter::RBX, vfBase + fs * 16);
                emitStoreMemMasked(dest, X64Emitter::XMM0);
                return;
            case 0x04: // ILW
            {
                if (vit == 0u) return;
                const int comp = (dest & 8u) ? 0 : (dest & 4u) ? 1 : (dest & 2u) ? 2 : 3;
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                if (imm11 != 0) a.add32_ri(X64Emitter::RAX, imm11);
                a.shl32_ri(X64Emitter::RAX, 4);
                a.and32_rr(X64Emitter::RAX, X64Emitter::R13);
                a.mov32_rm_idx(X64Emitter::RCX, X64Emitter::R12, X64Emitter::RAX, comp * 4);
                a.movsx16_rr(X64Emitter::RCX, X64Emitter::RCX);
                a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RCX);
                return;
            }
            case 0x05: // ISW
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                if (imm11 != 0) a.add32_ri(X64Emitter::RAX, imm11);
                a.shl32_ri(X64Emitter::RAX, 4);
                a.and32_rr(X64Emitter::RAX, X64Emitter::R13);
                a.mov32_rm(X64Emitter::RCX, X64Emitter::RBX, viBase + vit * 4);
                a.movzx16_rr(X64Emitter::RCX, X64Emitter::RCX);
                for (int c = 0; c < 4; ++c) {
                    if (dest & (8u >> c))
                        a.mov32_mr_idx(X64Emitter::R12, X64Emitter::RAX, c * 4, X64Emitter::RCX);
                }
                return;
            case 0x08: // IADDIU
            {
                if (vit == 0u) return;
                const int16_t imm15 = static_cast<int16_t>((lo & 0x7FFu) | ((lo >> 10) & 0x7800u));
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                a.add32_ri(X64Emitter::RAX, imm15);
                a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RAX);
                return;
            }
            case 0x09: // ISUBIU
            {
                if (vit == 0u) return;
                const int16_t imm15 = static_cast<int16_t>((lo & 0x7FFu) | ((lo >> 10) & 0x7800u));
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                a.sub32_ri(X64Emitter::RAX, imm15);
                a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RAX);
                return;
            }
            case 0x10: // FCEQ
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, clip)));
                a.and32_ri(X64Emitter::RAX, 0xFFFFFFu);
                a.cmp32_ri(X64Emitter::RAX, static_cast<int32_t>(lo & 0xFFFFFFu));
                a.setcc(X64Emitter::CC_E, X64Emitter::RAX);
                a.movzx8_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.mov32_mr(X64Emitter::RBX, viBase + 4, X64Emitter::RAX);
                return;
            case 0x11: // FCSET (4-cycle pipeline)
                a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, clipPipe) + 12),
                           0x02000000u | (lo & 0xFFFFFFu));
                return;
            case 0x12: // FCAND
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, clip)));
                a.test32_ri(X64Emitter::RAX, lo & 0xFFFFFFu);
                a.setcc(X64Emitter::CC_NE, X64Emitter::RAX);
                a.movzx8_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.mov32_mr(X64Emitter::RBX, viBase + 4, X64Emitter::RAX);
                return;
            case 0x13: // FCOR
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, clip)));
                a.or32_ri(X64Emitter::RAX, lo & 0xFFFFFFu);
                a.and32_ri(X64Emitter::RAX, 0xFFFFFFu);
                a.cmp32_ri(X64Emitter::RAX, 0xFFFFFF);
                a.setcc(X64Emitter::CC_E, X64Emitter::RAX);
                a.movzx8_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.mov32_mr(X64Emitter::RBX, viBase + 4, X64Emitter::RAX);
                return;
            case 0x18: // FMEQ
                if (vit == 0u) return;
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, mac)));
                a.and32_ri(X64Emitter::RAX, 0xFFFFu);
                a.mov32_rm(X64Emitter::RCX, X64Emitter::RBX, viBase + vis * 4);
                a.and32_ri(X64Emitter::RCX, 0xFFFFu);
                a.cmp32_rr(X64Emitter::RAX, X64Emitter::RCX);
                a.setcc(X64Emitter::CC_E, X64Emitter::RAX);
                a.movzx8_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RAX);
                return;
            case 0x1A: // FMAND
                if (vit == 0u) return;
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, mac)));
                a.mov32_rm(X64Emitter::RCX, X64Emitter::RBX, viBase + vis * 4);
                a.and32_ri(X64Emitter::RCX, 0xFFFFu);
                a.and32_rr(X64Emitter::RAX, X64Emitter::RCX);
                a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RAX);
                return;
            case 0x1B: // FMOR
                if (vit == 0u) return;
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, mac)));
                a.mov32_rm(X64Emitter::RCX, X64Emitter::RBX, viBase + vis * 4);
                a.and32_ri(X64Emitter::RCX, 0xFFFFu);
                a.or32_rr(X64Emitter::RAX, X64Emitter::RCX);
                a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RAX);
                return;
            case 0x1C: // FCGET
                if (vit == 0u) return;
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, clip)));
                a.and32_ri(X64Emitter::RAX, 0x0FFFu);
                a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RAX);
                return;

            // Branches
            case 0x20: // B
                a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTaken)), 1u);
                setsBranchTaken = true;
                return;
            case 0x21: // BAL
                if (vit != 0u) {
                    const int32_t retAddr = static_cast<int16_t>((pcBytes + 16u) / 8u);
                    a.mov32_mi(X64Emitter::RBX, viBase + vit * 4, static_cast<uint32_t>(retAddr));
                }
                a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTaken)), 1u);
                setsBranchTaken = true;
                return;
            case 0x24: // JR
                emitLoadBranchVi(X64Emitter::RAX, vis);
                a.movzx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.shl32_ri(X64Emitter::RAX, 3);
                a.mov32_rm(X64Emitter::RCX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, codeMask)));
                a.and32_rr(X64Emitter::RAX, X64Emitter::RCX);
                a.mov32_mr(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTarget)), X64Emitter::RAX);
                a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTaken)), 1u);
                setsBranchTaken = true;
                isIndirectJump = true;
                return;
            case 0x25: // JALR
                emitLoadBranchVi(X64Emitter::RAX, vis);
                a.movzx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.shl32_ri(X64Emitter::RAX, 3);
                a.mov32_rm(X64Emitter::RCX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, codeMask)));
                a.and32_rr(X64Emitter::RAX, X64Emitter::RCX);
                a.mov32_mr(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTarget)), X64Emitter::RAX);
                if (vit != 0u) {
                    const int32_t retAddr = static_cast<int16_t>((pcBytes + 16u) / 8u);
                    a.mov32_mi(X64Emitter::RBX, viBase + vit * 4, static_cast<uint32_t>(retAddr));
                }
                a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTaken)), 1u);
                setsBranchTaken = true;
                isIndirectJump = true;
                return;
            case 0x28: // IBEQ
            case 0x29: // IBNE
                emitLoadBranchVi(X64Emitter::RAX, vis);
                emitLoadBranchVi(X64Emitter::RCX, vit);
                a.cmp32_rr(X64Emitter::RAX, X64Emitter::RCX);
                a.setcc(opHi == 0x28u ? X64Emitter::CC_E : X64Emitter::CC_NE, X64Emitter::RAX);
                a.movzx8_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.mov32_mr(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTaken)), X64Emitter::RAX);
                setsBranchTaken = true;
                return;
            case 0x2C: // IBLTZ
            case 0x2D: // IBGTZ
            case 0x2E: // IBLEZ
            case 0x2F: // IBGEZ
            {
                emitLoadBranchVi(X64Emitter::RAX, vis);
                a.cmp32_ri(X64Emitter::RAX, 0);
                const X64Emitter::Cond cc = opHi == 0x2Cu ? X64Emitter::CC_L
                                          : opHi == 0x2Du ? X64Emitter::CC_G
                                          : opHi == 0x2Eu ? X64Emitter::CC_LE
                                                          : X64Emitter::CC_GE;
                a.setcc(cc, X64Emitter::RAX);
                a.movzx8_rr(X64Emitter::RAX, X64Emitter::RAX);
                a.mov32_mr(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTaken)), X64Emitter::RAX);
                setsBranchTaken = true;
                return;
            }

            case 0x40: // Lower1 / special
            {
                const uint8_t funct = static_cast<uint8_t>(lo & 0x3Fu);
                switch (funct) {
                case 0x30: // IADD
                    if (vid == 0u) return;
                    a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                    a.mov32_rm(X64Emitter::RCX, X64Emitter::RBX, viBase + vit * 4);
                    a.add32_rr(X64Emitter::RAX, X64Emitter::RCX);
                    a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                    a.mov32_mr(X64Emitter::RBX, viBase + vid * 4, X64Emitter::RAX);
                    return;
                case 0x31: // ISUB
                    if (vid == 0u) return;
                    a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                    a.mov32_rm(X64Emitter::RCX, X64Emitter::RBX, viBase + vit * 4);
                    a.sub32_rr(X64Emitter::RAX, X64Emitter::RCX);
                    a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                    a.mov32_mr(X64Emitter::RBX, viBase + vid * 4, X64Emitter::RAX);
                    return;
                case 0x32: // IADDI
                {
                    if (vit == 0u) return;
                    const int16_t imm5 = static_cast<int16_t>(static_cast<int32_t>((lo >> 6) & 0x1Fu) << 27 >> 27);
                    a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                    a.add32_ri(X64Emitter::RAX, imm5);
                    a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                    a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RAX);
                    return;
                }
                case 0x34: // IAND
                    if (vid == 0u) return;
                    a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                    a.mov32_rm(X64Emitter::RCX, X64Emitter::RBX, viBase + vit * 4);
                    a.and32_rr(X64Emitter::RAX, X64Emitter::RCX);
                    a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                    a.mov32_mr(X64Emitter::RBX, viBase + vid * 4, X64Emitter::RAX);
                    return;
                case 0x35: // IOR
                    if (vid == 0u) return;
                    a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                    a.mov32_rm(X64Emitter::RCX, X64Emitter::RBX, viBase + vit * 4);
                    a.or32_rr(X64Emitter::RAX, X64Emitter::RCX);
                    a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                    a.mov32_mr(X64Emitter::RBX, viBase + vid * 4, X64Emitter::RAX);
                    return;
                case 0x3C: case 0x3D: case 0x3E: case 0x3F:
                {
                    const uint8_t lspec = static_cast<uint8_t>((lo & 3u) | ((lo >> 4) & 0x7Cu));
                    switch (lspec) {
                    case 0x30: // MOVE
                        if (ft == 0u || suppressVfWrite) return;
                        a.movups_xm(X64Emitter::XMM0, X64Emitter::RBX, vfBase + fs * 16);
                        emitStoreMaskedVf(vfBase + ft * 16, dest, X64Emitter::XMM0);
                        return;
                    case 0x31: // MR32 ({y, z, w, x} = 0x39)
                        if (ft == 0u || suppressVfWrite) return;
                        a.movups_xm(X64Emitter::XMM0, X64Emitter::RBX, vfBase + fs * 16);
                        a.shufps(X64Emitter::XMM0, X64Emitter::XMM0, 0x39);
                        emitStoreMaskedVf(vfBase + ft * 16, dest, X64Emitter::XMM0);
                        return;
                    case 0x34: // LQI
                        a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                        if (ft != 0u && !suppressVfWrite) {
                            a.movzx16_rr(X64Emitter::RCX, X64Emitter::RAX);
                            a.shl32_ri(X64Emitter::RCX, 4);
                            a.and32_rr(X64Emitter::RCX, X64Emitter::R13);
                            a.movups_xm_idx(X64Emitter::XMM0, X64Emitter::R12, X64Emitter::RCX, 0);
                            emitStoreMaskedVf(vfBase + ft * 16, dest, X64Emitter::XMM0);
                        }
                        if (vis != 0u) {
                            a.add32_ri(X64Emitter::RAX, 1);
                            a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                            a.mov32_mr(X64Emitter::RBX, viBase + vis * 4, X64Emitter::RAX);
                        }
                        return;
                    case 0x35: // SQI
                        a.mov32_rm(X64Emitter::RDX, X64Emitter::RBX, viBase + vit * 4);
                        a.movzx16_rr(X64Emitter::RAX, X64Emitter::RDX);
                        a.shl32_ri(X64Emitter::RAX, 4);
                        a.and32_rr(X64Emitter::RAX, X64Emitter::R13);
                        a.movups_xm(X64Emitter::XMM0, X64Emitter::RBX, vfBase + fs * 16);
                        emitStoreMemMasked(dest, X64Emitter::XMM0);
                        if (vit != 0u) {
                            a.add32_ri(X64Emitter::RDX, 1);
                            a.movsx16_rr(X64Emitter::RDX, X64Emitter::RDX);
                            a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RDX);
                        }
                        return;
                    case 0x36: // LQD
                        a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                        if (vis != 0u) {
                            a.sub32_ri(X64Emitter::RAX, 1);
                            a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                            a.mov32_mr(X64Emitter::RBX, viBase + vis * 4, X64Emitter::RAX);
                        }
                        if (ft != 0u && !suppressVfWrite) {
                            a.movzx16_rr(X64Emitter::RCX, X64Emitter::RAX);
                            a.shl32_ri(X64Emitter::RCX, 4);
                            a.and32_rr(X64Emitter::RCX, X64Emitter::R13);
                            a.movups_xm_idx(X64Emitter::XMM0, X64Emitter::R12, X64Emitter::RCX, 0);
                            emitStoreMaskedVf(vfBase + ft * 16, dest, X64Emitter::XMM0);
                        }
                        return;
                    case 0x37: // SQD
                        a.mov32_rm(X64Emitter::RDX, X64Emitter::RBX, viBase + vit * 4);
                        if (vit != 0u) {
                            a.sub32_ri(X64Emitter::RDX, 1);
                            a.movsx16_rr(X64Emitter::RDX, X64Emitter::RDX);
                            a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RDX);
                        }
                        a.movzx16_rr(X64Emitter::RAX, X64Emitter::RDX);
                        a.shl32_ri(X64Emitter::RAX, 4);
                        a.and32_rr(X64Emitter::RAX, X64Emitter::R13);
                        a.movups_xm(X64Emitter::XMM0, X64Emitter::RBX, vfBase + fs * 16);
                        emitStoreMemMasked(dest, X64Emitter::XMM0);
                        return;
                    case 0x38: // DIV
                    {
                        const int fsf = static_cast<int>((lo >> 21) & 3u);
                        const int ftf = static_cast<int>((lo >> 23) & 3u);
                        a.mov64_rr(X64Emitter::RCX, X64Emitter::R15);
                        a.movss_xm(X64Emitter::XMM1, X64Emitter::RBX, vfBase + fs * 16 + fsf * 4);
                        a.movss_xm(X64Emitter::XMM2, X64Emitter::RBX, vfBase + ft * 16 + ftf * 4);
                        a.call_m(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, fnDiv)));
                        return;
                    }
                    case 0x39: // SQRT
                    {
                        const int ftf = static_cast<int>((lo >> 23) & 3u);
                        a.mov64_rr(X64Emitter::RCX, X64Emitter::R15);
                        a.movss_xm(X64Emitter::XMM1, X64Emitter::RBX, vfBase + ft * 16 + ftf * 4);
                        a.call_m(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, fnSqrt)));
                        return;
                    }
                    case 0x3A: // RSQRT
                    {
                        const int fsf = static_cast<int>((lo >> 21) & 3u);
                        const int ftf = static_cast<int>((lo >> 23) & 3u);
                        a.mov64_rr(X64Emitter::RCX, X64Emitter::R15);
                        a.movss_xm(X64Emitter::XMM1, X64Emitter::RBX, vfBase + fs * 16 + fsf * 4);
                        a.movss_xm(X64Emitter::XMM2, X64Emitter::RBX, vfBase + ft * 16 + ftf * 4);
                        a.call_m(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, fnRsqrt)));
                        return;
                    }
                    case 0x3B: // WAITQ -> flush pendingQ immediately if qCountdown > 0
                    {
                        const uint32_t lblQReady = a.createLabel();
                        a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, qCountdown)));
                        a.test32_rr(X64Emitter::RAX, X64Emitter::RAX);
                        a.jcc(X64Emitter::CC_E, lblQReady);
                        a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, qCountdown)), 0u);
                        a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, pendingQ)));
                        a.mov32_mr(X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, q)), X64Emitter::RAX);
                        a.bind(lblQReady);
                        return;
                    }
                    case 0x3C: // MTIR
                    {
                        if (vit == 0u) return;
                        const uint32_t comp = (lo >> 21) & 3u;
                        a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, vfBase + fs * 16 + static_cast<int32_t>(comp) * 4);
                        a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                        a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RAX);
                        return;
                    }
                    case 0x3D: // MFIR
                        if (ft == 0u || suppressVfWrite) return;
                        a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                        a.movsx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                        a.movd_xr(X64Emitter::XMM0, X64Emitter::RAX);
                        a.pshufd(X64Emitter::XMM0, X64Emitter::XMM0, 0x00);
                        emitStoreMaskedVf(vfBase + ft * 16, dest, X64Emitter::XMM0);
                        return;
                    case 0x3E: // ILWR
                    {
                        if (vit == 0u) return;
                        const int comp = (dest & 8u) ? 0 : (dest & 4u) ? 1 : (dest & 2u) ? 2 : 3;
                        a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                        a.movzx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                        a.shl32_ri(X64Emitter::RAX, 4);
                        a.and32_rr(X64Emitter::RAX, X64Emitter::R13);
                        a.mov32_rm_idx(X64Emitter::RCX, X64Emitter::R12, X64Emitter::RAX, comp * 4);
                        a.movsx16_rr(X64Emitter::RCX, X64Emitter::RCX);
                        a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RCX);
                        return;
                    }
                    case 0x3F: // ISWR
                        a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, viBase + vis * 4);
                        a.movzx16_rr(X64Emitter::RAX, X64Emitter::RAX);
                        a.shl32_ri(X64Emitter::RAX, 4);
                        a.and32_rr(X64Emitter::RAX, X64Emitter::R13);
                        a.mov32_rm(X64Emitter::RCX, X64Emitter::RBX, viBase + vit * 4);
                        a.movzx16_rr(X64Emitter::RCX, X64Emitter::RCX);
                        for (int c = 0; c < 4; ++c) {
                            if (dest & (8u >> c))
                                a.mov32_mr_idx(X64Emitter::R12, X64Emitter::RAX, c * 4, X64Emitter::RCX);
                        }
                        return;
                    case 0x68: // XTOP
                        if (vit == 0u) return;
                        a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, top)));
                        a.and32_ri(X64Emitter::RAX, 0x3FFu);
                        a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RAX);
                        return;
                    case 0x69: // XITOP
                        if (vit == 0u) return;
                        a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, itop)));
                        a.and32_ri(X64Emitter::RAX, 0x3FFu);
                        a.mov32_mr(X64Emitter::RBX, viBase + vit * 4, X64Emitter::RAX);
                        return;
                    case 0x6C: // XGKICK
                        a.mov64_rr(X64Emitter::RCX, X64Emitter::R15);
                        a.mov32_rm(X64Emitter::RDX, X64Emitter::RBX, viBase + vis * 4);
                        a.movzx16_rr(X64Emitter::RDX, X64Emitter::RDX);
                        a.mov32_ri(X64Emitter::R8, pcBytes);
                        a.call_m(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, fnXgkick)));
                        return;
                    default: return;
                    }
                }
                default: return;
                }
            }
            default: return;
            }
        };

        // Emit one instruction pair (upper + lower, handling I-bit, upperVfShadowReg, delaysNextBranchRead, pipelines)
        auto emitPairBody = [&](uint32_t idx, bool& setsBranchTaken, bool& isIndirectJump) {
            const auto& p = pairs[idx];
            const uint32_t pcBytes = idx * 8u;
            setsBranchTaken = false;
            isIndirectJump = false;

            // If this pair writes a VI with delaysNextBranchRead, save its old value BEFORE lower writes it!
            const bool saveOldVi = (p.lowerViWrite != 0u && p.delaysNextBranchRead);
            if (saveOldVi) {
                a.mov32_rm(X64Emitter::RAX, X64Emitter::RBX,
                           static_cast<int32_t>(offsetof(VU1State, vi)) + p.lowerViWrite * 4);
                a.mov32_mr(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, savedVi)), X64Emitter::RAX);
            }

            if (p.iBit) {
                if (!p.isUpperNop) emitUpper(p.hi);
                float imm = 0.0f;
                std::memcpy(&imm, &p.lo, 4);
                imm = normalizeVuOperand(imm);
                const uint32_t immBits = std::bit_cast<uint32_t>(imm);
                a.mov32_mi(X64Emitter::RBX, static_cast<int32_t>(offsetof(VU1State, i)), immBits);
            } else if (p.lowerReadsUpperVf && p.upperVfWrite != 0u) {
                // Save old VF[upperVfWrite] in XMM8 across upper, restore for lower, then restore upper result!
                const int32_t shadowOff = static_cast<int32_t>(offsetof(VU1State, vf)) + p.upperVfWrite * 16;
                a.movups_xm(X64Emitter::XMM8, X64Emitter::RBX, shadowOff);
                if (!p.isUpperNop) emitUpper(p.hi);
                a.movups_xm(X64Emitter::XMM9, X64Emitter::RBX, shadowOff);
                a.movups_mx(X64Emitter::RBX, shadowOff, X64Emitter::XMM8);
                if (!p.isLowerNop) {
                    const bool suppress = (p.lowerVfWrite == p.upperVfWrite);
                    emitLower(p.lo, pcBytes, suppress, setsBranchTaken, isIndirectJump);
                }
                a.movups_mx(X64Emitter::RBX, shadowOff, X64Emitter::XMM9);
            } else {
                if (!p.isUpperNop) emitUpper(p.hi);
                if (!p.isLowerNop) {
                    const bool suppress = (p.upperVfWrite != 0u && p.lowerVfWrite == p.upperVfWrite);
                    emitLower(p.lo, pcBytes, suppress, setsBranchTaken, isIndirectJump);
                }
            }

            // Update savedViValid for the NEXT instruction pair
            if (saveOldVi) {
                a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, savedViReg)), p.lowerViWrite);
                a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, savedViValid)), 1u);
            } else {
                a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, savedViValid)), 0u);
            }

            // Advance pipelines & cycle accounting (compute static VF RAW stall from prior 3 straight-line pairs)
            int32_t stepCycles = 1;
            if (idx > 0u && !pairs[idx - 1u].isBranch && !pairs[idx - 1u].eBit) {
                for (uint32_t back = 1u; back <= 3u && idx >= back; ++back) {
                    const auto& prev = pairs[idx - back];
                    if (back > 1u && (prev.isBranch || prev.eBit)) break;
                    if (prev.upperVfWrite != 0u && pairReadsVf(p.hi, p.lo, p.iBit, prev.upperVfWrite)) {
                        const int32_t needed = static_cast<int32_t>(4u - back) + 1;
                        if (needed > stepCycles) stepCycles = needed;
                    }
                }
            }
            emitAdvancePipelines(stepCycles);
            a.sub64_ri(X64Emitter::R14, stepCycles);
            a.add64_mr(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, cyclesExecuted)), stepCycles);
        };

        // ====================================================================
        // Emit all instruction pairs (trailing pure NOPs emit compact fallback exit)
        // ====================================================================
        uint32_t lastActivePair = 0u;
        for (uint32_t i = 0; i < pairCount; ++i) {
            const auto& p = pairs[i];
            if (!p.isUpperNop || !p.isLowerNop || p.iBit || p.eBit || p.dBit || p.tBit)
                lastActivePair = i;
        }
        // Keep 2 pairs after lastActivePair for delay slots
        const uint32_t activeLimit = (lastActivePair + 3u < pairCount) ? (lastActivePair + 3u) : pairCount;

        for (uint32_t i = 0; i < pairCount; ++i) {
            a.bind(pairLabels[i]);
            const auto& p = pairs[i];
            const uint32_t pcBytes = i * 8u;

            if (!p.supported || i >= activeLimit) {
                emitExit(pcBytes, VU_JIT_EXIT_FALLBACK);
                continue;
            }

            // If this pair is a branch or E-bit, check its delay slot (i + 1)
            if (p.isBranch || p.eBit) {
                const uint32_t delayIdx = (i + 1u < pairCount) ? (i + 1u) : 0u;
                const auto& dp = pairs[delayIdx];
                if (!dp.supported || dp.isBranch || dp.eBit) {
                    emitExit(pcBytes, VU_JIT_EXIT_FALLBACK);
                    continue;
                }

                // Check cycle budget before executing pair + delay slot (need >= 2 cycles)
                const uint32_t lblEnough = a.createLabel();
                a.cmp32_ri(X64Emitter::R14, 2); // R14 is small positive int64; safe if <= INT32_MAX
                a.jcc(X64Emitter::CC_GE, lblEnough);
                emitExit(pcBytes, VU_JIT_EXIT_BUDGET);
                a.bind(lblEnough);

                bool setsBranchTaken = false;
                bool isIndirectJump = false;
                emitPairBody(i, setsBranchTaken, isIndirectJump);

                // Execute delay slot inline
                bool dummyBr = false, dummyInd = false;
                emitPairBody(delayIdx, dummyBr, dummyInd);

                if (p.eBit) {
                    // Program ended after delay slot!
                    uint32_t endPc = (pcBytes + 16u) & (codeSize - 1u);
                    if (setsBranchTaken) {
                        // Branch + E-bit together: exit to interpreter for exact edge semantics?
                        // Actually, E-bit ends after delay slot; branch target becomes next PC if taken.
                        if (!isIndirectJump) {
                            const int16_t imm11 = static_cast<int16_t>(static_cast<int32_t>((p.lo & 0x7FFu) << 21) >> 21);
                            const uint32_t targetPc = (pcBytes + 8u + static_cast<uint32_t>(static_cast<int32_t>(imm11) * 8)) & (codeSize - 1u);
                            const uint32_t lblNotTaken = a.createLabel();
                            a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTaken)));
                            a.test32_rr(X64Emitter::RAX, X64Emitter::RAX);
                            a.jcc(X64Emitter::CC_E, lblNotTaken);
                            emitExit(targetPc, VU_JIT_EXIT_ENDED);
                            a.bind(lblNotTaken);
                        } else {
                            a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTarget)));
                            a.mov32_mr(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, exitPc)), X64Emitter::RAX);
                            a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, exitReason)), VU_JIT_EXIT_ENDED);
                            a.jmp(lblEpilogue);
                            continue;
                        }
                    }
                    emitExit(endPc, VU_JIT_EXIT_ENDED);
                    continue;
                }

                // Branch (without E-bit)
                const uint32_t fallthroughIdx = (i + 2u < pairCount) ? (i + 2u) : 0u;
                if (isIndirectJump) {
                    // JR / JALR: dispatch via jumpTable[branchTarget >> 3]
                    a.mov32_rm(X64Emitter::RDX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTarget)));
                    const uint32_t lblOkBudget = a.createLabel();
                    a.test64_rr(X64Emitter::R14, X64Emitter::R14);
                    a.jcc(X64Emitter::CC_G, lblOkBudget);
                    a.mov32_mr(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, exitPc)), X64Emitter::RDX);
                    a.mov32_mi(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, exitReason)), VU_JIT_EXIT_BUDGET);
                    a.jmp(lblEpilogue);
                    a.bind(lblOkBudget);
                    a.shr32_ri(X64Emitter::RDX, 3);
                    a.mov64_rm(X64Emitter::RAX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, jumpTable)));
                    a.mov64_rm_idx(X64Emitter::RAX, X64Emitter::RAX, X64Emitter::RDX, 3, 0);
                    a.jmp_r(X64Emitter::RAX);
                } else {
                    const int16_t imm11 = static_cast<int16_t>(static_cast<int32_t>((p.lo & 0x7FFu) << 21) >> 21);
                    const uint32_t targetPc = (pcBytes + 8u + static_cast<uint32_t>(static_cast<int32_t>(imm11) * 8)) & (codeSize - 1u);
                    const uint32_t targetIdx = targetPc >> 3;
                    const uint32_t lblNotTaken = a.createLabel();
                    a.mov32_rm(X64Emitter::RAX, X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, branchTaken)));
                    a.test32_rr(X64Emitter::RAX, X64Emitter::RAX);
                    a.jcc(X64Emitter::CC_E, lblNotTaken);
                    // Taken: check budget on back-edges
                    if (targetIdx <= i) {
                        const uint32_t lblCont = a.createLabel();
                        a.test64_rr(X64Emitter::R14, X64Emitter::R14);
                        a.jcc(X64Emitter::CC_G, lblCont);
                        emitExit(targetPc, VU_JIT_EXIT_BUDGET);
                        a.bind(lblCont);
                    }
                    a.jmp(pairLabels[targetIdx]);
                    a.bind(lblNotTaken);
                    a.jmp(pairLabels[fallthroughIdx]);
                }
                continue;
            }

            // Normal straight-line pair: check remainingCycles > 0 if this is pair 0 or could wrap
            bool dummyBr = false, dummyInd = false;
            emitPairBody(i, dummyBr, dummyInd);
            if (i + 1u == pairCount) {
                // Wrap around to PC 0 with budget check
                const uint32_t lblCont = a.createLabel();
                a.test64_rr(X64Emitter::R14, X64Emitter::R14);
                a.jcc(X64Emitter::CC_G, lblCont);
                emitExit(0u, VU_JIT_EXIT_BUDGET);
                a.bind(lblCont);
                a.jmp(pairLabels[0]);
            }
        }

        // ====================================================================
        // Epilogue
        // ====================================================================
        a.bind(lblEpilogue);
        a.mov64_mr(X64Emitter::R15, static_cast<int32_t>(offsetof(VuJitContext, remainingCycles)), X64Emitter::R14);
        a.ldmxcsr(X64Emitter::RSP, 0x20);
        for (int i = 0; i < 10; ++i)
            a.movups_xm(static_cast<X64Emitter::Xmm>(6 + i), X64Emitter::RSP, 0x30 + i * 16);
        a.add_rsp(0xD8);
        a.pop(X64Emitter::R15);
        a.pop(X64Emitter::R14);
        a.pop(X64Emitter::R13);
        a.pop(X64Emitter::R12);
        a.pop(X64Emitter::RDI);
        a.pop(X64Emitter::RSI);
        a.pop(X64Emitter::RBP);
        a.pop(X64Emitter::RBX);
        a.ret();

        if (!a.patchAll()) return false;

        // Allocate executable memory
        const size_t bytes = a.code.size();
        void* mem = VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!mem) return false;
        std::memcpy(mem, a.code.data(), bytes);
        DWORD oldProt = 0;
        if (!VirtualProtect(mem, bytes, PAGE_EXECUTE_READ, &oldProt)) {
            VirtualFree(mem, 0, MEM_RELEASE);
            return false;
        }
        FlushInstructionCache(GetCurrentProcess(), mem, bytes);

        out.execMem = mem;
        out.execSize = bytes;
        out.entry = reinterpret_cast<Vu1CompiledProgram::EntryFn>(mem);
        out.pairCount = pairCount;
        out.jumpTable.resize(pairCount);
        auto* base = static_cast<uint8_t*>(mem);
        for (uint32_t i = 0; i < pairCount; ++i)
            out.jumpTable[i] = base + a.labels[pairLabels[i]];
        out.codeGeneration = generation;
        out.codePtr = vuCode;
        out.codeSize = codeSize;
        out.usesMacPipe = readsMac;
        out.usesClipPipe = usesClip;
        out.usesQPipe = usesQ;
        out.valid = true;
        return true;
    }

private:
    static bool isUpperSupported(uint32_t hi) noexcept {
        const uint8_t op = static_cast<uint8_t>(hi & 0x3Fu);
        if (op <= 0x2Fu) return true;
        if (op >= 0x3Cu) {
            const uint8_t spec = static_cast<uint8_t>((hi & 3u) | ((hi >> 4) & 0x7Cu));
            return spec <= 0x30u && spec != 0x2Bu;
        }
        return false;
    }

    static bool isLowerSupported(uint32_t lo) noexcept {
        if (lo == 0x00000000u || lo == 0x8000033Cu) return true;
        const uint8_t top7 = static_cast<uint8_t>((lo >> 25) & 0x7Fu);
        switch (top7) {
        case 0x00: case 0x01: case 0x04: case 0x05:
        case 0x08: case 0x09:
        case 0x10: case 0x11: case 0x12: case 0x13:
        case 0x18: case 0x1A: case 0x1B: case 0x1C:
        case 0x20: case 0x21: case 0x24: case 0x25:
        case 0x28: case 0x29: case 0x2C: case 0x2D: case 0x2E: case 0x2F:
            return true;
        case 0x40: {
            const uint8_t funct = static_cast<uint8_t>(lo & 0x3Fu);
            if (funct == 0x30u || funct == 0x31u || funct == 0x32u || funct == 0x34u || funct == 0x35u)
                return true;
            if (funct >= 0x3Cu) {
                const uint8_t lspec = static_cast<uint8_t>((lo & 3u) | ((lo >> 4) & 0x7Cu));
                if ((lspec >= 0x30u && lspec <= 0x31u) ||
                    (lspec >= 0x34u && lspec <= 0x3Fu) ||
                    lspec == 0x68u || lspec == 0x69u || lspec == 0x6Cu)
                    return true;
            }
            return false;
        }
        default:
            return false;
        }
    }

    static uint8_t getUpperVfWrite(uint32_t hi) noexcept {
        const uint8_t op = static_cast<uint8_t>(hi & 0x3Fu);
        if (op <= 0x2Fu) return static_cast<uint8_t>((hi >> 6) & 0x1Fu); // FD
        if (op >= 0x3Cu) {
            const uint8_t spec = static_cast<uint8_t>((hi & 3u) | ((hi >> 4) & 0x7Cu));
            if ((spec >= 0x10u && spec <= 0x17u) || spec == 0x1Du)
                return static_cast<uint8_t>((hi >> 16) & 0x1Fu); // FT
        }
        return 0u;
    }

    static uint8_t getLowerVfWrite(uint32_t lo) noexcept {
        if (lo == 0x00000000u || lo == 0x8000033Cu) return 0u;
        const uint8_t top7 = static_cast<uint8_t>((lo >> 25) & 0x7Fu);
        if (top7 == 0x00u) return static_cast<uint8_t>((lo >> 16) & 0x1Fu); // LQ -> FT
        if (top7 == 0x40u && (lo & 0x3Fu) >= 0x3Cu) {
            const uint8_t lspec = static_cast<uint8_t>((lo & 3u) | ((lo >> 4) & 0x7Cu));
            if (lspec == 0x30u || lspec == 0x31u || lspec == 0x34u || lspec == 0x36u || lspec == 0x3Du)
                return static_cast<uint8_t>((lo >> 16) & 0x1Fu); // MOVE/MR32/LQI/LQD/MFIR -> FT
        }
        return 0u;
    }

    static bool pairReadsVf(uint32_t hi, uint32_t lo, bool iBit, uint8_t reg) noexcept {
        if (reg == 0u) return false;
        const uint8_t uop = static_cast<uint8_t>(hi & 0x3Fu);
        const uint8_t uspec = static_cast<uint8_t>((hi & 3u) | ((hi >> 4) & 0x7Cu));
        if (!(uop >= 0x3Cu && (uspec == 0x2Fu || uspec == 0x30u))) {
            const uint8_t ufs = static_cast<uint8_t>((hi >> 11) & 0x1Fu);
            const uint8_t uft = static_cast<uint8_t>((hi >> 16) & 0x1Fu);
            if (ufs == reg) return true;
            // Operations that read FT (all except q/i/ITOF/FTOI/ABS)
            bool readsFt = (uop <= 0x1Bu) || (uop >= 0x28u && uop <= 0x2Fu);
            if (uop >= 0x3Cu) {
                readsFt = (uspec <= 0x0Fu) || (uspec >= 0x18u && uspec <= 0x1Bu) ||
                          uspec == 0x1Fu || (uspec >= 0x28u && uspec <= 0x2Eu);
            }
            if (readsFt && uft == reg) return true;
        }
        return !iBit && lowerReadsVf(lo, reg);
    }

    static bool lowerReadsVf(uint32_t lo, uint8_t reg) noexcept {
        if (reg == 0u || lo == 0x00000000u || lo == 0x8000033Cu) return false;
        const uint8_t top7 = static_cast<uint8_t>((lo >> 25) & 0x7Fu);
        const uint8_t fs = static_cast<uint8_t>((lo >> 11) & 0x1Fu);
        const uint8_t ft = static_cast<uint8_t>((lo >> 16) & 0x1Fu);
        if (top7 == 0x01u) return fs == reg; // SQ
        if (top7 == 0x40u && (lo & 0x3Fu) >= 0x3Cu) {
            const uint8_t lspec = static_cast<uint8_t>((lo & 3u) | ((lo >> 4) & 0x7Cu));
            if (lspec == 0x30u || lspec == 0x31u || lspec == 0x35u || lspec == 0x37u || lspec == 0x3Cu)
                return fs == reg; // MOVE/MR32/SQI/SQD/MTIR
            if (lspec == 0x38u || lspec == 0x3Au) return fs == reg || ft == reg; // DIV/RSQRT
            if (lspec == 0x39u) return ft == reg; // SQRT
        }
        return false;
    }

    static uint8_t getLowerViWrite(uint32_t lo, bool& delaysBranch) noexcept {
        delaysBranch = false;
        if (lo == 0x00000000u || lo == 0x8000033Cu) return 0u;
        const uint8_t top7 = static_cast<uint8_t>((lo >> 25) & 0x7Fu);
        const uint8_t vit = static_cast<uint8_t>((lo >> 16) & 0xFu);
        const uint8_t vis = static_cast<uint8_t>((lo >> 11) & 0xFu);
        const uint8_t vid = static_cast<uint8_t>((lo >> 6) & 0xFu);
        switch (top7) {
        case 0x04: case 0x08: case 0x09: // ILW, IADDIU, ISUBIU
            delaysBranch = true;
            return vit;
        case 0x10: case 0x12: case 0x13: // FCEQ, FCAND, FCOR -> vi1
            return 1u;
        case 0x18: case 0x1A: case 0x1B: case 0x1C: // FMEQ, FMAND, FMOR, FCGET
            return vit;
        case 0x21: case 0x25: // BAL, JALR
            return vit;
        case 0x40: {
            const uint8_t funct = static_cast<uint8_t>(lo & 0x3Fu);
            if (funct == 0x30u || funct == 0x31u || funct == 0x34u || funct == 0x35u) {
                delaysBranch = true;
                return vid;
            }
            if (funct == 0x32u) {
                delaysBranch = true;
                return vit;
            }
            if (funct >= 0x3Cu) {
                const uint8_t lspec = static_cast<uint8_t>((lo & 3u) | ((lo >> 4) & 0x7Cu));
                if (lspec == 0x34u || lspec == 0x36u) return vis; // LQI, LQD
                if (lspec == 0x35u || lspec == 0x37u) return vit; // SQI, SQD
                if (lspec == 0x3Cu || lspec == 0x3Eu) { delaysBranch = true; return vit; } // MTIR, ILWR
                if (lspec == 0x68u || lspec == 0x69u) return vit; // XTOP, XITOP
            }
            return 0u;
        }
        default:
            return 0u;
        }
    }
};

// Content-addressed cache of compiled VU1 programs (zero recompiles on repeated MPG uploads)
struct Vu1ProgramCache {
    struct Entry {
        uint64_t hash = 0;
        std::vector<uint8_t> codeCopy;
        Vu1CompiledProgram program;
        bool compileFailed = false;
    };

    std::vector<std::unique_ptr<Entry>> entries;
    const uint8_t* lastCode = nullptr;
    uint32_t lastSize = 0;
    uint64_t lastGen = UINT64_MAX;
    Entry* lastEntry = nullptr;

    static uint64_t hashCode(const uint8_t* data, uint32_t size) noexcept {
        uint64_t h = 14695981039346656037ull;
        const uint32_t n64 = size >> 3;
        for (uint32_t i = 0; i < n64; ++i) {
            uint64_t v = 0;
            std::memcpy(&v, data + i * 8u, 8);
            h ^= v;
            h *= 1099511628211ull;
        }
        return h;
    }

    Entry* getOrCompile(const uint8_t* vuCode, uint32_t codeSize, uint64_t generation) {
        if (lastEntry && lastCode == vuCode && lastSize == codeSize && lastGen == generation)
            return lastEntry;
        const uint64_t h = hashCode(vuCode, codeSize);
        for (auto& e : entries) {
            if (e->hash == h && e->codeCopy.size() == codeSize &&
                std::memcmp(e->codeCopy.data(), vuCode, codeSize) == 0) {
                lastCode = vuCode;
                lastSize = codeSize;
                lastGen = generation;
                lastEntry = e.get();
                return e.get();
            }
        }
        if (entries.size() >= 64u)
            entries.erase(entries.begin());
        auto e = std::make_unique<Entry>();
        e->hash = h;
        e->codeCopy.assign(vuCode, vuCode + codeSize);
        e->compileFailed = !Vu1JitCompiler::compile(vuCode, codeSize, generation, e->program);
        Entry* raw = e.get();
        entries.push_back(std::move(e));
        lastCode = vuCode;
        lastSize = codeSize;
        lastGen = generation;
        lastEntry = raw;
        return raw;
    }
};

#endif // DRAKENGARD_VU1_JIT_SUPPORTED

} // namespace drakengard
