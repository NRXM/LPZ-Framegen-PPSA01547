"""LPZ Framegen - mklsfg: builds, on the PC, the LSFG sequence (Lossless Scaling, performance mode, 1 generated
frame) to run inside the game, in the same order and with the same bindings as lsfg-vk (lsfg_chain.cpp,
lsfg_mipmaps/alpha/beta/gamma/delta/generate.cpp). Generates lsfg_pipe.h (for the injector).

The shaders come from the player's own Lossless.dll (extract.py -> spv/, compile.sh -> out/).
History: LSFG keeps 3 frames (frame_count % 3); we generate a pass list for each of them (variant h).
"""
import struct, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from binds import local_size
from spvinfo import info as spv_info

HERE = os.path.dirname(os.path.abspath(__file__))
# output = the game's screen buffers: 3840x2160, or 2560x1440 with LPZ_OUT=1440 (1440p swapchain; only MihawkGen + Guard and
# the capture mode). The 1440p pipes use the shaders compiled for that output (source/shaders/compile1440.sh).
OUTR = os.environ.get('LPZ_OUT', '')   # (1080p) '1440', '1080' or '' (4K)
OUT1440 = OUTR in ('1440', '1080')     # output smaller than 4K (the name comes from 1440p)
W, H = {'1440': (2560, 1440), '1080': (1920, 1080)}.get(OUTR, (3840, 2160))   # the game's screen buffers
O = lambda x: x * W // 3840                        # distance in 4K pixels converted to this output
FLOW_SCALE = float(os.environ.get('LSFG_FLOW', '0.5'))
QUALITY = os.environ.get('LSFG_QUALITY', '0') == '1'   # quality mode (PC default): 4 channels instead of 2
C = 4 if QUALITY else 2
NAME = os.environ.get('LSFG_NAME', 'LP')
CAPTURE = os.environ.get('LSFG_CAP', '0') == '1'
NONE = os.environ.get('LSFG_NONE', '0') == '1'
# (RC20) the FSR 3.1 path (LSFG_F3, f3_pipe.py, fsr3) is out of LPZ: FSR and the optical flow did not help
MIHAWKG = os.environ.get('LSFG_MIHAWK', '0') == '1'  # MihawkGen + Guard (MihawkGen generates instead of Lossless)
GUARD = os.environ.get('LSFG_GUARD', '0') == '1' or MIHAWKG    # Lossless + Guard (checks and only corrects the made-up pixel)
HYB = os.environ.get('LSFG_HYB', '0') == '1' or GUARD        # hybrid: Lossless + edges redone with the game's vectors
EX = os.environ.get('LSFG_EX', '0') == '1'
WARP = EX and os.environ.get('LSFG_WARP', '0') == '1'
STICK = EX and os.environ.get('LSFG_STICK', '0') == '1'   # (26n) Low latency: camera turn of the predicted frame from the stick
BENCH = os.environ.get('LSFG_BENCH', '0') == '1'   # (05/12) GHOST BENCH: instead of the CW pipe; only shows the real frame and captures N and N+1
CWARP = EX and os.environ.get('LSFG_CWARP', '0') == '1'   # CAMERA WARP alone (30 FPS): only the real frame, turned by the stick   # WARP: real frame turned by the stick (3rd buffer) + predicted one in the game's buffer          # EXTRAPOLATION (low latency): the predicted frame, half a frame AFTER the current one, only from the current one
VG = os.environ.get('LSFG_VG', '0') == '1'          # frame gen with the game's vectors (fg/vg), without LSFG      # capture only (bench of the frame gen with the game's vectors), without LSFG   # capture section (diagnostics) at the end of generate
# shader ids: quality = performance - 23 (lsfg-vk)
SID = (lambda s: s - 23 if QUALITY and s >= 280 else s)
cd = lambda a, b: -(-a // b)

# ---- kernels
MIHAWK = os.path.join(HERE, '..', 'mihawk')
EXTRA = {'overlay': (3, [3]), 'menu': (0, [3, 7]), 'ovmenu': (0, [3, 7, 7]), 'boxcopy': (6, [3, 3]), 'raw32': (2, [3, 3]), 'rawmv': (2, [2, 3]), 'rawdp': (2, [2, 3]), 'down4k': (0, [3, 3]), 'rawcol': (2, [2, 3]), 'rawmvf': (2, [2, 3]), 'rawdpf': (2, [2, 3]), 'vg_clear': (2, [7, 7, 7]), 'vg_ext': (2, [2, 2, 2, 2, 7]), 'vg_splat1': (2, [2, 2, 7, 7]), 'vg_splat2': (2, [2, 2, 7, 7, 7]), 'vg_fill_fg': (2, [2, 7, 7, 7]), 'vg_fill_32': (2, [2, 7, 7, 7]), 'vg_fill_16': (2, [2, 7, 7, 7]), 'vg_fill_8': (2, [2, 7, 7, 7]), 'vg_fill_4': (2, [2, 7, 7, 7]), 'vg_fill_2': (2, [2, 7, 7, 7]), 'vg_fill_1': (2, [2, 7, 7, 7]), 'vg_compose': (2, [0, 2, 2, 2, 2, 2, 2, 7, 7, 3]), 'vg_hybrid': (2, [0, 2, 2, 2, 2, 2, 2, 7, 7, 3]), 'vg_guard': (2, [0, 2, 2, 2, 2, 2, 2, 7, 7, 3, 7]), 'vg_blur': (2, [2, 2, 7, 7, 3, 2]), 'vg_maska': (2, [0, 2, 2, 2, 7, 7]), 'vg_maskb': (2, [7]), 'vg_maskc': (2, [7]), 'vg_pers': (2, [0, 2, 2, 2, 2, 2, 2, 7, 3]), 'vg_savedp': (2, [2, 3]), 'vg_ex_splat1': (2, [2, 2, 7, 7]), 'vg_ex_splat2': (2, [2, 2, 7, 7, 7]), 'vg_ex_dmax': (2, [2, 7, 7]), 'vg_ex_cam': (2, [2, 2, 7]), 'vg_ew_real': (2, [0, 2, 2, 2, 7, 7, 3]), 'vg_ew_splat1': (2, [2, 2, 7, 7, 7]), 'vg_ew_splat2': (2, [2, 2, 7, 7, 7, 7]), 'vg_ew_compose': (2, [0, 2, 2, 2, 2, 7, 7, 7, 7, 3, 7]), 'vg_cw_splat1': (2, [2, 2, 7, 7, 7]), 'vg_cw_splat2': (2, [2, 2, 7, 7, 7, 7]), 'vg_cw_compose': (2, [0, 2, 2, 2, 2, 7, 7, 7, 7, 3, 7, 3, 7, 3, 3]), 'vg_cw_hist': (2, [2, 2, 7, 7, 3, 3, 2]), 'vg_cw_bwarp': (2, [2, 7, 7, 7, 7]), 'vg_cw_mem3': (2, [2, 2, 7, 7, 3, 3, 3, 3]), 'vg_cw_edge': (2, [2, 7, 7, 7]), 'vg_ex_compose': (2, [0, 2, 2, 2, 2, 7, 7, 7, 7, 3]), 'vg_es_splat1': (2, [2, 2, 7, 7, 7]), 'vg_es_splat2': (2, [2, 2, 7, 7, 7, 7]), 'vg_es_compose': (2, [0, 2, 2, 2, 2, 7, 7, 7, 7, 3, 7, 7, 7]), 'vg_es_bg': (2, [0, 2, 2, 2, 7, 7, 7, 7, 7, 7]), 'vg_es_bgcp': (2, [7, 7, 7, 7]), 'vg_es_cam': (2, [2, 2, 7, 7, 7]), 'reccol': (2, [2, 3]), 'down2k': (0, [3, 3]), 'rawmvh': (2, [2, 3]), 'rawdph': (2, [2, 3]), 'rawmvc': (2, [2, 3]), 'vg_sync_rl4': (2, [0, 2, 2, 2, 7, 3]), 'vg_sync_rlm': (2, [2, 7, 3]), 'vg_sync_rl8': (2, [2, 2, 7, 3, 3]), 'vg_sync_rmn': (2, [2, 7, 3]), 'vg_sync_l16': (2, [2, 7, 3]), 'vg_sync_lwa': (2, [0, 2, 2, 2, 7, 7, 3]), 'vg_sync_lwb': (2, [2, 7, 3]), 'vg_sync_lap': (2, [0, 2, 2, 2, 7, 7, 3, 2]), 'rawdpc': (2, [2, 3]), 'camring': (2, [7, 7, 7]), 'ringcap': (2, [2, 2, 3, 7, 7]), 'vg_sync_gate': (2, [7]), 'vg_sync_mid': (2, [2, 2, 7, 3]), 'vg_sync_compose': (2, [0, 2, 2, 2, 2, 2, 2, 7, 7, 7, 3, 2, 2, 2]), 'vg_sync_dsel': (2, [2, 7, 7, 3]), 'vg_sync_shp': (2, [2, 7, 7]), 'vg_sync_shr': (2, [0, 2, 2, 2, 7, 7, 7]), 'vg_sync_shc': (2, [2, 7, 2, 7, 3]), 'vg_sync_rsv': (2, [0, 2, 2, 2, 2, 7, 3, 2, 7]), 'vg_sync_gath': (2, [0, 2, 2, 2, 2, 2, 7, 7, 3, 2, 2]), 'vg_sync_dec': (2, [0, 2, 2, 2, 2, 7, 7, 3]), 'vg_sync_decb': (2, [2, 7, 3]), 'vg_sync_hudm': (2, [0, 2, 2, 2, 2, 7, 7, 3]), 'vg_sync_pan': (2, [0, 2, 2, 7, 7]), 'vg_sync_mmap': (2, [0, 2, 2, 7, 7, 7]), 'vg_sync_mmc': (2, [0, 2, 2, 7, 7]), 'vg_sync_hudd': (2, [2, 7, 3]), 'vg_sync_lum2': (2, [0, 2, 2, 7, 3]), 'vg_sync_lumr': (2, [0, 2, 2, 7, 3]), 'vg_sync_crack': (2, [2, 7, 7, 7, 7]), 'vg_sync_lum': (2, [0, 2, 2, 7, 3]), 'vg_sync_savedh': (2, [2, 3]), 'vg_sync_splat1': (2, [2, 2, 7, 7, 7]), 'vg_sync_splat2': (2, [2, 2, 7, 7, 7, 7]), 'vg_sync_fill_fg': (2, [2, 7, 7, 7, 7]), 'vg_sync_fill_32': (2, [2, 7, 7, 7, 7]), 'vg_sync_fill_16': (2, [2, 7, 7, 7, 7]), 'vg_sync_fill_8': (2, [2, 7, 7, 7, 7]), 'vg_sync_fill_4': (2, [2, 7, 7, 7, 7]), 'vg_sync_fill_2': (2, [2, 7, 7, 7, 7]), 'vg_sync_fill_1': (2, [2, 7, 7, 7, 7])}           # LPZ kernels (counter, menu): push dwords, types
VGDIR = os.path.join(HERE, '..', 'vg', 'out')
# kernels whose code depends on the output size: 1440p versions (same bindings and push)
S1440 = {k: k + '_' + (OUTR or '1440') for k in ('vg_maska', 'vg_maskb', 'vg_maskc', 'vg_guard', 'vg_blur', 'ovmenu', 'down4k')}
for _k, _v in S1440.items(): EXTRA[_v] = EXTRA[_k]
OK = (lambda k: S1440.get(k, k)) if OUT1440 else (lambda k: k)   # K() changes the names (for those of MihawkGen mkpipe.py already chooses)
assert not OUT1440 or GUARD or os.environ.get('LSFG_NONE', '0') == '1', 'LPZ_OUT=1440/1080: modes with Guard (MihawkGen or Lossless) or capture only'   # (06/12) Lossless + Guard too
MH_NZ = {}                                   # MihawkGen kernels: group size in z (conv)
XPUSH = {}                                   # pass -> fixed push (up to 8 dwords) of the MihawkGen kernels
def kpath(sid, ext):
    if isinstance(sid, str) and sid.startswith('vg_'): return os.path.join(VGDIR, '%s.%s' % (sid, ext))
    return os.path.join(MIHAWK, '%s.%s' % (sid, ext)) if sid in EXTRA else os.path.join(HERE, 'out', '%d.%s' % (sid, ext))
from cache2bin import extract as cache_code
PSBC = os.environ.get('LSFG_PSBC', '0') == '1'      # Lossless shaders compiled by psbc (the compiler of the web page / of the console)
PSBCDIR = os.path.expanduser(os.environ.get('LSFG_PSBC_DIR', '~/lpzb/sb2'))
def kernel_info_psbc(sid):
    code = open(os.path.join(PSBCDIR, '%d.bin' % sid), 'rb').read()
    r1, r2, lds = map(int, open(os.path.join(PSBCDIR, '%d.meta' % sid)).read().split())
    assert (r2 >> 1) & 31 == 3 and not (r2 & 1), (sid, hex(r2))     # user SGPRs: 0, 0, table; no scratch
    ws = struct.unpack('<%dI' % (len(code) // 4), code)
    return dict(sid=sid, code=code, rsrc1=r1, rsrc2=r2, ls=local_size(os.path.join(HERE, 'spv', '%d.spv' % sid)), npush=0, llvm=False,
                scratch=0, psbc=1, hisent=0x1234, movk=sum(1 for x in ws if (x & 0xff80ffff) == 0xb0001234))
def kernel_info(sid):
    if PSBC and isinstance(sid, int): return kernel_info_psbc(sid)
    d = open(kpath(sid, 'cache'), 'rb').read()
    txt = open(kpath(sid, 'txt')).read()
    llvm = 'Shader disassembly is not supported' not in txt         # RADV with LLVM: disassembly with the bytes
    if llvm:
        code = open(kpath(sid, 'bin'), 'rb').read(); i = d.find(code[:32]); assert i > 0, sid
    else:                                                            # adapted RADV (without LLVM): code taken from the cache
        code, i = cache_code(kpath(sid, 'cache'))
    base = i - 1320
    w = lambda o: struct.unpack_from('<I', d, o + base)[0]
    dis = txt.split('disasm:', 1)[1]
    assert 'scratch_load' not in dis and 'scratch_store' not in dis, '%s uses scratch flat' % sid
    r1, r2 = w(0xcc), w(0xd0)
    scratch = w(200) if r2 & 1 else 0                                # scratch bytes per wave (spill per buffer)
    assert (r2 >> 10) & 1 == 0, sid                                  # without TG_SIZE
    assert not (r2 & 1) or (scratch and scratch % 1024 == 0), (sid, scratch)
    npush = EXTRA[sid][0] if sid in EXTRA else 0
    if str(sid).startswith('vg_'): assert 4 <= (r2 >> 1) & 31 <= 3 + npush, (sid, (r2 >> 1) & 31)   # vg: EW always used (1st push)
    else: assert (r2 >> 1) & 31 == 3 + npush, (sid, (r2 >> 1) & 31)  # user SGPRs: 0, 0, table, push
    ls = (8, 8, MH_NZ.get(sid, 1)) if sid in EXTRA else local_size(os.path.join(HERE, 'spv', '%d.spv' % sid))
    return dict(sid=sid, code=code, rsrc1=r1, rsrc2=r2, ls=ls, npush=npush, llvm=llvm, scratch=scratch,
                movk=len(re.findall(r's_movk_i32 imm:-32768', dis)))
kernels = []; kidx = {}
def K(sid):
    if (MIHAWKG or EX) and isinstance(sid, int): return 0      # MihawkGen + Guard / XRS: nothing of Lossless (its files are not even needed)
    sid = SID(sid) if isinstance(sid, int) else OK(sid)
    if sid not in kidx:
        kidx[sid] = len(kernels); kernels.append(kernel_info(sid))
    return kidx[sid]

# ---- images (tiled SW_64KB_R_X: any width will do; size in blocks of 64 KiB)
FMT_RGBA8, FMT_R8, FMT_RGBA16F, FMT_R32F = 56, 1, 71, 22
BPP = {FMT_RGBA8: 4, FMT_R8: 1, FMT_RGBA16F: 8, FMT_R32F: 4, 5: 1, 28: 4, 20: 4, 14: 2, 29: 4}   # + R8_UINT, RG16_SINT, R32_UINT, RG8, RG16F (FSR 3)
BLK = {1: (256, 256), 2: (256, 128), 4: (128, 128), 8: (128, 64)}
images = []
def IMG(w, h, fmt=FMT_RGBA8, lin=False):
    w, h = max(1, w), max(1, h)
    bw, bh = BLK[BPP[fmt]]
    if lin: assert (w * BPP[fmt]) % 256 == 0; size = cd(w * h * BPP[fmt], 0x10000) * 0x10000   # linear (to read on the PC)
    else: size = cd(w, bw) * cd(h, bh) * 0x10000
    off = sum(im['size'] for im in images)
    images.append(dict(off=off, w=w, h=h, fmt=fmt, size=size, sw=0 if lin else 27)); return len(images) - 1
GAME_PREV, GAME_CUR, GAME_GEN = -1, -2, -3
NULL = IMG(1, 1)                       # 1x1 black image (in place of missing inputs)
OVX, OVY, OVW_, OVH_ = 48, 48, 273, 112                       # box of the counter
MNX, MNY, MNW_, MNH_ = (W - 1472) // 2, (H - 1088) // 2, 1472, 1088   # box of the menu
if GUARD or EX: MNX, MNY, MNW_, MNH_ = O(2570), O(340), O(1200), O(1464)   # nice menu: right corner (same as ovmenu.comp and menu_draw.h; 1440p: 2/3)
SAVE_OV, SAVE_MN = IMG(OVW_, OVH_), IMG(MNW_, MNH_)            # clean pixels below them
# constants (uniform buffer, 48 bytes each): index -> (timestamp, first_iter, first_iter_s)
CONSTS = [(0.0, 0, 0), (0.5, 0, 0), (0.5, 1, 0), (0.5, 0, 1)]
def CB(ts=0.0, fi=0, fis=0): return ('U', -100 - CONSTS.index((ts, fi, fis)))
# samplers: 0 = black border, 1 = white border, 2 = edge (clamp to edge)
SAMP, SAMP_WHITE, SAMP_EDGE = ('P', 0), ('P', 1), ('P', 2)
T = lambda img: ('T', img)
S = lambda img: ('I', img)

# ---- resources of the chain (lsfg_chain.cpp)
flow_w, flow_h = max(1, int(W * FLOW_SCALE)), max(1, int(H * FLOW_SCALE))
MIPS = 7
mip = [IMG(flow_w >> i, flow_h >> i, FMT_R8) for i in range(MIPS)]
half = lambda e: ((e[0] + 1) >> 1, (e[1] + 1) >> 1)
alpha = []
for i in range(MIPS):
    e1 = half((flow_w >> i, flow_h >> i)); e2 = half(e1)
    a = dict(input=mip[i], e1=e1, e2=e2, temp1=[IMG(*e1) for _ in range(C // 2)], temp2=[IMG(*e1) for _ in range(C // 2)],
             temp3=[IMG(*e2) for _ in range(C)], out=[[IMG(*e2) for _ in range(C)] for _ in range(3)])
    alpha.append(a)
be = alpha[0]['e2']
beta = dict(e=be, temp1=[IMG(*be), IMG(*be)], temp2=[IMG(*be), IMG(*be)],
            out=[IMG(be[0] >> i, be[1] >> i, FMT_R8) for i in range(6)])
gamma, delta = [], []
for i in range(MIPS):
    level = MIPS - 1 - i
    e = alpha[level]['e2']
    gamma.append(dict(level=level, e=e, temp1=[IMG(*e) for _ in range(max(3, C))], temp2=[IMG(*e) for _ in range(C)], out=IMG(e[0], e[1], FMT_RGBA16F)))
    if i >= 4:
        delta.append(dict(level=level, e=e, temp1=[IMG(*e) for _ in range(max(3, C))], temp2=[IMG(*e) for _ in range(C)],
                          out1=IMG(e[0], e[1], FMT_RGBA16F), out2=IMG(e[0], e[1], FMT_RGBA16F)))

# ---- passes. mode: 2 = always (live); 5 + h = only in history variant h; 4 = "game only" list
passes = []
def P(sid, gx, gy, binds, mode=2):
    if (MIHAWKG or EX) and isinstance(sid, int): return   # passes of Lossless
    passes.append(dict(k=K(sid), gx=gx, gy=gy, binds=binds, mode=mode))
g = lambda n, s: (n + (1 << s) - 1) >> s

# DispatchShared: mipmaps (input = the game's current frame)
P(255, g(flow_w, 6), g(flow_h, 6), [CB(), SAMP, T(GAME_CUR)] + [S(m) for m in mip])
# alpha: stage by stage, all levels
for st in range(4):
    for a in alpha:
        if st == 0: P(290, g(a['e1'][0], 3), g(a['e1'][1], 3), [SAMP, T(a['input'])] + [S(x) for x in a['temp1']])
        elif st == 1: P(291, g(a['e1'][0], 3), g(a['e1'][1], 3), [SAMP] + [T(x) for x in a['temp1']] + [S(x) for x in a['temp2']])
        elif st == 2: P(292, g(a['e2'][0], 3), g(a['e2'][1], 3), [SAMP] + [T(x) for x in a['temp2']] + [S(x) for x in a['temp3']])
        else:
            for h in range(3):
                P(293, g(a['e2'][0], 3), g(a['e2'][1], 3), [SAMP] + [T(x) for x in a['temp3']] + [S(x) for x in a['out'][h]], 5 + h)
# beta
ins = alpha[0]['out']
bx, by = g(be[0], 3), g(be[1], 3)
for h in range(3):
    P(298, bx, by, [SAMP_WHITE] + [T(x) for x in ins[(h + 1) % 3]] + [T(x) for x in ins[(h + 2) % 3]] + [T(x) for x in ins[h]] +
      [S(x) for x in beta['temp1']], 5 + h)
P(299, bx, by, [SAMP] + [T(x) for x in beta['temp1']] + [S(x) for x in beta['temp2']])
P(300, bx, by, [SAMP] + [T(x) for x in beta['temp2']] + [S(x) for x in beta['temp1']])
P(301, bx, by, [SAMP] + [T(x) for x in beta['temp1']] + [S(x) for x in beta['temp2']])
P(302, g(be[0], 5), g(be[1], 5), [CB(0.5), SAMP] + [T(x) for x in beta['temp2']] + [S(x) for x in beta['out']])

# DispatchGeneration (1 generated frame: slot 0, timestamp 0.5)
TS = 0.5
for i, G in enumerate(gamma):
    lv = G['level']; ins = alpha[lv]['out']; flow = beta['out'][min(lv, 5)]
    prev = gamma[i - 1]['out'] if i else NULL
    gx, gy = g(G['e'][0], 3), g(G['e'][1], 3)
    cb = CB(TS, 1 if i == 0 else 0, 0)
    for h in range(3):
        P(280, gx, gy, [cb, SAMP_WHITE, SAMP_EDGE] + [T(x) for x in ins[(h + 2) % 3]] + [T(x) for x in ins[h]] + [T(prev)] +
          [S(x) for x in G['temp1'][:3]], 5 + h)
    P(282, gx, gy, [SAMP] + [T(x) for x in G['temp1'][:3]] + [S(x) for x in G['temp2']])
    P(283, gx, gy, [SAMP] + [T(x) for x in G['temp2']] + [S(x) for x in G['temp1'][:C]])
    P(284, gx, gy, [SAMP] + [T(x) for x in G['temp1'][:C]] + [S(x) for x in G['temp2']])
    P(285, gx, gy, [cb, SAMP, SAMP_EDGE] + [T(x) for x in G['temp2']] + [T(prev), T(flow), S(G['out'])])
    if i < 4: continue
    di = i - 4; D = delta[di]
    flow = beta['out'][lv]
    pg = gamma[i - 1]['out'] if di else NULL
    p1 = delta[di - 1]['out1'] if di else NULL
    p2 = delta[di - 1]['out2'] if di else NULL
    cbd = CB(TS, 0, 1 if di == 0 else 0)
    for h in range(3):
        P(280, gx, gy, [cbd, SAMP_WHITE, SAMP_EDGE] + [T(x) for x in ins[(h + 2) % 3]] + [T(x) for x in ins[h]] + [T(pg)] +
          [S(x) for x in D['temp1'][:3]], 5 + h)
    P(286, gx, gy, [SAMP] + [T(x) for x in D['temp1'][:3]] + [S(x) for x in D['temp2']])
    P(287, gx, gy, [SAMP] + [T(x) for x in D['temp2']] + [S(x) for x in D['temp1'][:C]])
    P(288, gx, gy, [SAMP] + [T(x) for x in D['temp1'][:C]] + [S(x) for x in D['temp2']])
    P(289, gx, gy, [cbd, SAMP, SAMP_EDGE] + [T(x) for x in D['temp2']] + [T(pg), T(flow), S(D['out1'])])
    for h in range(3):
        P(281, gx, gy, [cbd, SAMP_WHITE, SAMP_EDGE] + [T(x) for x in ins[(h + 2) % 3]] + [T(x) for x in ins[h]] + [T(pg), T(p1)] + [S(x) for x in D['temp2'][:C // 2]], 5 + h)
    P(294, gx, gy, [SAMP] + [T(x) for x in D['temp2'][:C // 2]] + [S(x) for x in D['temp1'][:C // 2]])
    P(295, gx, gy, [SAMP] + [T(x) for x in D['temp1'][:C // 2]] + [S(x) for x in D['temp2'][:C // 2]])
    P(296, gx, gy, [SAMP] + [T(x) for x in D['temp2'][:C // 2]] + [S(x) for x in D['temp1'][:C // 2]])
    P(297, gx, gy, [cbd, SAMP, SAMP_EDGE] + [T(x) for x in D['temp1'][:C // 2]] + [T(p2), S(D['out2'])])
# the 'previous' one (real frame that already went to the screen with counter/menu) is made clean again only for generate
PB = lambda sx, sy, dx, dy, w, h, src, dst, mode=2: passes.append(dict(k=K('boxcopy'), gx=cd(w, 8), gy=cd(h, 8), binds=[S(src), S(dst)], mode=mode, push=[sx, sy, dx, dy, w, h]))
PB(0, 0, OVX, OVY, OVW_, OVH_, SAVE_OV, GAME_PREV); PB(0, 0, MNX, MNY, MNW_, MNH_, SAVE_MN, GAME_PREV)
# generate: previous, current, motion, details -> 3rd screen buffer
P(256, g(W, 4), g(H, 4), [CB(TS), SAMP, SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(gamma[-1]['out']), T(delta[-1]['out1']), T(delta[-1]['out2']), S(GAME_GEN)])
CAPW, CAPH = 1600, 1000
CAPX, CAPY = (W - CAPW) // 2, (H - CAPH) // 2
CAP = []
if CAPTURE:   # crop of the center, full resolution: previous (clean), current (clean) and generated (no counter)
    CAP = [IMG(CAPW, CAPH, lin=True) for _ in range(3)]
    for src, dst in zip((GAME_PREV, GAME_CUR, GAME_GEN), CAP):   # whole frames, 4K -> 1600x900
        passes.append(dict(k=K('down4k'), gx=cd(1600, 8), gy=cd(900, 8), binds=[S(src), S(dst)], mode=2, cap=1))
    # the game's own textures (found at run time by the injector): -20 motion vectors, -21 depth; raw bits
    for ref, kern in ((-20, 'rawmv'), (-21, 'rawdp')):   # read by the texture unit, with the game's own descriptor (compression)
        CAP.append(IMG(CAPW, CAPH, lin=True))
        passes.append(dict(k=K(kern), gx=cd(CAPW, 8), gy=cd(CAPH, 8), binds=[T(ref), S(CAP[-1])], mode=2, push=[2560, 1440], cap=1))

if NONE:   # without LSFG: the 3rd buffer gets a copy of the current frame; capture of the game's buffers in full resolution
    passes.clear(); del images[3:]; CAP = []
    PB(0, 0, OVX, OVY, OVW_, OVH_, SAVE_OV, GAME_PREV); PB(0, 0, MNX, MNY, MNW_, MNH_, SAVE_MN, GAME_PREV)
    PB(0, 0, 0, 0, W, H, GAME_CUR, GAME_GEN)
    EW, EH = {'1440': (2560, 1440), '1080': (1920, 1080)}.get(OUTR, (2304, 1296))    # the game's vector/depth buffers (res 60%; 1440p: up to the factory 2560x1440)
    CAP = [IMG(1600, 1000, lin=True), IMG(1600, 1000, lin=True), IMG(EW, EH, lin=True), IMG(EW, EH, lin=True), IMG(EW, EH, lin=True)]
    PREVD = IMG(EW, EH, lin=True)                         # depth of the previous frame (copied every frame)
    for src, dst in zip((GAME_PREV, GAME_CUR), CAP):
        passes.append(dict(k=K('down4k'), gx=cd(1600, 8), gy=cd(900, 8), binds=[S(src), S(dst)], mode=2, cap=1))
    passes.append(dict(k=K('rawmvf'), gx=cd(EW, 8), gy=cd(EH, 8), binds=[T(-20), S(CAP[2])], mode=2, push=[EW, EH], cap=1))
    passes.append(dict(k=K('rawdpf'), gx=cd(EW, 8), gy=cd(EH, 8), binds=[T(-21), S(CAP[3])], mode=2, push=[EW, EH], cap=1))
    PB(0, 0, 0, 0, EW, EH, PREVD, CAP[4]); passes[-1]['cap'] = 1
    passes.append(dict(k=K('rawdpf'), gx=cd(EW, 8), gy=cd(EH, 8), binds=[T(-21), S(PREVD)], mode=2, push=[EW, EH]))
    CAPW, CAPH = 1600, 1000
if VG:     # frame gen with the game's vectors and depth (-20, -21: the game's own descriptors)
    passes.clear(); del images[3:]; CAP = []
    MW, MH = 2624, 1452                                    # largest game texture expected (res 67%)
    KEY, IDXA, IDXB = IMG(MW, MH, FMT_R32F, lin=True), IMG(MW, MH, FMT_R32F, lin=True), IMG(MW, MH, FMT_R32F, lin=True)
    EXTB = IMG(64, 1, FMT_R32F, lin=True)
    PREVD = IMG(MW, MH, FMT_R32F)                         # depth of the previous frame
    EWH = [0xEEEE0001, 0xEEEE0002]                          # replaced at run time by the size of the game's texture
    Bf = lambda i: ('B', i)
    def V(name, binds, w=MW, h=MH):
        passes.append(dict(k=K(name), gx=cd(w, 8), gy=cd(h, 8), binds=binds, mode=2, push=list(EWH)))
    PB(0, 0, OVX, OVY, OVW_, OVH_, SAVE_OV, GAME_PREV); PB(0, 0, MNX, MNY, MNW_, MNH_, SAVE_MN, GAME_PREV)
    V('vg_clear', [Bf(KEY), Bf(IDXA), Bf(EXTB)])
    V('vg_ext', [T(-20), T(-21), T(PREVD), T(-26), Bf(EXTB)])   # -26: the other depth candidate
    V('vg_splat1', [T(-20), T(-21), Bf(KEY), Bf(EXTB)])
    V('vg_splat2', [T(-20), T(-21), Bf(KEY), Bf(IDXA), Bf(EXTB)])
    a, b = IDXA, IDXB
    V('vg_fill_fg', [T(-21), Bf(a), Bf(b), Bf(EXTB)]); a, b = b, a       # small holes inside the silhouette (hair)
    for st in (32, 16, 8, 4, 2, 1):
        V('vg_fill_%d' % st, [T(-21), Bf(a), Bf(b), Bf(EXTB)]); a, b = b, a
    PB(0, 0, 0, 0, W, H, GAME_CUR, GAME_GEN); passes[-1]['mode'] = 8      # stage 1 (test): the generated frame is a copy of the current one
    V('vg_compose', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(-20), T(-21), T(PREVD), T(-22), Bf(a), Bf(EXTB), S(GAME_GEN)], W, H)
    passes[-1]['mode'] = 9                                                  # stage 2: the real composition
    CAP = []                                                                # capture (diagnostics), 960x540
    for ref in (GAME_PREV, GAME_CUR, GAME_GEN, -22, -23, -24, -25):                                       # candidates for the scene without HUD (4K textures of the game)
        CAP.append(IMG(960, 540, lin=True))
        passes.append(dict(k=K('rawcol'), gx=cd(960, 8), gy=cd(540, 8), binds=[T(ref), S(CAP[-1])], mode=2, push=[3840, 2160], cap=1))
    CAPW, CAPH = 1600, 1000
    VG_TAIL = lambda: V('vg_savedp', [T(-21), S(PREVD)])
WINIT = None
if MIHAWKG:   # MihawkGen (optical flow neural network, fg/mihawk/mkpipe.py) generates the frame instead of Lossless
    import runpy
    mp = runpy.run_path(os.path.join(MIHAWK, 'mkpipe.py'))
    passes.clear(); del images[3:]; CAP = []; kernels.clear(); kidx.clear()   # without any Lossless kernel
    wts = bytes(mp['weights'])
    WIMG = len(images); images.append(dict(off=sum(im['size'] for im in images), w=len(wts) // 4, h=1, fmt=FMT_R32F, size=cd(len(wts), 0x10000) * 0x10000, sw=0))
    WINIT = (WIMG, wts)
    imap = {}
    def MI(i):                                            # MihawkGen image -> ours (linear, with layers)
        if i < 0: return i
        if i not in imap:
            im = mp['images'][i]
            imap[i] = len(images)
            images.append(dict(off=sum(x['size'] for x in images), w=im['w'], h=im['h'], fmt=im['fmt'] | (im['layers'] << 16) if im['layers'] > 1 else im['fmt'],
                               size=cd(im['size'], 0x10000) * 0x10000, sw=0))
        return imap[i]
    PB(0, 0, OVX, OVY, OVW_, OVH_, SAVE_OV, GAME_PREV); PB(0, 0, MNX, MNY, MNW_, MNH_, SAVE_MN, GAME_PREV)   # clean previous frame
    for q in mp['passes']:
        if q['mode'] != 0: continue                       # only the core (counter/menu/capture are ours)
        mk = mp['kernels'][q['k']]; name = mk['name']
        EXTRA.setdefault(name, (len(q['push']), None)); MH_NZ[name] = mk['nz']
        assert EXTRA[name][0] == len(q['push']) <= 8, name
        binds = [('B', WIMG) if (t == 'B' and i == -10) else (t, MI(i)) for t, i in q['binds']]
        XPUSH[len(passes)] = list(q['push'])
        if name.startswith('rcas'): XPUSH[len(passes)] = [struct.unpack('<I', struct.pack('<f', 2.0 ** -0.35))[0]]   # more sharpness: the generated frame came out ~10% softer than the real one (recording)
        passes.append(dict(k=K(name), gx=q['gx'], gy=q['gy'], binds=binds, mode=2, cap=2))
FSRBLOBS = []
if HYB:    # after Lossless's generate: only the depth edges are redone with the game's vectors
    MW, MH = 2304, 1296                                    # res 60% (the injector checks the size of the game's texture)
    # 1440p swapchain: the factory scene (2/3) is 2560x1440 (boot3 keeps the scale at 2/3 or less); the mask grid
    # in 8x8 blocks follows it (vg/common.glsl MTW/MTH and its planes, up to 1000000 floats)
    MTW, MTH, MSKH = 288, 162, 832
    if OUTR == '1440': MW, MH, MTW, MTH, MSKH = 2560, 1440, 320, 180, 977   # (1080p: the scene goes up to 1920x1080, fits in the 4K grid)
    EXTB = IMG(64, 1, FMT_R32F, lin=True)
    PREVD = IMG(MW, MH, FMT_R32F)
    EWH = [0xEEEE0001, 0xEEEE0002]
    Bf = lambda i: ('B', i)
    def V(name, binds, w=MW, h=MH):
        passes.append(dict(k=K(name), gx=cd(w, 8), gy=cd(h, 8), binds=binds, mode=2, push=list(EWH)))
    if False:     # (vg_pers out of the pipe: replacing the background by the vector broke the shadows) MIHAWKGEN + CHARACTER (30/11): the pure generator + a single pass on the character; no projection, no Guard
        DUM = IMG(MW, 8, FMT_R32F, lin=True)               # vg_clear only zeroes the measurements (its first 8 lines)
        V('vg_clear', [Bf(DUM), Bf(DUM), Bf(EXTB)], 8, 1)
        V('vg_ext', [T(-20), T(-21), T(PREVD), T(-26), Bf(EXTB)])   # -26: the other depth candidate
        V('vg_pers', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(-20), T(-21), T(PREVD), T(-22), Bf(EXTB), S(GAME_GEN)], W, H)
    else:
        # NO PROJECTION (30/11): Guard finds the origin of the pixel by itself; vg_splat1/2 and the 7 vg_fill go
        DUM = IMG(MW, 8, FMT_R32F, lin=True)               # vg_clear only zeroes the measurements (its first 8 lines)
        V('vg_clear', [Bf(DUM), Bf(DUM), Bf(EXTB)], 8, 1)
        V('vg_ext', [T(-20), T(-21), T(PREVD), T(-26), Bf(EXTB)])   # -26: the other depth candidate
        b = IMG(1024, MSKH, FMT_R32F, lin=True)            # mask in 8x8 blocks (288x162): summary, horizontal, vertical
        V('vg_maska', [SAMP_EDGE, T(-20), T(-21), T(-22), Bf(EXTB), Bf(b)], MTW, MTH)
        V('vg_maskb', [Bf(b)], MTW, MTH)
        V('vg_maskc', [Bf(b)], MTW, MTH)
        V('vg_guard', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(-20), T(-21), T(PREVD), T(-22), Bf(b), Bf(EXTB), S(GAME_GEN), ('B', -11)], W, H)   # -11: menu buffer (keys in word 12)
        V('vg_blur', [T(-20), T(-22), Bf(EXTB), ('B', -11), S(GAME_GEN), T(-21)], W, H)   # motion blur in the generated frame (turned on by bits 8-9 of word 12)
    VG_TAIL = lambda: V('vg_savedp', [T(-21), S(PREVD)])
    # recording (diagnostics), 640x360 each, own memory (whatever stayed in the reused space would be overwritten in the next
    # frame, before the copy): previous, current and generated whole (reduced 6x) + generated in full resolution on the car
    CAP = []
    REC = ((GAME_PREV, 0, 0, 6, 0), (GAME_CUR, 0, 0, 6, 0), (GAME_GEN, 0, 0, 6, 0), (GAME_GEN, 1600, 1300, 1, 0))
    if MIHAWKG: REC = ((GAME_GEN, 0, 0, 6, 0), (GAME_GEN, 0, 1440, 2, 0), (GAME_CUR, 0, 1440, 2, 0), (GAME_PREV, 0, 1440, 2, 0))   # 4 captures, as published (memory: the pipe has to stay at 94 MB)   # + center of the screen in full resolution (the character)
    if MIHAWKG: REC += ((-21, 0, 0, 4, 2), (-20, 0, 0, 4, 1))   # (30/11) without the projection there was memory left: depth and vectors in MihawkGen too
    if not MIHAWKG: REC += ((-21, 0, 0, 4, 2), (-20, 0, 0, 4, 1))       # the game's depth and vectors (only in Lossless + Guard: memory)
    # (30/11) same captures in both modes with Guard: whole generated frame + crop of the BOTTOM/CENTER of the screen (the subtitle), reduced 2x:
    # generated, current, previous and the HUD layer (alpha in red) + vectors
    REC = ((GAME_GEN, 0, 0, 6, 0), (GAME_GEN, 1600, 500, 1, 0), (GAME_CUR, 1600, 500, 1, 0), (GAME_GEN, 1280, 1440, 2, 0), (-22, 1280, 1440, 2, 3), (-21, 0, 0, 4, 2))   # center (character) in full resolution + bottom/center (subtitle)
    # 1440p: the same 6 captures (640x360 each): whole frame / 4, crop of the center, bottom/center / 2, the HUD layer and the
    # depth / 4. The whole HUD layer / 4 from the corner (thegl0w 64df9e6): in native it is 2560x1440 and covers the
    # frame (shows whether the injector took the right layer or a scene texture of the same size); with a 4K screen it shows the 2560x1440 corner
    if OUTR == '1080': REC = ((GAME_GEN, 0, 0, 3, 0), (GAME_GEN, 640, 360, 1, 0), (GAME_CUR, 640, 360, 1, 0), (GAME_GEN, 320, 540, 2, 0), (-22, 0, 0, 3, 3), (-21, 0, 0, 3, 2))
    elif OUT1440: REC = ((GAME_GEN, 0, 0, 4, 0), (GAME_GEN, 960, 333, 1, 0), (GAME_CUR, 960, 333, 1, 0), (GAME_GEN, 640, 720, 2, 0), (-22, 0, 0, 4, 3), (-21, 0, 0, 4, 2))
    for ref, x0, y0, st, md in REC:
        CAP.append(IMG(640, 360, lin=True))
        passes.append(dict(k=K('reccol'), gx=cd(640, 8), gy=cd(360, 8), binds=[T(ref), S(CAP[-1])], mode=2, push=[x0 | (y0 << 16) | (md << 28) | (1 << 31), st], cap=1))
if EX:     # EXTRAPOLATION (low latency mode, bench bench/extrap): only the current frame + the game's vectors/depth.
    # The injector turns ex_order on: the REAL one goes to the screen first, and this frame (half a frame later) with the next refresh.
    passes.clear(); del images[3:]; CAP = []; kernels.clear(); kidx.clear()   # nothing of Lossless
    MW, MH = 2624, 1452                                    # largest game texture expected (res 67%)
    KEY, IDXA, IDXB = IMG(MW, MH, FMT_R32F, lin=True), IMG(MW, MH, FMT_R32F, lin=True), IMG(MW, MH, FMT_R32F, lin=True)
    EXTB = IMG(64, 1, FMT_R32F, lin=True)
    PREVD = -26 if (CWARP or STICK) else IMG(MW, MH, FMT_R32F)       # (27f: STICK too, makes room for the background layer) (vg_ext reads it; the extrapolation does not use the previous frame) (warp10: not even allocated in CW, 15 MB)
    EWH = [0xEEEE0001, 0xEEEE0002]                          # replaced at run time by the size of the game's texture
    Bf = lambda i: ('B', i)
    def V(name, binds, w=MW, h=MH):
        passes.append(dict(k=K(name), gx=cd(w, 8), gy=cd(h, 8), binds=binds, mode=2, push=list(EWH)))
    n_cheap = len(passes)   # (28e/28i) cheap reserve: everything from here to the blur goes (no clear/ext/camera either: N's list keeps only the copy)
    V('vg_clear', [Bf(KEY), Bf(IDXA), Bf(EXTB)])
    V('vg_ext', [T(-20), T(-21), T(PREVD), T(-26), Bf(EXTB)])   # drawn area (dynamic resolution) and still scene
    CJR = IMG(4096, 1, FMT_R32F, lin=True) if STICK else None   # (27c) MEASUREMENT: ring of the game camera
    V('vg_es_cam' if STICK else 'vg_ex_cam', [T(-20), T(-21), Bf(EXTB)] + ([('B', -11), Bf(CJR)] if STICK else []), 8, 8)   # (26q) STICK: + snapshot of the stick (EXT 50/51)            # WARP (calibration): camera turn in the frame (background/sky)
    BGL = []
    if STICK:   # (27f) background layer (half resolution, exact game camera): old (color, depth) and new (color, depth)
        BGL = [IMG(1344, 726, FMT_R32F, lin=True) for _ in range(4)]
        V('vg_es_bg', [SAMP_EDGE, T(GAME_CUR), T(-21), T(-22), Bf(EXTB), ('B', -11), Bf(BGL[0]), Bf(BGL[1]), Bf(BGL[2]), Bf(BGL[3])], 1312, 726)
        V('vg_es_bgcp', [Bf(BGL[2]), Bf(BGL[3]), Bf(BGL[0]), Bf(BGL[1])], 1312, 726)
    UW = [('B', -11)] if (WARP or CWARP or STICK) else []                # WARP: menu buffer (stick, strength)
    if WARP: V('vg_ew_real', [SAMP_EDGE, T(GAME_CUR), T(-22), T(-21), Bf(EXTB), ('B', -11), S(GAME_GEN)], W, H)   # turned real frame -> 3rd buffer
    V('vg_cw_splat1' if CWARP else 'vg_ew_splat1' if WARP else 'vg_es_splat1' if STICK else 'vg_ex_splat1', [T(-20), T(-21), Bf(KEY), Bf(EXTB)] + UW)     # each pixel moves half a vector FORWARD
    V('vg_cw_splat2' if CWARP else 'vg_ew_splat2' if WARP else 'vg_es_splat2' if STICK else 'vg_ex_splat2', [T(-20), T(-21), Bf(KEY), Bf(IDXA), Bf(EXTB)] + UW)
    a, b = IDXA, IDXB
    V('vg_fill_fg', [T(-21), Bf(a), Bf(b), Bf(EXTB)]); a, b = b, a       # small holes inside the silhouette (hair)
    for st in (32, 16, 8, 4, 2, 1):                                         # the rest: the background that shows up behind
        V('vg_fill_%d' % st, [T(-21), Bf(a), Bf(b), Bf(EXTB)]); a, b = b, a
    if CWARP: V('vg_cw_bwarp', [T(-21), Bf(KEY), Bf(a), Bf(EXTB), ('B', -11)])   # (warp20) nucleo 1: reverse warp (rebuilds KEY/IDX; nucleo 0 leaves them alone)
    V('vg_ex_dmax', [T(-21), Bf(b), Bf(EXTB)])                             # (b is free after the fill)
    if CWARP:  # CAMERA WARP: the turned real frame goes to the 3rd buffer; a copy in the game's buffer (both flips show the same)
        RING = IMG(768, 1728, lin=True) if os.environ.get('LSFG_RING', '0') == '1' else None   # (03/12) AUTOMATION: ring of 8 frames real|output, 480x270
        RP = lambda src, md: passes.append(dict(k=K('ringcap'), gx=1 if md == 2 else cd(384, 8), gy=1 if md == 2 else cd(216, 8), binds=[T(src), T(-21), S(RING), Bf(EXTB), ('B', -11)], mode=2, push=[(md << 28) | (1 << 31), 10]))
        if RING is not None: RP(GAME_CUR, 0)                                 # the real frame, before the warp
        BH, BHT = IMG(1152, 648, lin=True), IMG(1152, 648, lin=True)           # (03/12) background memory (half resolution) + the new one
        V('vg_cw_hist', [T(GAME_CUR), T(-21), Bf(b), Bf(EXTB), S(BH), S(BHT), T(-20)], 1152, 648)
        PB(0, 0, 0, 0, 1152, 648, BHT, BH)
        # (warp20) MEMORY 3 (instead of the panorama): color + f (distance) of each piece, 1280 wide = the screen + guard band
        MC, MCT, MF, MFT = [IMG(1280, 648, lin=True) for _ in range(4)]
        V('vg_cw_mem3', [T(GAME_CUR), T(-21), Bf(b), Bf(EXTB), S(MC), S(MCT), S(MF), S(MFT)], 1280, 648)
        PB(0, 0, 0, 0, 1280, 648, MCT, MC); PB(0, 0, 0, 0, 1280, 648, MFT, MF)
        EDG = IMG(640, 328, FMT_R32F, lin=True)                                # (03/12) elastic background: distance to the character
        V('vg_cw_edge', [T(-21), Bf(EDG), Bf(EXTB), ('B', -11)], 640, 328)
        V('vg_cw_compose', [SAMP_EDGE, T(GAME_CUR), T(-20), T(-21), T(-22), Bf(KEY), Bf(a), Bf(b), Bf(EXTB), S(GAME_GEN), ('B', -11), S(BH), Bf(EDG), S(MC), S(MF)], W, H)
        PB(0, 0, 0, 0, W, H, GAME_GEN, GAME_CUR)
        if RING is not None: RP(GAME_GEN, 1); RP(GAME_GEN, 2)               # the output; end of the frame (counter)
    elif WARP:   # predicted: reads the 3rd buffer (turned real frame), writes to the game's OWN buffer (old order: 3rd buffer, then the game's)
        V('vg_ew_compose', [SAMP_EDGE, T(GAME_GEN), T(-20), T(-21), T(-22), Bf(KEY), Bf(a), Bf(b), Bf(EXTB), S(GAME_CUR), ('B', -11)], W, H)
    else: V('vg_es_compose' if STICK else 'vg_ex_compose', [SAMP_EDGE, T(GAME_CUR), T(-20), T(-21), T(-22), Bf(KEY), Bf(a), Bf(b), Bf(EXTB), S(GAME_GEN)] + UW + ([Bf(BGL[2]), Bf(BGL[3])] if STICK else []), W, H)
    if not CWARP: V('vg_blur', [T(-20), T(-22), Bf(EXTB), ('B', -11), S(GAME_CUR if WARP else GAME_GEN), T(-21)], W, H)   # motion blur in the predicted frame
    if STICK and os.environ.get('LSFG_SYNC_CHEAP', '0') == '1':   # (28e) XRS SYNC with a CHEAP RESERVE: no extrapolation in N's list
        del passes[n_cheap:]                                            # (the game's N+1 starts earlier); the reserve = real frame N repeated
        HUDM, HUDD = IMG(240, 135), IMG(240, 135)   # (30e) allocated here: the reserve reads the HUDD of the previous middle
        if os.environ.get('LSFG_SYNC_RSV', '1') == '1': V('vg_sync_rsv', [SAMP_EDGE, T(GAME_CUR), T(-20), T(-21), T(-22), Bf(EXTB), S(GAME_GEN), T(HUDD), ('B', -11)], (W + 1) // 2, (H + 1) // 2)   # (28x) reserve that moves (half a step along the vectors)
        else: PB(0, 0, 0, 0, W, H, GAME_CUR, GAME_GEN)
    PDH = IMG(1152, 656, FMT_R32F) if STICK else None              # (28m) depth of the frame in half resolution (the N of the next middle)
    SYNCCAP = STICK and os.environ.get('LSFG_SYNCCAP', '0') == '1'
    if SYNCCAP:   # (28n) XRS SYNC BENCH with real data: everything the middle of N..N+1 used, BEFORE savedh (PDH is still N)
        EWH = [0xEEEE0001, 0xEEEE0002]
        def ALIAS(host, w, h, fmt=FMT_RGBA8):   # (28n2) memory: reuses the background layer (dead with the cheap reserve), no extra size
            assert w * h * BPP[fmt] <= images[host]['size']
            images.append(dict(off=images[host]['off'], w=w, h=h, fmt=fmt, size=0, sw=0)); return len(images) - 1
        CROP = os.environ.get('LSFG_CAPCROP', '0') == '1'   # (30p) HALO: crop in full resolution around the character (center, head/torso)
        if CROP:   # color 768x768 of the 4K image from (1536,700); vectors/depth of N+1 512x512 in the game resolution from (896,372) (~same area)
            CW_, CH_, CX, CY, GX, GY, GS = 768, 768, 1286, 600, 746, 334, 512   # (30q) head closer to the center
            for ref in (GAME_PREV, GAME_CUR, -4):
                CAP.append(ALIAS(BGL[3], CW_, CH_) if ref == -4 else IMG(CW_, CH_, lin=True))
                passes.append(dict(k=K('reccol'), gx=cd(CW_, 8), gy=cd(CH_, 8), binds=[T(ref), S(CAP[-1])], mode=2, push=[CX | (CY << 16) | (1 << 31), 1], cap=1))
            CAP.append(ALIAS(BGL[0], GS, GS)); passes.append(dict(k=K('rawmvc'), gx=cd(GS, 8), gy=cd(GS, 8), binds=[T(-20), S(CAP[-1])], mode=2, push=[GX | (1 << 31), GY], cap=1))
            CAP.append(ALIAS(BGL[1], GS, GS)); passes.append(dict(k=K('rawdpc'), gx=cd(GS, 8), gy=cd(GS, 8), binds=[T(-21), S(CAP[-1])], mode=2, push=[GX | (1 << 31), GY], cap=1))
            CAP.append(ALIAS(BGL[2], 1152, 656, FMT_R32F)); PB(0, 0, 0, 0, 1152, 656, PDH, CAP[-1]); passes[-1]['cap'] = 1
            CAP.append(IMG(CW_, CH_, lin=True)); passes.append(dict(k=K('reccol'), gx=cd(CW_, 8), gy=cd(CH_, 8), binds=[T(-22), S(CAP[-1])], mode=2, push=[CX | (CY << 16) | (3 << 28) | (1 << 31), 1], cap=1))
        else:
          CW_, CH_ = 1280, 720                                                     # color: 4K reduced 3x (one pixel in 3)
          for ref in (GAME_PREV, GAME_CUR, -4):                                    # N, N+1, the generated middle
            CAP.append(ALIAS(BGL[3], CW_, CH_) if ref == -4 else IMG(CW_, CH_, lin=True))
            passes.append(dict(k=K('reccol'), gx=cd(CW_, 8), gy=cd(CH_, 8), binds=[T(ref), S(CAP[-1])], mode=2, push=[(1 << 31), 3], cap=1))
          CAP.append(ALIAS(BGL[0], 1152, 656)); passes.append(dict(k=K('rawmvh'), gx=cd(1152, 8), gy=cd(656, 8), binds=[T(-20), S(CAP[-1])], mode=2, push=list(EWH), cap=1))
          CAP.append(ALIAS(BGL[1], 1152, 656)); passes.append(dict(k=K('rawdph'), gx=cd(1152, 8), gy=cd(656, 8), binds=[T(-21), S(CAP[-1])], mode=2, push=list(EWH), cap=1))
          CAP.append(ALIAS(BGL[2], 1152, 656, FMT_R32F)); PB(0, 0, 0, 0, 1152, 656, PDH, CAP[-1]); passes[-1]['cap'] = 1
          CAP.append(IMG(CW_, CH_, lin=True)); passes.append(dict(k=K('reccol'), gx=cd(CW_, 8), gy=cd(CH_, 8), binds=[T(-22), S(CAP[-1])], mode=2, push=[(3 << 28) | (1 << 31), 3], cap=1))   # (28y) the game's HUD layer (alpha in R), so that the bench sees the real icons
    LUMS2 = IMG(240, 135) if STICK else None                        # (28o) wide glow, coarser (light standing still on the screen)
    LUMS = LUMS2                                                    # (28p) the choice uses the same 240x135 (the 480x270 one went)                         # (28n) wide glow of N (r) and N+1 (g) for the choice
    if STICK: V('vg_sync_savedh', [T(-21), S(PDH)], 1152, 656)    # normal list: runs every frame, even with the middle skipped
    ZX, ZY = int(os.environ.get('LSFG_ZX', '1600')), int(os.environ.get('LSFG_ZY', '1150'))
    REC = () if SYNCCAP else ((GAME_GEN, 0, 0, 6, 0), (GAME_GEN, ZX, ZY, 1, 0), (GAME_CUR, ZX, ZY, 1, 0), (-22, 1280, 1440, 2, 3), (-21, 0, 0, 4, 2), (-20, 0, 0, 4, 1))   # (26x) zoom at bottom center (car/character)
    for ref, x0, y0, st, md in REC:                                         # recording (diagnostics), same as the modes with Guard
        CAP.append(IMG(640, 360, lin=True))
        passes.append(dict(k=K('reccol'), gx=cd(640, 8), gy=cd(360, 8), binds=[T(ref), S(CAP[-1])], mode=2, push=[x0 | (y0 << 16) | (md << 28) | (1 << 31), st], cap=1))
    if STICK:   # (28a) XRS SYNC: own list (mode 10), goes into N+1's list after the flip of the real frame; -4 = N's generated frame (the other buffer)
        V('vg_sync_gate', [('B', -11)], 8, 8); passes[-1]['mode'] = 10
        # (28b) interpolation N..N+1 (T = 0.5) with N+1's vectors; reuses the work areas (N+1's list redoes everything afterwards)
        n0 = len(passes); sa, sb = IDXA, IDXB
        LEAN = os.environ.get('LSFG_SYNC_LEAN', '0') == '1'
        V('vg_clear', [Bf(KEY), Bf(IDXA), Bf(EXTB)], *((8, 8) if LEAN else ()))   # (30g) LEAN: only zeroes the EXT measurements (nobody reads KEY/IDXA; shr rewrites the whole KEY)
        V('vg_ext', [T(-20), T(-21), T(PREVD), T(-26), Bf(EXTB)])
        LEAN = os.environ.get('LSFG_SYNC_LEAN', '0') == '1'   # (30b) only mode 4: without splat/crack/lumr/dsel/fill/compose (~0.5 ms; gath reads nothing of them)
        V('vg_sync_shp', [T(-20), Bf(EXTB), ('B', -11)], 8, 8)   # (28u) Shutter: what is followed and the strength for the frame (1 group)
        if not LEAN:
            V('vg_sync_splat1', [T(-20), T(-21), Bf(KEY), Bf(EXTB), ('B', -11)])
            V('vg_sync_splat2', [T(-20), T(-21), Bf(KEY), Bf(IDXA), Bf(EXTB), ('B', -11)])
            V('vg_sync_crack', [T(-21), Bf(sa), Bf(sb), Bf(EXTB), ('B', -11)]); sa, sb = sb, sa   # (28n) gap of the splat
            V('vg_sync_lumr', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), ('B', -11), S(LUMS2)], 240 * 8, 135 * 8)   # (28t) 1 group per texel (was lum2: ~1.0 ms)   # (28o)
            DSEL = IMG(2304, 1312, FMT_R8)   # (28t) index of the nearest neighbor (thickening ready for compose)
            V('vg_sync_dsel', [T(-21), Bf(EXTB), ('B', -11), S(DSEL)])
            V('vg_sync_fill_fg', [T(-21), Bf(sa), Bf(sb), Bf(EXTB), ('B', -11)]); sa, sb = sb, sa
            for st in (32, 16, 8, 4, 2, 1):
                V('vg_sync_fill_%d' % st, [T(-21), Bf(sa), Bf(sb), Bf(EXTB), ('B', -11)]); sa, sb = sb, sa
            V('vg_sync_compose', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(-20), T(-21), T(-22), T(PDH), Bf(sa), Bf(EXTB), ('B', -11), S(-4), T(LUMS), T(LUMS2), T(DSEL)], 3840, 2160)
        if os.environ.get('LSFG_SYNC_ICON', '1') == '1': EXTRA['vg_sync_hudm'] = (2, [0, 2, 2, 2, 2, 7, 7, 3]); V('vg_sync_hudm', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(-20), T(-22), Bf(EXTB), ('B', -11), S(HUDM)], 240 * 8, 135 * 8)
        else: EXTRA['vg_sync_hudm'] = (2, [2, 7, 3]); V('vg_sync_hudm', [T(-22), ('B', -11), S(HUDM)], 240 * 8, 135 * 8)   # (30k) + HUD that moves with the world
        V('vg_sync_hudd', [T(HUDM), ('B', -11), S(HUDD)], 240, 135)
        MMER = IMG(256, 2, FMT_R32F, lin=True)   # (30v) 289 errors of the minimap's coarse search
        V('vg_sync_mmc', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), Bf(MMER), ('B', -11)], 17 * 8, 17 * 8)   # (30v) coarse search in 17x17 groups (was 0.40 ms in a single group)
        V('vg_sync_mmap', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), Bf(EXTB), ('B', -11), Bf(MMER)], 8, 8)
        if os.environ.get('LSFG_SYNC_PAN', '1') == '1': V('vg_sync_pan', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), Bf(EXTB), ('B', -11)], 8, 8)   # (30k) big map and menus at 60 (1 group, EXT 28..31, only with a still scene)   # (30c) minimap at 60: turn + offset (1 group, EXT 24..27)
        DEC, DECB = IMG(960, 540), IMG(960, 540)
        V('vg_sync_dec', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(-20), T(-21), Bf(EXTB), ('B', -11), S(DEC)], 960, 540)   # (30o) wbg/w0 per 4x4 block
        V('vg_sync_decb', [T(DEC), ('B', -11), S(DECB)], 960, 540)   # (30o) decisao lisa (gaussiana 1 texel)
        V('vg_sync_gath', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(-20), T(-21), T(-22), Bf(EXTB), ('B', -11), S(-4), T(HUDD), T(DECB)], 1920, 1080)   # (28x) mode 4: simple middle by search (live A/B)
        if os.environ.get('LSFG_SYNC_LUZ', '1') == '1':   # (30s) item 34 "flickering shadow": where the light can be followed, the middle only darkens down to the light of the real frames
            AL = lambda h: images.append(dict(images[h], size=0)) or len(images) - 1   # same place and format, 0 extra bytes
            RL4, RLM = AL(DECB), AL(DEC)   # (30s) 4x4 light in 3 x 10 bits in DEC/DECB (dead after gath): the 1st 30s (104 MiB) did not allocate
            RL8, L16 = IMG(480, 270, FMT_RGBA16F), IMG(240, 135, FMT_RGBA16F)
            LWM, LWP = IMG(240, 135), IMG(240, 135)
            V('vg_sync_rl4', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(-4), ('B', -11), S(RL4)], 960, 540)
            V('vg_sync_rlm', [T(RL4), ('B', -11), S(RLM)], 960, 540)
            images.append(dict(images[DEC], w=480, h=270, size=0)); RMN = len(images) - 1   # (30t) full shadow around: lives in DEC (RLM dies at rl8)
            V('vg_sync_rl8', [T(RLM), T(RL4), ('B', -11), S(RL8), S(L16)], 480, 270)   # (30u) + o L16
            V('vg_sync_rmn', [T(RL8), ('B', -11), S(RMN)], 480, 270)
            V('vg_sync_lwa', [SAMP_EDGE, T(L16), T(-20), T(-21), Bf(EXTB), ('B', -11), S(LWM)], 240, 135)
            V('vg_sync_lwb', [T(LWM), ('B', -11), S(LWP)], 240, 135)
            V('vg_sync_lap', [SAMP_EDGE, T(LWP), T(RL8), T(-22), Bf(EXTB), ('B', -11), S(-4), T(RMN)], 960, 540)   # (30u) 4x4 block per thread
        if os.environ.get('LSFG_SYNC_SHUT', '1') == '1': V('vg_sync_shr', [SAMP_EDGE, T(GAME_CUR), T(-20), T(-22), Bf(EXTB), ('B', -11), Bf(KEY)], 1920, 1080)   # (28v) Shutter in the real frame: trail in half resolution in the KEY area (dead after compose)
        if os.environ.get('LSFG_SYNC_SHUT', '1') == '1': V('vg_sync_shc', [T(GAME_CUR), Bf(KEY), T(-22), ('B', -11), S(GAME_CUR)], 3840, 2160)   # (30u) LSFG_SYNC_SHUT=0: out (shutter 0 always; ~0.25 ms of threads that only exited)   # (28v) and joins in N+1
        for q in passes[n0:]: q['mode'] = 10
if BENCH:  # (05/12) GHOST BENCH v2 (background memory): 30 FPS (both flips show the real frame). Capture: color of N-1, N and N+1
    # (1920x1080, 2x2 average), vectors of N and depth of N and N-1 in HALF resolution (1 of every 2x2 of the game's texture: 1152x656;
    # vector/screen = 0.6 as in the game). Copies only in the captured frame (the dump takes several frames).
    passes.clear(); del images[3:]; CAP = []; kernels.clear(); kidx.clear()
    MW, MH = 1152, 656                                     # half of the game's texture (2304x1296, sometimes 1312)
    EWH = [0xEEEE0001, 0xEEEE0002]
    C1, C2 = IMG(1920, 1080, lin=True), IMG(1920, 1080, lin=True)                # color of N and N-1 (previous frames)
    V1, D1, D2 = IMG(MW, MH, lin=True), IMG(MW, MH, lin=True), IMG(MW, MH, lin=True)   # vectors of N, depth of N and N-1
    CAP = [IMG(1920, 1080, lin=True), IMG(1920, 1080, lin=True), IMG(1920, 1080, lin=True), IMG(MW, MH, lin=True), IMG(MW, MH, lin=True), IMG(MW, MH, lin=True)]
    PB(0, 0, 0, 0, 1920, 1080, C2, CAP[0]); passes[-1]['cap'] = 1
    PB(0, 0, 0, 0, 1920, 1080, C1, CAP[1]); passes[-1]['cap'] = 1
    passes.append(dict(k=K('down2k'), gx=cd(1920, 8), gy=cd(1080, 8), binds=[S(GAME_CUR), S(CAP[2])], mode=2, cap=1))
    PB(0, 0, 0, 0, MW, MH, V1, CAP[3]); passes[-1]['cap'] = 1
    PB(0, 0, 0, 0, MW, MH, D1, CAP[4]); passes[-1]['cap'] = 1
    PB(0, 0, 0, 0, MW, MH, D2, CAP[5]); passes[-1]['cap'] = 1
    CRING = IMG(64, 1, FMT_R32F, lin=True); CAP.append(IMG(64, 1, FMT_R32F, lin=True))   # (05/12) game camera: ring of 3 frames + now
    passes.append(dict(k=K('camring'), gx=1, gy=1, binds=[('B', -11), Bf(CRING), Bf(CAP[6])], mode=2, push=[2, 0], cap=1))
    passes.append(dict(k=K('camring'), gx=1, gy=1, binds=[('B', -11), Bf(CRING), Bf(CRING)], mode=2, push=[1, 0]))
    PB(0, 0, 0, 0, 1920, 1080, C1, C2)                                            # rotate: N becomes N-1
    PB(0, 0, 0, 0, MW, MH, D1, D2)
    passes.append(dict(k=K('down2k'), gx=cd(1920, 8), gy=cd(1080, 8), binds=[S(GAME_CUR), S(C1)], mode=2))
    passes.append(dict(k=K('rawmvh'), gx=cd(MW, 8), gy=cd(MH, 8), binds=[T(-20), S(V1)], mode=2, push=list(EWH)))
    passes.append(dict(k=K('rawdph'), gx=cd(MW, 8), gy=cd(MH, 8), binds=[T(-21), S(D1)], mode=2, push=list(EWH)))
    PB(0, 0, 0, 0, W, H, GAME_CUR, GAME_GEN)
    CAPW, CAPH = 1920, 1080
# LPZ's FPS counter and menu (in the generated and the real frame; and the "game only" list with frame gen off)
OVW, OVH = 9 * 28 + 28 - 7, 2 * 49 + 28 - 14
MNW, MNH = 44 * 32 + 64, 16 * 64 + 64
UIB = ('B', -11)
OVIMG = IMG(1216, 1464, lin=True) if (GUARD or EX) else None   # image of the menu panel (1200x1464 RGBA8), sent by the injector
def MENU(target, mode=2):   # modes with Guard: nice menu (finished image from the injector); the others: text menu
    if GUARD or EX: P('ovmenu', cd(MNW_, 8), cd(MNH_, 8), [S(target), UIB, ('B', OVIMG)], mode)
    else: P('menu', cd(MNW, 8), cd(MNH, 8), [S(target), UIB], mode)
P('overlay', cd(OVW, 8), cd(OVH, 8), [S(GAME_GEN)])
MENU(GAME_GEN)
P('overlay', cd(OVW, 8), cd(OVH, 8), [S(GAME_PREV)])          # again on the previous one (clean before generate)
MENU(GAME_PREV)
if GUARD: V('vg_blur', [T(-20), T(-22), Bf(EXTB), ('B', -11), S(GAME_CUR), T(-21)], W, H)   # (extrapolation: no - the real frame is already on screen)   # motion blur in the real frame, after it was used for the generation
PB(OVX, OVY, 0, 0, OVW_, OVH_, GAME_CUR, SAVE_OV); PB(MNX, MNY, 0, 0, MNW_, MNH_, GAME_CUR, SAVE_MN)
P('overlay', cd(OVW, 8), cd(OVH, 8), [S(GAME_CUR)])
MENU(GAME_CUR)
PB(OVX, OVY, 0, 0, OVW_, OVH_, GAME_CUR, SAVE_OV, 4); PB(MNX, MNY, 0, 0, MNW_, MNH_, GAME_CUR, SAVE_MN, 4)
P('overlay', cd(OVW, 8), cd(OVH, 8), [S(GAME_CUR)], 4)
MENU(GAME_CUR, 4)

if VG or HYB: VG_TAIL()                                           # after everything: depth of this frame for the next one
# checks the bindings against the types of each shader
TYPE = {'U': 6, 'P': 0, 'T': 2, 'I': 3, 'B': 7, 'S': 1}
for p in passes:
    sid = kernels[p['k']]['sid']
    got = [TYPE[b[0]] for b in p['binds']]
    if sid in EXTRA:
        if EXTRA[sid][1] is not None: assert got == EXTRA[sid][1], (sid, got)
        continue
    want = [{'U': 6, 'P': 0, 'T': 2, 'I': 3}[x[0]] for x in spv_info(os.path.join(HERE, 'spv', '%d.spv' % sid))[0]]
    assert got == want, (sid, got, want)

# ---- layout of the GPU memory
code = bytearray(); koff = []; hipatch = []
for k in kernels:
    while len(code) % 256: code += b'\0'
    koff.append(len(code))
    if not k['llvm']:                         # without a disassembly with bytes: looks for s_movk_i32 sN, 0x8000 in the binary
        ws = struct.unpack('<%dI' % (len(k['code']) // 4), k['code'])
        hits = [j for j, x in enumerate(ws) if (x & 0xff80ffff) == (0xb0000000 | k.get('hisent', 0x8000))]
        assert len(hits) == k['movk'], (k['sid'], hits, k['movk'])
        hipatch += [len(code) // 4 + j for j in hits]
        code += k['code']; continue
    dis = open(kpath(k['sid'], 'txt')).read().split('disasm:', 1)[1]; idx = 0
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
    assert idx * 4 == len(k['code']), (k['sid'], idx * 4, len(k['code']))
    code += k['code']
# (06/12) LSFG_EXTRA=a.pack,b.pack: the 1440p/1080p packs go inside the code of this one (4K), after the real code.
# An old LPZ loads this pack as always (the extra code is not used); the new one finds the sections through 'reserved' in the header.
EXTRA_PACKS = [x for x in os.environ.get('LSFG_EXTRA', '').split(',') if x]
EXTRA_REL = 0
if EXTRA_PACKS:
    assert not OUTR, 'LSFG_EXTRA: only in the 4K pack'
    while len(code) % 4: code += b'\0'
    EXTRA_REL = len(code)
    for x in EXTRA_PACKS:
        xb = open(x, 'rb').read(); assert xb[:8] == b'LPZPACK1' and struct.unpack_from('<I', xb, 12)[0] in (1440, 1080), x
        code += xb
        while len(code) % 4: code += b'\0'
NPASS = len(passes)
TABLE_SZ = 0x400 if QUALITY else 0x300
NVAR = 3                                   # history variants
L = dict(CODE=0)
L['TABLES'] = cd(len(code), 0x10000) * 0x10000
L['MARK'] = L['TABLES'] + cd(2 * NVAR * NPASS * TABLE_SZ, 0x10000) * 0x10000      # (k, h, pass)
L['CONST'] = L['MARK'] + 0x1000
L['STREAM'] = L['MARK'] + 0x10000
L['UI'] = L['STREAM'] + 8 * 0x8000          # lists: (k, h) = 6 + "game only" k = 2
L['IMAGES'] = cd(L['UI'] + 4096 + 98304, 0x200000) * 0x200000
SCR_WAVE = max(k['scratch'] for k in kernels)            # bytes per wave (0 = no shader spills)
SCR_WAVES = 32 * 36 if SCR_WAVE else 0                 # PS5: 36 CUs (like RADV: 32 waves per CU)
L['SCRATCH'] = cd(L['IMAGES'] + sum(im['size'] for im in images), 0x10000) * 0x10000
L['TOTAL'] = cd(L['SCRATCH'] + SCR_WAVES * SCR_WAVE, 0x200000) * 0x200000

consts = b''.join(struct.pack('<IIIIIIfff III', 0, 0, fi, fis, 0, 0, 1.0 / FLOW_SCALE, ts, 0.5, 0, 0, 0) for ts, fi, fis in CONSTS)
assert len(consts) == 48 * len(CONSTS)
if FSRBLOBS:   # FSR 3 constants: blocks of 256 B from +0x800 on (ref -1000 - j; see lp_build_table)
    assert len(consts) <= 0x800
    consts = consts + bytes(0x800 - len(consts)) + b''.join(FSRBLOBS)

N = NAME
with open(os.path.join(HERE, 'lsfg_pipe_%s.h' % N.lower()), 'w', newline='\n') as f:
    f.write('/* generated by mklsfg.py - do not edit (LSFG %s, flow %.2f) */\n#pragma once\n#include <stdint.h>\n' % ('quality' if QUALITY else 'performance', FLOW_SCALE))
    f.write('#include "lsfg_types.h"\n')
    f.write('static const struct lp_kernel %s_KERNELS[] = {\n' % N + ''.join('  {%#x, %#x, %#x, %d, %d, %d, %d, %d, %d}, /* %s */\n' % ((koff[i], k['rsrc1'], k['rsrc2']) + k['ls'] + (k['npush'], k['scratch'], k.get('psbc', 0), k['sid'])) for i, k in enumerate(kernels)) + '};\n')
    f.write('static const struct lp_image %s_IMAGES[] = {\n' % N + ''.join('  {%#x, %#x, %d, %d, %d, %d},\n' % (im['off'], im['size'], im['w'], im['h'], im['fmt'], im['sw']) for im in images) + '};\n')
    rows = []
    for p in passes:
        t = ''.join(b[0] for b in p['binds']); r = [b[1] for b in p['binds']] + [0] * (16 - len(p['binds']))
        assert len(p['binds']) <= 16
        pu = (p.get('push', []) + [0] * 6)[:6]
        rows.append('  {%d, %d, %d, %d, %d, %d, "%s", {%s}, {%s}}, /* %s */' % (p['k'], p['mode'], len(p['binds']), p.get('cap', 0), p['gx'], p['gy'], t, ','.join(map(str, r)), ','.join(map(str, pu)), kernels[p['k']]['sid']))
    f.write('static const struct lp_pass %s_PASSES[] = {\n' % N + '\n'.join(rows) + '\n};\n')
    f.write('static const uint32_t %s_HIPATCH[%d] = {%s};\n' % (N, len(hipatch), ','.join(map(str, hipatch))))
    f.write('static const unsigned char %s_CONSTS[%d] = {%s};\n' % (N, len(consts), ','.join(str(x) for x in consts)))
    f.write('static const unsigned char %s_CODE[%d] = {%s};\n' % (N, len(code), ','.join(str(x) for x in code)))
    if WINIT:
        f.write('static const uint32_t %s_XPUSH[%d] = {%s};\n' % (N, len(passes) * 8, ','.join('%#x' % x for i in range(len(passes)) for x in (XPUSH.get(i, []) + [0] * 8)[:8])))
        f.write('static const unsigned char %s_INIT[%d] = {%s};\n' % (N, len(WINIT[1]), ','.join(str(x) for x in WINIT[1])))
    f.write('static const struct lp_pipe %s = {\n' % N)
    f.write('  %s_KERNELS, %s_IMAGES, %s_PASSES, %s_HIPATCH, %s_CONSTS, %s_CODE,\n' % ((N,) * 6))
    f.write('  %d, %d, %d, %d, %d, %d,\n' % (len(kernels), len(images), NPASS, len(hipatch), len(consts), len(code)))
    f.write('  %#x, %#x, %#x, %#x, %#x, %#x, %#x,\n' % (L['TABLES'], L['MARK'], L['CONST'], L['STREAM'], L['UI'], L['IMAGES'], L['TOTAL']))
    f.write('  %d, %d, %d, %d, %d, %d,\n' % (flow_w, flow_h, NULL, NVAR, TABLE_SZ, int(round(FLOW_SCALE * 100))))
    f.write('  %#x, %d, %d, %d,\n' % (L['SCRATCH'], SCR_WAVES, SCR_WAVE, 1 if QUALITY else 0))
    f.write('  {%s}, %d, %d, %d, %d, %d' % (','.join(str(c) for c in (CAP + [0] * 8)[:8]), CAPW if CAP else 0, CAPH if CAP else 0, CAPX, CAPY, 1 if (VG or NONE or HYB or EX) else 0))
    if WINIT: f.write(',\n  %s_XPUSH, %s_INIT, %d, %d' % (N, N, len(WINIT[1]), WINIT[0]))
    f.write('\n};\n')
if os.environ.get('LSFG_PACK', '0') == '1':   # binary pack of the pipe (the public elf loads it from /data/lpz/lossless.pack)
    assert not WINIT, 'pack: only pipes without initial data (Lossless)'
    def al4(b): return b + b'\0' * (-len(b) % 4)
    head = struct.pack('<8sII', b'LPZPACK1', 2, int(OUTR or 0))   # (06/12) reserved = height of the output (0 = 4K): the pack can have one section per output
    head += struct.pack('<6I', len(kernels), len(images), NPASS, len(hipatch), len(consts), len(code))
    head += struct.pack('<7Q', L['TABLES'], L['MARK'], L['CONST'], L['STREAM'], L['UI'], L['IMAGES'], L['TOTAL'])
    head += struct.pack('<6i', flow_w, flow_h, NULL, NVAR, TABLE_SZ, int(round(FLOW_SCALE * 100)))
    head += struct.pack('<Q4I', L['SCRATCH'], SCR_WAVES, SCR_WAVE, 1 if QUALITY else 0, 0)
    head += struct.pack('<8i', *((CAP + [0] * 8)[:8])) + struct.pack('<6i', CAPW if CAP else 0, CAPH if CAP else 0, CAPX, CAPY, 1 if (VG or NONE or HYB or EX) else 0, 0)
    body = b''.join(struct.pack('<9I', koff[i], k['rsrc1'], k['rsrc2'], k['ls'][0], k['ls'][1], k['ls'][2], k['npush'], k['scratch'], k.get('psbc', 0)) for i, k in enumerate(kernels))
    body += b''.join(struct.pack('<6I', im['off'], im['size'], im['w'], im['h'], im['fmt'], im['sw']) for im in images)
    for p in passes:
        t = ''.join(b[0] for b in p['binds']).encode(); r = [b[1] for b in p['binds']] + [0] * (16 - len(p['binds'])); pu = (p.get('push', []) + [0] * 6)[:6]
        body += struct.pack('<4B2H16s16h6I', p['k'], p['mode'], len(p['binds']), p.get('cap', 0), p['gx'], p['gy'], t, *r, *[x & 0xffffffff for x in pu])
    body += b''.join(struct.pack('<I', x) for x in hipatch)
    code_start = len(head) + len(al4(body)) + len(al4(bytes(consts)))
    body = al4(body) + al4(bytes(consts)) + al4(bytes(code))
    if EXTRA_REL: head = head[:12] + struct.pack('<I', code_start + EXTRA_REL) + head[16:]   # reserved: where the other sections start
    with open(os.path.join(HERE, 'lsfg_pipe_%s.pack' % N.lower()), 'wb') as pf: pf.write(head + body)
    print('pack: %d bytes (header %d)' % (len(head) + len(body), len(head)))
img_total = sum(im['size'] for im in images)
print('kernels', len(kernels), 'code', len(code), 'images', len(images), '%.1f MiB' % (img_total / 2 ** 20), 'passes', NPASS,
      'per frame', sum(1 for p in passes if p['mode'] in (2, 5)), 'consts', len(CONSTS))
print('flow %dx%d' % (flow_w, flow_h), 'layout', {k: hex(v) for k, v in L.items()}, '-> %.1f MiB' % (L['TOTAL'] / 2 ** 20))
