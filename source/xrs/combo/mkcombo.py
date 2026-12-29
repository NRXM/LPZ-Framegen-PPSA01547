"""(LPZ 2.x combo) Generates lsfg/combo_k.h with the combo's kernels compiled for the PS5 (out/*.bin/.cache/.txt of ps5.sh).
The code goes into the ELF; the injector puts it into the dead space of the XRS pipe only when the combo is turned on (combo.h).
usage: python -I mkcombo.py"""
import os, re, struct
H = os.path.dirname(os.path.abspath(__file__)); OUT = os.path.join(H, 'out')
DST = os.path.join(H, '..', '..', 'lsfg', 'combo_k.h')
# name, push (dwords), local group
KS = [('cb_in', 2, 8), ('cb_a', 0, 8), ('cb_zh', 0, 8), ('cb_zm', 0, 8), ('cb_f1', 0, 16), ('cb_f2', 0, 16), ('cb_dmw', 2, 8), ('cb_cp', 2, 8)]   # (TEST78) cb_m x8 -> cb_f1 + cb_f2

def kinfo(sid):   # the same way as mklsfg/p75 (RADV with bytes in the text)
    d = open(os.path.join(OUT, sid + '.cache'), 'rb').read(); txt = open(os.path.join(OUT, sid + '.txt')).read()
    assert 'Shader disassembly is not supported' not in txt
    code = open(os.path.join(OUT, sid + '.bin'), 'rb').read(); i = d.find(code[:32]); assert i > 0
    base = i - 1320
    w = lambda o: struct.unpack_from('<I', d, o + base)[0]
    dis = txt.split('disasm:', 1)[1]
    assert 'scratch_load' not in dis and 'scratch_store' not in dis, sid
    r1, r2 = w(0xcc), w(0xd0); assert not (r2 & 1)
    n0 = 1 + sum(len(mm.group(1).split()) for mm in (re.search(r';\s*([0-9a-f]{8}(?:\s+[0-9a-f]{8})*)\s*$', l) for l in dis.split('s_endpgm')[0].splitlines()[:-1]) if mm)
    rep = n0 * 4 != len(code); idx = 0; hits = []; lastw = 0
    for line in dis.splitlines():
        mm = re.search(r';\s*([0-9a-f]{8}(?:\s+[0-9a-f]{8})*)\s*$', line)
        if not mm:
            rp = re.search(r'\(then repeated (\d+) times\)', line)
            if rp and rep: idx += lastw * int(rp.group(1))
            continue
        lastw = len(mm.group(1).split())
        if re.search(r's_movk_i32 s\d+, 0x8000(?![0-9a-fx])', line):
            assert (int(mm.group(1).split()[0], 16) & 0xff80ffff) == 0xb0008000; hits.append(idx)
        idx += len(mm.group(1).split())
        if 's_endpgm' in line: break
    assert idx * 4 == len(code), (sid, idx * 4, len(code))
    return code, r1, r2, hits

code = b''; rows = []; hip = []
for n, np_, lx in KS:
    c, r1, r2, hits = kinfo(n)
    off = len(code); hip += [off // 4 + j for j in hits]
    code += c + b'\0' * (-len(c) % 256)
    rows.append('  {%#x, %#x, %#x, %d, %d, 1, %d, 0, 0}, /* %s (%d bytes) */' % (off, r1, r2, lx, lx, np_, n, len(c)))
s = ['/* Copyright (C) 2026 LPZ - SPDX-License-Identifier: GPL-3.0-or-later */',
     '/* XRS combo (Lossless on screen, XRS where it is better): own kernels (xrs/combo: cb_in, cb_a, cb_zh, cb_zm, cb_f1, cb_f2, cb_dmw; ps5.sh + mkcombo.py). Generated - do not edit.',
     ' * off = offset inside CB_CODE (the injector adds where the code goes in the dead space of the pipe). */',
     '#pragma once', '#include "lsfg_types.h"',
     'enum { ' + ', '.join('CBK_' + n[3:].upper() for n, _, _ in KS) + ', CB_NK };',
     'static const struct lp_kernel CB_KERNELS[CB_NK] = {', *rows, '};',
     'static const uint32_t CB_HIPATCH[%d] = {%s};' % (len(hip), ','.join(map(str, hip))),
     'static const unsigned char CB_CODE[%d] = {%s};' % (len(code), ','.join(map(str, code)))]
open(DST, 'w', newline='\n').write('\n'.join(s) + '\n')
print('combo_k.h:', len(KS), 'kernels,', len(code), 'bytes of code,', len(hip), 'hipatch')
for r in rows: print(r)
