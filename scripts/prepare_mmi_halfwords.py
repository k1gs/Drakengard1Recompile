"""Correct three packed-halfword emitters without changing original guest units."""
import re

INSTRUCTION = re.compile(
    r"^    // 0x(?P<pc>[0-9a-f]+): 0x(?P<word>[0-9a-f]+)  "
    r"(?P<name>pmulth|pmfhl\.uw|pinteh)\b[^\n]*\n"
    r"    ctx->pc = 0x(?P<assigned_pc>[0-9a-fA-F]+)u;\n", re.MULTILINE)
IDENTITIES = {'pmulth': 0x71ae6f09 & 0xfc0007ff,
              'pmfhl.uw': 0x70007070 & 0xfc0007ff,
              'pinteh': 0x71cd6aa9 & 0xfc0007ff}


def _compact(text):
    return re.sub(r'\s+', '', text)


def correct_halfword_mmi(text):
    if '"ee_mmi_halfword.h"' in text or 'drakengard::eePmulth(' in text:
        raise ValueError('Expected unprepared packed-halfword source')
    changes = []
    for match in INSTRUCTION.finditer(text):
        pc, word = int(match['pc'], 16), int(match['word'], 16)
        name = match['name']
        if pc != int(match['assigned_pc'], 16) or word & 0xfc0007ff != IDENTITIES[name]:
            raise ValueError('Packed-halfword instruction identity mismatch')
        rs, rt, rd = (word >> 21) & 31, (word >> 16) & 31, (word >> 11) & 31
        if name == 'pmulth':
            expected = f'''{{ __m128i prod = _mm_madd_epi16(GPR_VEC(ctx, {rs}), GPR_VEC(ctx, {rt}));
   int32_t p0 = _mm_cvtsi128_si32(prod);
   int32_t p1 = _mm_cvtsi128_si32(_mm_srli_si128(prod, 4));
   int32_t p2 = _mm_cvtsi128_si32(_mm_srli_si128(prod, 8));
   int32_t p3 = _mm_cvtsi128_si32(_mm_srli_si128(prod, 12));
   int64_t result = (int64_t)p0 + (int64_t)p1 + (int64_t)p2 + (int64_t)p3;
   ctx->lo = (uint32_t)result; ctx->hi = (uint32_t)(result >> 32);
   SET_GPR_U64(ctx, {rd}, result); }}'''
            end = text.find('}', match.end())
            if end < 0:
                raise ValueError('Unclosed packed multiply emitter')
            end += 1
            call = f'drakengard::eePmulth(ctx, GPR_VEC(ctx, {rs}), GPR_VEC(ctx, {rt}))'
        else:
            expression = (f'PS2_PMFHL_UW(ctx->hi, ctx->lo)' if name == 'pmfhl.uw'
                          else f'PS2_PINTEH(GPR_VEC(ctx, {rs}), GPR_VEC(ctx, {rt}))')
            expected = f'SET_GPR_VEC(ctx, {rd}, {expression});'
            end = text.find(';', match.end())
            if end < 0:
                raise ValueError('Unclosed packed read/interleave emitter')
            end += 1
            call = ('drakengard::eePmfhlUw(ctx)' if name == 'pmfhl.uw'
                    else f'drakengard::eePinteh(GPR_VEC(ctx, {rs}), GPR_VEC(ctx, {rt}))')
        if _compact(text[match.end():end]) != _compact(expected):
            raise ValueError(f'Unreviewed {name} emitter at {pc:#x}')
        # PMULTH must update HI/LO even for rd=zero. Evaluate it before the
        # register setter, whose zero-register guard could otherwise skip it.
        replacement = (f'    {{ const auto result={call}; SET_GPR_VEC(ctx, {rd}, result); }}'
                       if name == 'pmulth' else f'    SET_GPR_VEC(ctx, {rd}, {call});')
        changes.append((match.end(), end, replacement))
    for start, end, replacement in reversed(changes):
        text = text[:start] + replacement + text[end:]
    if re.search(r'PS2_(?:PMFHL_UW|PINTEH)\(', text):
        raise ValueError('Unbound packed-halfword macro consumer')
    return ('#include "ee_mmi_halfword.h"\n' + text if changes else text), len(changes)
