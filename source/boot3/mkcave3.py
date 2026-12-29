"""LPZ boot3 - routine that replaces the game's call to sceVideoOutRegisterBuffers2 (0x851e0d5): 3rd screen buffer.
The 1st time: if the game is in HDR (format byte 24 at 0xE7BBA94, the same one the game reads right before registering),
it adds NOTHING (state 3) - the game stays as without LPZ (frame gen does not work in HDR yet, and the 3rd buffer
next to the 10-bit buffers froze the console when the game closed). In SDR: allocates and maps a 4K buffer (32 MiB), puts it
in the game's table right after its own and registers count+1. Then goes on to the original stub.
State (CAVE_STATE): +0 state (2 = ready, 3 = HDR: nothing done), +4 index of the 3rd, +8 va, +0x10 phys, +0x18 rc alloc,
+0x1c rc map, +0x20 original count, +0x24 options (bit 0: experimental HDR on - adds the 3rd buffer in HDR too;
the attribute of the registration is the game's own, so the buffer comes out in 2:10:10:10 like the others).
(0037) +0x28 saved entry (1 = saved, 2 = given back), +0x2c flag of the game's 2nd output (0xE7BBAAC), +0x30 address of the
entry, +0x40..0x5f the original entry. The game has a table of 6 buffers (0xE3BEE20): those of the main screen and, right after
(from index count on), those of the 2nd video output (sceVideoOutOpen type 1, registered at 0x851e1c8 right after the main one).
The 3rd buffer goes to table[count], which is the 1st buffer of the 2nd output when that is on: both outputs registered OUR buffer.
Now the routine makes the register call itself and gives the original entry back before the 2nd output registers.
(0039) +0x60 memory type of the 3rd buffer: 11 in SDR, 12 in HDR (format 24). Type 12 is what gk-lzp-lsfg
(github.com/gangouskhan/gk-lzp-lsfg) and ps5-mvfg use for an extra HDR screen buffer; 11 with the 10-bit buffers
was the case that froze the console when the game closed in HDR.
(0069) the game can register its screen buffers again (e.g. it starts in HDR and changes to SDR with the PS5's HDR on and the
game's off): the new set came without our buffer and the PS5 dropped the flip to the generated frame (counter 60, screen
30; 4 of 30 sessions of v1.3.x, issue #67). Now every later registration adds the SAME buffer (va already mapped) and saves/
gives back the entry of the 2nd output like the 1st one. +0x64 how many later registrations, +0x68 the format of the last one.
(v1.4.0, XRS) 4th buffer: without the 2nd video output, tries 64 MiB (3rd + 4th, the predicted frame of XRS alternates between them); without
memory only the 3rd. +0x6c how often the game registered its screen. +0x70 (01.003.001) address of the own state page. +0x38 allocated size
(0x4000000 = with the 4th), +0x24 bit 1 = the 4th was registered (index of the 3rd + 1). Assembled with clang (Intel syntax); absolute addresses (eboot at 0x400000)."""
import os, re, shutil, subprocess, sys, tempfile
B = 0x400000
# (0038) the routine has no fixed address any more: it lives at the end of the game's .eh_frame (shared/ehcave.h, idea by Kuri - LPZ),
# outside the .text caves that VI-Patch uses (0x8F6BC00 was the one of "Gyro aim"). It only uses absolute addresses (movabs)
# and internal jumps, so it runs anywhere; boot3 builds the call of the hook with the real address.
# (fork) the addresses come from shared/game_build.h, one table per game version; cave.h carries one routine for each.
HERE = os.path.dirname(os.path.abspath(__file__))
def tables():
    """{1003: {name: value}, 1002: {...}} from game_build.h"""
    out, cur = {}, None
    for line in open(os.path.join(HERE, '../shared/game_build.h'), encoding='utf-8'):
        m = re.match(r'#(?:el)?if LPZ_GAME == (\d+)', line)
        if m: cur = out.setdefault(int(m.group(1)), {})
        elif re.match(r'#(else|endif)', line): cur = None
        m = re.match(r'#define (GB_\w+)\s+(0x[0-9a-fA-F]+)', line)
        if m and cur is not None: cur[m.group(1)] = int(m.group(2), 16)
    return out
def tool(name):
    for n in (os.path.join('C:/Program Files/LLVM/bin', name + '.exe'), name, name + '-18'):
        p = shutil.which(n)
        if p: return p
    sys.exit(name + ' not found')
