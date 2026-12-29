"""LPZ boot3 - WIDER FIELD OF VIEW (overscan, warp22). The game draws with a slightly wider camera (k x the tangent of
half the field of view) and XRS Instant (zoom = k - 1) crops the center: the framing is back to normal and the strip that
enters at the edge when turning is real scenery drawn by the game instead of made up.
(v2) +0x44 = mask of the 4 places (1 c1, 2 c2, 4 r1, 8 p1; key fovmask) to find what crashes the game.
k (float) is in CAVE_STATE + 0x40 (bss, 0 at the start = off); the injector (mihawk) writes it live through the key "fov"
of /data/lpz/tune.txt (percentage: 106 = 6% wider). Only changes the 16:9 perspective (+-2%) and fields < 160 degrees.
Four places in the game (RVA, eboot at 0x400000): the camera FOV in this frame and in the previous one (the motion vectors
stay consistent), the FOV of the render frame, and the setup of the perspective. LPZ's own code, written from scratch.
Generates fov.h (code + hooks with the original bytes checked in the eboot of analysis/).
(v1.4.0) RELOCATABLE: the routine lives at the end of .eh_frame (shared/ehcave.h, EH_FOV_OFF), outside VI-Patch's caves; k and the
mask are INSIDE it (rip-relative, FOV_K_OFF/FOV_M_OFF). boot3 corrects the jumps back (FOV_REL) and builds the hooks."""
import os, subprocess, tempfile, struct
B = 0x400000
ORG = 0x10000000   # (v1.4.0) only for assembling; boot3 relocates it to .eh_frame
ORG_ANTIGO = B + 0x8f692e0                    # (warp26) start of the empty range 0x8f692dc..0x8f69800 (checked empty in the eboot); before 0x8f69800. Free area at the end of the game's code (LPZ's old area; checked empty before writing)
ASPECT = B + 0xE7BBB18                 # aspect ratio of the screen (float) that the camera uses
DBGF = B + 0xD826A14                   # flag byte read by the original instruction at place R1
f2i = lambda x: struct.unpack('<I', struct.pack('<f', x))[0]
HOOKS = [  # (name, rva, original bytes, return)
    ('c1', 0xa7a35b, 'c5fa1085d0f1ffff', 0xa7a363),   # vmovss xmm0, [rbp-0xe30]   camera FOV (current frame)
    ('c2', 0xa7a44c, 'c5fb1085d0f1ffff', 0xa7a454),   # vmovsd xmm0, [rbp-0xe30]   {FOV, near} (previous frame)
    ('r1', 0xa78625, 'f605e8e3da0c04',   0xa7862c),   # test byte [DBGF], 4        FOV of the render frame
    ('p1', 0x196c03c, 'c5fa118bdc060000', 0x196c044), # vmovss [rbx+0x6dc], xmm1   setup of the perspective (xmm0 FOV, xmm1 aspect ratio)
]
src = f"""
.intel_syntax noprefix
.set ASPECT, {ASPECT:#x}
.set DBGF, {DBGF:#x}
.set RET_C1, {B + HOOKS[0][3]:#x}
.set RET_C2, {B + HOOKS[1][3]:#x}
.set RET_R1, {B + HOOKS[2][3]:#x}
.set RET_P1, {B + HOOKS[3][3]:#x}
.globl _start
_start:
c1:     test byte ptr [rip + mdata], 1
        jnz 1f
        vmovss xmm0, dword ptr [rbp - 0xe30]
        .byte 0xe9
        .long RET_C1 - . - 4
1:      call lerfov
        .byte 0xe9
        .long RET_C1 - . - 4
c2:     test byte ptr [rip + mdata], 2
        jnz 1f
        vmovsd xmm0, qword ptr [rbp - 0xe30]
        .byte 0xe9
        .long RET_C2 - . - 4
1:      call lerfov
        vpinsrd xmm0, xmm0, dword ptr [rbp - 0xe2c], 1
        .byte 0xe9
        .long RET_C2 - . - 4
r1:     test byte ptr [rip + mdata], 4
        jz 2f
        push rax
        push rcx
        push rdx
        imul rdx, r12, 0xb0
        add rdx, rbx
        mov ecx, dword ptr [ASPECT]
        mov eax, dword ptr [rdx + 0x1d10]
        call abre
        mov dword ptr [rdx + 0x1d10], eax
        pop rdx
        pop rcx
        pop rax
2:      test byte ptr [DBGF], 4
        .byte 0xe9
        .long RET_R1 - . - 4
p1:     test byte ptr [rip + mdata], 8
        jz 3f
        push rax
        push rcx
        vmovd ecx, xmm1
        vmovd eax, xmm0
        call abre
        vmovd xmm0, eax
        pop rcx
        pop rax
3:      vmovss dword ptr [rbx + 0x6dc], xmm1
        .byte 0xe9
        .long RET_P1 - . - 4
lerfov: push rax
        push rcx
        mov ecx, dword ptr [ASPECT]
        mov eax, dword ptr [rbp - 0xe30]
        call abre
        vmovd xmm0, eax
        pop rcx
        pop rax
        ret
# abre (open): eax = FOV (degrees, float), ecx = aspect ratio (float) -> eax = 2 atan(k tan(FOV/2)). Only changes flags.
abre:   cmp ecx, {f2i(16 / 9 * 0.98):#x}
        jb 9f
        cmp ecx, {f2i(16 / 9 * 1.02):#x}
        ja 9f
        cmp eax, {f2i(1.0):#x}
        jb 9f
        cmp eax, {f2i(160.0):#x}
        jae 9f
        push rdx
        mov edx, dword ptr [rip + kdata]
        cmp edx, {f2i(0.5):#x}
        jbe 8f
        cmp edx, {f2i(2.0):#x}
        jae 8f
        cmp edx, {f2i(1.0):#x}
        je 8f
        sub rsp, 16
        mov dword ptr [rsp], eax
        mov dword ptr [rsp + 4], edx
        test byte ptr [rip + mdata], 16                 # (v3) 16 = linear math (FOV x k) without x87, only SSE in the saved xmm7
        jz 7f
        sub rsp, 16
        vmovdqu xmmword ptr [rsp], xmm7
        vmovss xmm7, dword ptr [rsp + 16]
        vmulss xmm7, xmm7, dword ptr [rsp + 20]
        vmovd eax, xmm7
        vmovdqu xmm7, xmmword ptr [rsp]
        add rsp, 32
        jmp 8f
7:      fld dword ptr [rsp]
        fmul dword ptr [rip + meio]
        fptan
        fstp st(0)
        fmul dword ptr [rsp + 4]
        fld1
        fpatan
        fmul dword ptr [rip + dobro]
        fstp dword ptr [rsp]
        mov eax, dword ptr [rsp]
        add rsp, 16
8:      pop rdx
9:      ret
meio:   .long {f2i(3.141592653589793 / 360.0):#x}
dobro:  .long {f2i(360.0 / 3.141592653589793):#x}
kdata:  .long 0
mdata:  .long 0
"""
llvm = r'C:/Program Files/LLVM/bin/'
tmp = tempfile.mkdtemp()
s, o, e, b, m = (os.path.join(tmp, x) for x in ('f.s', 'f.o', 'f.elf', 'f.bin', 'f.map'))
open(s, 'w').write(src)
subprocess.check_call([llvm + 'clang.exe', '-target', 'x86_64-unknown-none', '-c', s, '-o', o])
subprocess.check_call([llvm + 'ld.lld.exe', '-o', e, o, '--image-base=0', '-Ttext=%#x' % ORG, '-e', '_start', '-Map', m, '--no-relax'])
subprocess.check_call([llvm + 'llvm-objcopy.exe', '-O', 'binary', '--only-section=.text', e, b])
code = open(b, 'rb').read()
syms = {}
for line in subprocess.check_output([llvm + 'llvm-nm.exe', e], text=True).splitlines():
    p = line.split()
    if len(p) == 3: syms[p[2]] = int(p[0], 16)
