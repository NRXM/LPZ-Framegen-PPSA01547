"""Menoli mkpipe - builds, on the PC, the MihawkGen pipeline to run inside the game:
kernels (gfx1030 code + RSRC), intermediate images, weights and the pass list, in the
same order and with the same parameters as framegen/src/fg_neural.cpp. Generates pipe.h and weights.bin."""
import struct, json, os, re

HERE = os.path.dirname(os.path.abspath(__file__))
FGW = os.path.join(HERE, 'network.fgw')   # MihawkGen network (GPL-3.0, github.com/mihawk-99/PS5_MihawkGen)
# output = the game's screen buffers: 3840x2160, or 2560x1440 with LPZ_OUT=1440 (1440p swapchain). The 1440p pipe uses the shaders
# *_1440 / down33 (source/shaders/compile1440.sh) and does not touch pipe.h or weights.bin (the 4K ones stay).
OUTR = os.environ.get('LPZ_OUT', '')   # (1080p) '1440', '1080' or '' (4K)
OUT1440 = OUTR in ('1440', '1080')     # output smaller than 4K (the name comes from 1440p)
W, H = {'1440': (2560, 1440), '1080': (1920, 1080)}.get(OUTR, (3840, 2160))   # the game's screen buffers
DOWN, RCAS = {'1440': ('down33', 'rcas_1440'), '1080': ('down22', 'rcas_1080')}.get(OUTR, ('down', 'rcas'))
WW, WH = 512, 288                    # working size (kWorkingHeight = 288)
cd = lambda a, b: -(-a // b)

# ---- kernels: code + RSRC read from RADV's cache
def kernel_info(name):
    d = open(os.path.join(HERE, name + '.cache'), 'rb').read(); code = open(os.path.join(HERE, name + '.bin'), 'rb').read()
    i = d.find(code[:32]); assert i > 0, name; base = i - 1320
    if i != 1320:   # a newer Mesa (26: code at 928) puts RSRC1/2 somewhere else: found by the pattern, as in mklsfg.py
        cand = [o for o in range(0, i - 8, 4) if (struct.unpack_from('<I', d, o)[0] & 0xffffffc0) == 0x602c0000
                and 1 <= (struct.unpack_from('<I', d, o + 4)[0] >> 1) & 31 <= 16 and struct.unpack_from('<I', d, o + 4)[0] >> 13 == 0]
        assert len(cand) == 1, (name, cand); base = cand[0] - 0xcc
    w = lambda o: struct.unpack_from('<I', d, o + base)[0]
    dis = open(os.path.join(HERE, name + '.txt')).read().split('disasm:', 1)[1]
    assert 'scratch_' not in dis, name + ' usa scratch'
    r1, r2 = w(0xcc), w(0xd0)
    assert r2 & 1 == 0, name + ' SCRATCH_EN'
    return dict(name=name, code=code, rsrc1=r1, rsrc2=r2, user=(r2 >> 1) & 31)

kernels = []; kidx = {}
def K(name, nz=1):
    key = (name, nz)
    if key not in kidx:
        info = kernel_info(name); info['nz'] = nz; kidx[key] = len(kernels); kernels.append(info)
    return kidx[key]

# ---- weights (same conversion as parse() in fg_neural.cpp)
b = open(FGW, 'rb').read(); at = 0
def u32():
    global at; v = struct.unpack_from('<I', b, at)[0]; at += 4; return v
assert u32() == 0x31574746
nblk = u32(); blocks = [tuple(u32() for _ in range(4)) for _ in range(nblk)]
weights = bytearray(); convs = []
for bi, (scale, width, nconv, radius) in enumerate(blocks):
    layers = []
    for c in range(nconv + 1):
        cin, cout, leaky = u32(), u32(), u32()
        ig, og = cd(cin, 4), cd(cout, 4)
        wf = og * 9 * ig * 16; bf = og * 4
        wbase = len(weights) // 16; weights += b[at:at + wf * 4]; at += wf * 4
        bbase = len(weights) // 16; weights += b[at:at + bf * 4]; at += bf * 4
        layers.append(dict(cin=cin, cout=cout, leaky=leaky, ig=ig, og=og, wbase=wbase, bbase=bbase))
    convs.append(layers)
assert at == len(b)
if not OUT1440: open(os.path.join(HERE, 'weights.bin'), 'wb').write(weights)

# ---- images (offsets inside the image region; linear, rows in multiples of 256 B)
images = []
def IMG(w, h, layers=1, fmt=71, bpp=8):
    assert (w * bpp) % 256 == 0, (w, bpp)
    off = sum(cd(im['size'], 0x10000) * 0x10000 for im in images)
    images.append(dict(off=off, w=w, h=h, layers=layers, fmt=fmt, size=w * h * bpp * layers)); return len(images) - 1
GAME_PREV, GAME_CUR, GAME_GEN = -1, -2, -3   # GAME_GEN = 3rd screen buffer (boot3)
blk = []
for (scale, width, nconv, radius), layers in zip(blocks, convs):
    w, h = WW // scale, WH // scale
    nl = max([2] + [max(L['ig'], L['og']) for L in layers])
    blk.append(dict(scale=scale, w=w, h=h, radius=radius, layers=layers, nl=nl))
work = [IMG(WW, WH), IMG(WW, WH)]
for B in blk:
    B['pooled'] = [IMG(B['w'], B['h']), IMG(B['w'], B['h'])]
    B['feat'] = [IMG(B['w'], B['h'], B['nl']), IMG(B['w'], B['h'], B['nl'])]
    B['flow'] = IMG(B['w'], B['h']); B['mask'] = IMG(B['w'], B['h'])
OUT = GAME_GEN                     # the generated frame goes to the 3rd screen buffer (through RCAS)
RASC = IMG(W, H, 1, 56, 4)         # linear scratch image: output of final, input of RCAS
SNAP = [IMG(960, 540, 1, 56, 4), IMG(960, 540, 1, 56, 4)]   # copies of the inputs (snapshot mode)
# clean pixels below the counter and the menu (the real frame becomes the 'previous' of the next one: the frame gen
# must not see the drawing, or it drags it along with the scene)
OVX, OVY, OVW_, OVH_ = 48, 48, 273, 112
MNX, MNY, MNW_, MNH_ = (W - 1472) // 2, (H - 1088) // 2, 1472, 1088
SAVE_OV = IMG(320, OVH_, 1, 56, 4); SAVE_MN = IMG(MNW_, MNH_, 1, 56, 4)

# ---- passes (fg_neural.cpp, same order). bindings: ('S'|'I'|'B', image)
passes = []
f32 = lambda x: struct.unpack('<I', struct.pack('<f', x))[0]
def P(kernel, w, h, binds, push, mode=0):
    passes.append(dict(k=kernel, gx=cd(w, 8), gy=cd(h, 8), binds=binds, push=[x & 0xffffffff for x in push], mode=mode))
def BOX_RESTORE(mode=2):
    P(K('boxcopy'), OVW_, OVH_, [('I', SAVE_OV), ('I', GAME_PREV)], [0, 0, OVX, OVY, OVW_, OVH_], mode=mode)
    P(K('boxcopy'), MNW_, MNH_, [('I', SAVE_MN), ('I', GAME_PREV)], [0, 0, MNX, MNY, MNW_, MNH_], mode=mode)
def BOX_SAVE(mode=2):
    P(K('boxcopy'), OVW_, OVH_, [('I', GAME_CUR), ('I', SAVE_OV)], [OVX, OVY, 0, 0, OVW_, OVH_], mode=mode)
    P(K('boxcopy'), MNW_, MNH_, [('I', GAME_CUR), ('I', SAVE_MN)], [MNX, MNY, 0, 0, MNW_, MNH_], mode=mode)
BOX_RESTORE()                       # first of all: the 'previous' one is made clean again
taps = (min(8, max(1, cd(cd(W, WW), 2))), min(8, max(1, cd(cd(H, WH), 2))))
assert taps == {'1440': (3, 3), '1080': (2, 2)}.get(OUTR, (4, 4)), taps   # the 'down' kernel was compiled with 4,4 (down33: 3,3 for 2560x1440)
for f, src in enumerate((GAME_PREV, GAME_CUR)):
    P(K(DOWN), WW, WH, [('S', src), ('I', work[f])], [WW, WH])
for bi in range(nblk - 1, -1, -1):
    B = blk[bi]
    if B['scale'] == 1: continue
    finest = bi == nblk - 1
    ratio = B['scale'] if finest else B['scale'] // blk[bi + 1]['scale']
    for f in range(2):
        P(K('pool'), B['w'], B['h'], [('S', work[f] if finest else blk[bi + 1]['pooled'][f]), ('I', B['pooled'][f])], [B['w'], B['h'], ratio])
for bi, B in enumerate(blk):
    prev = blk[bi - 1] if bi else None
    pv = [B['pooled'][0], B['pooled'][1]]
    pflow = prev['flow'] if prev else pv[0]; pmask = prev['mask'] if prev else pv[0]
    ratio = prev['scale'] / B['scale'] if prev else 1.0
    P(K('prep'), B['w'], B['h'], [('S', pv[0]), ('S', pv[1]), ('S', pflow), ('S', pmask), ('I', B['feat'][0])],
      [B['w'], B['h'], 1 if bi == 0 else 0, f32(0.5), f32(ratio), B['radius']])
    fr = 0
    for L in B['layers']:
        small = B['w'] * B['h'] < 4096
        lds = 0   # PS5: the variant with LDS + barrier (8 waves) hangs the GPU; without LDS the math is the same
        lz = 1 if not small else (4 if L['og'] % 4 == 0 else 2 if L['og'] % 2 == 0 else 1)
        name = 'conv_%d_%d_%d_%d_%d_%d' % (L['ig'], L['og'], L['leaky'], L['og'] // lz, lds, lz)
        P(K(name, lz), B['w'], B['h'], [('I', B['feat'][fr]), ('I', B['feat'][1 - fr]), ('B', -10)], [B['w'], B['h'], L['wbase'], L['bbase']])
        fr = 1 - fr
    P(K('update'), B['w'], B['h'], [('I', B['feat'][fr]), ('S', pflow), ('S', pmask), ('I', B['flow']), ('I', B['mask'])],
      [B['w'], B['h'], 1 if bi == 0 else 0, f32(ratio)])
last = blk[-1]
# PS5: the original final (with the Catmull-Rom filter, 13 extra reads per pixel) hangs the GPU;
# version C (same flow, mask and gate, bilinear warp) runs. Push: only the dwords used (0..6).
P(K('final_C'), W, H, [('S', GAME_PREV), ('S', GAME_CUR), ('S', last['flow']), ('S', last['mask']), ('I', RASC), ('S', work[0])],
  [W, H, f32(WW), f32(WH), f32(float(last['scale'])), f32(0.5), 0])
# sharpness of the generated frame (RCAS, sharp 0.7 -> scale 2^-0.7)
P(K(RCAS), W, H, [('I', RASC), ('I', OUT)], [f32(2.0 ** -0.7)])
# FPS counter (Menoli): in the generated and in the real frame (after final, which reads the real one without the text)
OVW, OVH = 9 * 28 + 28 - 7, 2 * 49 + 28 - 14
MNW, MNH = 44 * 32 + 64, 16 * 64 + 64
# counter and menu: in the generated frame; again on the previous one (which was cleaned at the start); saves the clean part of the current one and draws on it
P(K('overlay'), OVW, OVH, [('I', GAME_GEN)], [0, 0, 0], mode=2)
P(K('menu'), MNW, MNH, [('I', GAME_GEN), ('B', -11)], [], mode=2)
P(K('overlay'), OVW, OVH, [('I', GAME_PREV)], [0, 0, 0], mode=2)
P(K('menu'), MNW, MNH, [('I', GAME_PREV), ('B', -11)], [], mode=2)
BOX_SAVE()
P(K('overlay'), OVW, OVH, [('I', GAME_CUR)], [0, 0, 0], mode=2)
P(K('menu'), MNW, MNH, [('I', GAME_CUR), ('B', -11)], [], mode=2)
# "game only" list (frame gen off): saves the clean part, counter + menu on the real frame (mode 4)
BOX_SAVE(4)
P(K('overlay'), OVW, OVH, [('I', GAME_CUR)], [0, 0, 0], mode=4)
P(K('menu'), MNW, MNH, [('I', GAME_CUR), ('B', -11)], [], mode=4)
# snapshot mode (1): copies of the inputs in 1080p; live mode (2): copy of the generated frame to the previous buffer
P(K('capture'), 960, 540, [('I', GAME_PREV)], ['SNAP0LO', 'SNAP0HI'] and [0, 0], mode=1)
P(K('capture'), 960, 540, [('I', GAME_CUR)], [0, 0], mode=1)
for p in passes:
    k = kernels[p['k']]
    # RADV only inlines the push constant dwords the shader uses (mask, in order)
    assert k['user'] == 3 + len(p['push']), (k['name'], k['user'], len(p['push']))

# ---- layout of the GPU memory (offsets from the start of the allocation)
code = bytearray(); koff = []; hipatch = []
for k in kernels:
    while len(code) % 256: code += b'\0'
    koff.append(len(code))
    # positions (in dwords) of 's_movk_i32 sN, 0x8000': high part of the descriptor pointer
    dis = open(os.path.join(HERE, k['name'] + '.txt')).read().split('disasm:', 1)[1]; idx = 0
    _n0 = 1 + sum(len(_m.group(1).split()) for _m in (re.search(r';\s*([0-9a-f]{8}(?:\s+[0-9a-f]{8})*)\s*$', _l) for _l in dis.split('s_endpgm')[0].splitlines()[:-1]) if _m)
    COM_REP = _n0 * 4 != len(k['code'])
    for line in dis.splitlines():
        m = re.search(r';\s*([0-9a-f]{8}(?:\s+[0-9a-f]{8})*)\s*$', line)
        if not m:
            rp = re.search(r'\(then repeated (\d+) times\)', line)
            if rp and COM_REP: idx += lastw * int(rp.group(1))
            continue
        lastw = len(m.group(1).split())
        if re.search(r's_movk_i32 s\d+, 0x8000\b', line):
            assert (int(m.group(1).split()[0], 16) & 0xff80ffff) == 0xb0008000
            hipatch.append(len(code) // 4 + idx)
        idx += len(m.group(1).split())
        if 's_endpgm' in line: break
    assert idx * 4 == len(k['code']), (k['name'], idx * 4, len(k['code']))
    code += k['code']
L = dict(CODE=0, TABLES=0x40000, MARK=0x60000, STREAM=0x70000, UI=0xC0000, WEIGHTS=0x100000)
L['IMAGES'] = cd(L['WEIGHTS'] + len(weights), 0x200000) * 0x200000
img_total = sum(cd(im['size'], 0x10000) * 0x10000 for im in images)
L['TOTAL'] = cd(L['IMAGES'] + img_total, 0x200000) * 0x200000
assert len(code) <= L['TABLES'] - L['CODE']

with (open(os.devnull, 'w') if OUT1440 else open(os.path.join(HERE, 'pipe.h'), 'w', newline='\n')) as f:
    f.write('/* generated by mkpipe.py - do not edit */\n#pragma once\n#include <stdint.h>\n')
    for k, v in L.items(): f.write('#define MP_OFF_%s %#xULL\n' % (k, v))
    f.write('#define MP_NKERNELS %d\n#define MP_NIMAGES %d\n#define MP_NPASSES %d\n' % (len(kernels), len(images), len(passes)))
    f.write('#define MP_GAME_PREV (-1)\n#define MP_GAME_CUR (-2)\n#define MP_WEIGHTS_BIND (-10)\n#define MP_WEIGHTS_BYTES %d\n' % len(weights))
    f.write('#define MP_OVERLAY_K %d\n#define MP_RCAS_K %d\n#define MP_UI_BIND (-11)\n' % (kidx[('overlay', 1)], kidx[(RCAS, 1)]))
    f.write('#define MP_IMG_SNAP0 %d\n#define MP_IMG_SNAP1 %d\n#define MP_IMG_OUT %d\n' % (SNAP[0], SNAP[1], OUT))
    f.write('struct mp_kernel { uint32_t off, rsrc1, rsrc2, nz, user; };\n')
    f.write('static const struct mp_kernel MP_KERNELS[] = {\n' + ''.join('  {%#x, %#x, %#x, %d, %d}, /* %s */\n' % (koff[i], k['rsrc1'], k['rsrc2'], k['nz'], k['user'], k['name']) for i, k in enumerate(kernels)) + '};\n')
    f.write('struct mp_image { uint32_t off, w, h, layers, fmt, bpp; };\n')
    f.write('static const struct mp_image MP_IMAGES[] = {\n' + ''.join('  {%#x, %d, %d, %d, %d, %d},\n' % (im['off'], im['w'], im['h'], im['layers'], im['fmt'], im['size'] // (im['w'] * im['h'] * im['layers'])) for im in images) + '};\n')
    f.write('struct mp_pass { uint8_t k, mode, nbind, npush; uint16_t gx, gy; char type[8]; int16_t img[8]; uint32_t push[9]; };\n')
    rows = []
    for p in passes:
        t = ''.join(x[0] for x in p['binds']); im = [x[1] for x in p['binds']] + [0] * (8 - len(p['binds']))
        pu = p['push'] + [0] * (9 - len(p['push']))
        rows.append('  {%d, %d, %d, %d, %d, %d, "%s", {%s}, {%s}}, /* %s */' % (p['k'], p['mode'], len(p['binds']), len(p['push']), p['gx'], p['gy'], t,
                    ','.join(map(str, im)), ','.join('%#x' % x for x in pu), kernels[p['k']]['name']))
    f.write('static const struct mp_pass MP_PASSES[] = {\n' + '\n'.join(rows) + '\n};\n')
    f.write('static const uint32_t MP_HIPATCH[%d] = {%s};\n' % (len(hipatch), ','.join(map(str, hipatch))))
    f.write('static const unsigned char MP_CODE[%d] = {%s};\n' % (len(code), ','.join(str(x) for x in code)))
print('kernels', len(kernels), 'code', len(code), 'images', len(images), 'passes', len(passes), 'weights', len(weights))
print('layout', {k: hex(v) for k, v in L.items()}, '-> %.1f MiB' % (L['TOTAL'] / 2 ** 20))