MMAP = 0x4C505A5F6D6D6170   # placeholder, never called
def routine(t):
    STATE = B + t['GB_CAVE_STATE']     # (v1.2.1) was 0xE7C7F00: other game patches (VI Patch) keep data there; idea of PR #12/#25
    AUXF = B + t['GB_DISP_AUX']        # (0037) 1 = the game opens the 2nd video output (its buffers are in the table right after those of the screen)
    FMT = B + t['GB_DISP_FMT']         # format of the game's screen buffers: 28 SDR (8 bits), 24 HDR (10 bits)
    REG2, ALLOC, MAP, DMSIZE = (B + t['GB_STUB_' + k] for k in ('REG2', 'ALLOC', 'MAP', 'DMSIZE'))
    # own page for the state of the in-game code (GB_OWN_VA): mmap(OWN, 0x4000, RW, ANON|EXCL|FIXED|PRIVATE, -1, 0); +0x70 = its result.
    # MMAP is a placeholder: boot3 writes the real address, like the memory functions
    own = f"""
movabs rdi, {t['GB_OWN_VA']:#x}
mov esi, 0x4000
mov edx, 3
mov ecx, 0x5012
mov r8, -1
xor r9d, r9d
movabs rax, {MMAP:#x}
call rax
movabs rdx, {STATE:#x}
mov qword ptr [rdx + 0x70], rax
movabs rcx, {t['GB_OWN_VA']:#x}
cmp rax, rcx
jne 4f
mov qword ptr [rcx], 0
4:
mov rax, qword ptr [rdx + 8]
""" if 'GB_OWN_VA' in t else ''
    src = f"""
.intel_syntax noprefix
push rbp
mov rbp, rsp
push rdi
push rsi
push rdx
push rcx
push r8
push r9
sub rsp, 0x20
movabs rax, {STATE:#x}
inc dword ptr [rax + 0x6c]
cmp dword ptr [rax], 2
je again
cmp dword ptr [rax], 0
jne done
mov dword ptr [rax + 0x20], r8d
movabs rcx, {FMT:#x}
movzx ecx, byte ptr [rcx]
cmp ecx, 24
jne sdr
test byte ptr [rax + 0x24], 1
jnz sdr
mov dword ptr [rax], 3
jmp done
sdr:
mov dword ptr [rax], 1
mov qword ptr [rsp + 0x10], 0x2000000
movabs rcx, {AUXF:#x}
cmp byte ptr [rcx], 0
jne 3f
mov qword ptr [rsp + 0x10], 0x4000000
3:
movabs rax, {DMSIZE:#x}
call rax
mov qword ptr [rsp + 0x18], rax
tryalloc:
xor edi, edi
mov rsi, qword ptr [rsp + 0x18]
mov rdx, qword ptr [rsp + 0x10]
mov ecx, 0x200000
movabs r8, {FMT:#x}
movzx r8d, byte ptr [r8]
cmp r8d, 24
mov r8d, 11
jne 2f
mov r8d, 12
2:
movabs r9, {STATE:#x}
mov dword ptr [r9 + 0x60], r8d
lea r9, [rsp]
movabs rax, {ALLOC:#x}
call rax
movabs rdx, {STATE:#x}
mov dword ptr [rdx + 0x18], eax
test eax, eax
jns alloc_ok
cmp qword ptr [rsp + 0x10], 0x4000000
jne done
mov qword ptr [rsp + 0x10], 0x2000000
jmp tryalloc
alloc_ok:
mov rcx, qword ptr [rsp + 0x10]
mov qword ptr [rdx + 0x38], rcx
mov qword ptr [rsp + 8], 0
lea rdi, [rsp + 8]
mov rsi, qword ptr [rsp + 0x10]
mov edx, 0x33
xor ecx, ecx
mov r8, qword ptr [rsp]
mov r9d, 0x200000
movabs rax, {MAP:#x}
call rax
movabs rdx, {STATE:#x}
mov dword ptr [rdx + 0x1c], eax
test eax, eax
js done
mov rax, qword ptr [rsp + 8]
mov qword ptr [rdx + 8], rax
mov rcx, qword ptr [rsp]
mov qword ptr [rdx + 0x10], rcx
{own}addbuf:
mov rcx, qword ptr [rbp - 0x20]
mov r8d, dword ptr [rbp - 0x28]
mov dword ptr [rdx + 4], r8d
shl r8, 5
add rcx, r8
mov qword ptr [rdx + 0x30], rcx
mov r9, qword ptr [rcx]
mov qword ptr [rdx + 0x40], r9
mov r9, qword ptr [rcx + 8]
mov qword ptr [rdx + 0x48], r9
mov r9, qword ptr [rcx + 0x10]
mov qword ptr [rdx + 0x50], r9
mov r9, qword ptr [rcx + 0x18]
mov qword ptr [rdx + 0x58], r9
movabs r9, {AUXF:#x}
movzx r9d, byte ptr [r9]
mov dword ptr [rdx + 0x2c], r9d
mov dword ptr [rdx + 0x28], 1
mov qword ptr [rcx], rax
mov qword ptr [rcx + 8], 0
mov qword ptr [rcx + 0x10], 0
mov qword ptr [rcx + 0x18], 0
inc dword ptr [rbp - 0x28]
cmp qword ptr [rdx + 0x38], 0x4000000
jne one
add rax, 0x2000000
mov qword ptr [rcx + 0x20], rax
mov qword ptr [rcx + 0x28], 0
mov qword ptr [rcx + 0x30], 0
mov qword ptr [rcx + 0x38], 0
inc dword ptr [rbp - 0x28]
or dword ptr [rdx + 0x24], 2
one:
mov dword ptr [rdx], 2
jmp done
again:
mov dword ptr [rax + 0x20], r8d
inc dword ptr [rax + 0x64]
movabs rcx, {FMT:#x}
movzx ecx, byte ptr [rcx]
mov dword ptr [rax + 0x68], ecx
mov rdx, rax
mov rax, qword ptr [rdx + 8]
jmp addbuf
done:
add rsp, 0x20
pop r9
pop r8
pop rcx
pop rdx
pop rsi
pop rdi
pop rbp
sub rsp, 8
push qword ptr [rsp + 24]
push qword ptr [rsp + 24]
movabs rax, {REG2:#x}
call rax
add rsp, 24
movabs rcx, {STATE:#x}
cmp dword ptr [rcx + 0x28], 1
jne 1f
mov rdx, qword ptr [rcx + 0x30]
mov r8, qword ptr [rcx + 0x40]
mov qword ptr [rdx], r8
mov r8, qword ptr [rcx + 0x48]
mov qword ptr [rdx + 8], r8
mov r8, qword ptr [rcx + 0x50]
mov qword ptr [rdx + 0x10], r8
mov r8, qword ptr [rcx + 0x58]
mov qword ptr [rdx + 0x18], r8
mov dword ptr [rcx + 0x28], 2
1:
ret
"""
    with tempfile.TemporaryDirectory() as tmp:
        s, o, b = (os.path.join(tmp, x) for x in ('c.s', 'c.o', 'c.bin'))
        open(s, 'w').write(src)
        subprocess.check_call([tool('clang'), '-target', 'x86_64-unknown-none', '-c', s, '-o', o])
        subprocess.check_call([tool('llvm-objcopy'), '-O', 'binary', '--only-section=.text', o, b])
        code = open(b, 'rb').read()
    # (0037) without the jmp REG2 at the end: the routine calls the registration and returns (ret) to give the entry of the 2nd output back
    assert len(code) <= 0x300, len(code)   # EH_CAVE3_MAX (v1.4.0: 0x300, the 4th buffer of XRS); the blob starts at +EH_BLOB_OFF
    assert code[-1] == 0xc3, "the routine ends with ret"
    return code
if __name__ == '__main__':
    T = tables()
    with open(os.path.join(HERE, 'cave.h'), 'w', newline='\n') as f:
        f.write('/* generated by mkcave3.py from ../shared/game_build.h */\n#include "../shared/game_build.h"\n'
                '#define CAVE_MMAP %#xULL\n' % MMAP + '#define CAVE_STATE (0x400000ULL + GB_CAVE_STATE)\n#define CAVE_HOOK (0x400000ULL + GB_REG_HOOK)\n')
        for i, (v, t) in enumerate(sorted(T.items())):
            code = routine(t); print(v, len(code), 'bytes')
            f.write('#%s LPZ_GAME == %d\n' % ('elif' if i else 'if', v))
            f.write('static const uint8_t CAVE_CODE[%d] = {%s};\n' % (len(code), ','.join(str(x) for x in code)))
        f.write('#endif\nstatic const uint8_t CAVE_ORIG[5] = GB_REG_ORIG;\n')