assert len(code) <= 0x200, len(code)                                  # EH_FOV_MAX
# jumps back to the game (rel32 to fixed addresses): found by assembling again 16 MiB further on
e2, b2 = e + '2', b + '2'
subprocess.check_call([llvm + 'ld.lld.exe', '-o', e2, o, '--image-base=0', '-Ttext=%#x' % (ORG + 0x1000000), '-e', '_start', '--no-relax'])
subprocess.check_call([llvm + 'llvm-objcopy.exe', '-O', 'binary', '--only-section=.text', e2, b2])
code2 = open(b2, 'rb').read(); assert len(code2) == len(code)
rel = [i for i in range(len(code) - 3) if struct.unpack_from('<i', code, i)[0] - struct.unpack_from('<i', code2, i)[0] == 0x1000000]
assert len(rel) == 6, rel   # 6 returns (c1 x2, c2 x2, r1, p1)
assert sum(a != b for a, b in zip(code, code2)) <= 4 * len(rel)   # nothing else depends on the address

# check against the eboot (analysis/eboot.elf): original bytes and empty area
assert os.environ.get('LPZ_EBOOT'), 'set LPZ_EBOOT = your own decrypted eboot (only to regenerate fov.h, which is already in the repository)'
d = open(os.environ['LPZ_EBOOT'], 'rb').read()
def rd(rva, n):
    off = struct.unpack_from('<Q', d, 0x20)[0]
    for i in range(struct.unpack_from('<H', d, 0x38)[0]):
        t, fl, fo, va, pa, fs, ms, al = struct.unpack_from('<IIQQQQQQ', d, off + i * 56)
        if t == 1 and va <= rva < va + ms: return (d[fo + rva - va: fo + rva - va + n] + b'\0' * n)[:n] if rva - va < fs else b'\0' * n
lines = []
for nome, rva, orig, ret in HOOKS:
    ob = bytes.fromhex(orig); assert rd(rva, len(ob)) == ob, nome
    site = B + rva
    lines.append('  {%#xULL, %d, {%s}, %#x},   /* %s */' % (site, len(ob), ','.join(str(x) for x in ob), syms[nome] - ORG, nome))
with open(os.path.join(os.path.dirname(__file__), 'fov.h'), 'w', newline='\n') as f:
    f.write('/* generated by mkfov.py: wider field of view (overscan), relocatable (v1.4.0) */\n#define FOV_K_OFF %#x\n#define FOV_M_OFF %#x\n#define FOV_ORG %#xULL\n' % (syms['kdata'] - ORG, syms['mdata'] - ORG, ORG))
    f.write('static const uint16_t FOV_REL[%d] = {%s};   /* rel32 back to the game: add (FOV_ORG - real address) */\n' % (len(rel), ','.join(str(x) for x in rel)))
    f.write('static const uint8_t FOV_CODE[%d] = {%s};\n' % (len(code), ','.join(str(x) for x in code)))
    f.write('struct fov_hook { uint64_t site; int n; uint8_t orig[8]; uint32_t entry; };\nstatic const struct fov_hook FOV_HOOKS[4] = {\n%s\n};\n' % '\n'.join(lines))
print(len(code), 'bytes, returns', rel, {k: hex(v - ORG) for k, v in syms.items() if k in ('c1', 'c2', 'r1', 'p1', 'kdata', 'mdata')})
