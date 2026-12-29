"""(LPZ 2.x TEST81) Generates lsfg/icon_k.h with the kernel of the world icons (cb_ic) - copy of mkcombo.py.
Before: Generates lsfg/combo_k.h with the combo's kernels compiled for the PS5 (out/*.bin/.cache/.txt of ps5.sh).
The code goes into the ELF; the injector puts it into the dead space of the XRS pipe only when the combo is turned on (combo.h).
usage: python -I mkcombo.py"""
import os, re, struct
H = os.path.dirname(os.path.abspath(__file__)); OUT = os.path.join(H, 'out')
DST = os.path.join(H, '..', '..', 'lsfg', 'icon_k.h')
# name, push (dwords), local group
KS = [('cb_ic', 2, 16), ('cb_bc', 0, 16), ('vg_gm_g', 2, 8), ('vg_gm_n', 2, 8)]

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
     '/* XRS (TEST81): kernel of the world icons at 60 (xrs/combo/cb_ic.comp; ps5.sh + mkicon.py). Generated - do not edit.',
     ' * off = offset inside IC_CODE (the injector adds where the code goes: right after EX\'s code). */',
     '#pragma once', '#include "lsfg_types.h"',
     'static const struct lp_kernel IC_KERNEL = ' + rows[0].split(' /*')[0].strip().rstrip(',') + ';',
     'static const struct lp_kernel GMG_KERNEL = ' + rows[2].split(' /*')[0].strip().rstrip(',') + ';   /* (TEST81) vg_sync_gmont -DGATE_FULL (only with counter/menu) */',
     'static const struct lp_kernel GMN_KERNEL = ' + rows[3].split(' /*')[0].strip().rstrip(',') + ';   /* (TEST81) vg_sync_gmont -DNOPV (without counter/menu) */',
     'static const struct lp_kernel BC_KERNEL = ' + rows[1].split(' /*')[0].strip().rstrip(',') + ';   /* (TEST81) bench capture (cb_bc) */',
     'static const uint32_t IC_HIPATCH[%d] = {%s};' % (len(hip), ','.join(map(str, hip))),
     'static const unsigned char IC_CODE[%d] = {%s};' % (len(code), ','.join(map(str, code)))]
open(DST, 'w', newline='\n').write('\n'.join(s) + '\n')
print('icon_k.h:', len(code), 'bytes,', len(hip), 'hipatch'); print(rows)
