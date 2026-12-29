"""(LPZ 2.x TEST93-TAA) Generates lsfg/taa_k.h with the kernel of the capture of the game's upscaler (cb_tc) - copy of mkicon.py.
Before: (LPZ 2.x TEST81) Generates lsfg/icon_k.h with the kernel of the world icons (cb_ic) - copy of mkcombo.py.
Before: Generates lsfg/combo_k.h with the combo's kernels compiled for the PS5 (out/*.bin/.cache/.txt of ps5.sh).
The code goes into the ELF; the injector puts it into the dead space of the XRS pipe only when the combo is turned on (combo.h).
usage: python -I mkcombo.py"""
import os, re, struct
H = os.path.dirname(os.path.abspath(__file__)); OUT = os.path.join(H, 'out')
DST = os.path.join(H, '..', '..', 'lsfg', 'taa_k.h')
# name, push (dwords), local group
KS = [('cb_tc', 2, 16)]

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


c, r1, r2, hits = kinfo('cb_tc')
code = c + b'\0' * (-len(c) % 256)
s = ['/* Copyright (C) 2026 LPZ - SPDX-License-Identifier: GPL-3.0-or-later */',
     '/* (TEST93-TAA) kernel of the capture of the game\'s upscaler (xrs/combo/cb_tc.comp; ps5.sh cb_tc + mktaa.py). Generated - do not edit.',
     ' * off = 0: the injector (mihawk/taa_hook.h) puts the code into its own area and uses the address there. */',
     '#pragma once', '#include "lsfg_types.h"',
     'static const struct lp_kernel TC_KERNEL = {0, %#x, %#x, 16, 16, 1, 2, 0, 0};   /* cb_tc (%d bytes) */' % (r1, r2, len(c)),
     'static const uint32_t TC_HIPATCH[%d] = {%s};' % (max(len(hits), 1), ','.join(map(str, hits)) if hits else '0'),
     '#define TC_NHIPATCH %du' % len(hits),
     'static const unsigned char TC_CODE[%d] = {%s};' % (len(code), ','.join(map(str, code))), '']
open(DST, 'w', newline='\n').write('\n'.join(s))
print('taa_k.h: cb_tc %d bytes (block %d), rsrc1 %#x rsrc2 %#x, hipatch %s' % (len(c), len(code), r1, r2, hits))
