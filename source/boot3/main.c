/* Menoli boot3 - at game start: 3rd screen buffer (intercepts the registration of the game's buffers and
 * adds one of ours to the same set) + makes a game memory pool smaller at game start, so that
 * direct memory is left (for the frame gen). Changes no files: only the memory of the process.
 *
 * Flow: run with the game CLOSED -> waits for the game to open (up to 10 min) -> freezes the process
 * (SIGSTOP) -> checks the original bytes and that the heap does not exist yet -> replaces
 * 0x2d80 pages (728 MB) by HEAP_PAGES -> unfreezes. Log in /data/lpz/LPZ_LOG.txt (0036: a single log)
 * Based on the addresses published by "an FPS unlocker for PS5" (base_highres). */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <time.h>
#include <ps5/kernel.h>
#include "../shared/lpz_notify.h"
#include "../shared/tv_res.h"   /* (06/12) Output resolution: Auto (TV resolution from the system log) */
#include "../shared/power_state.h"   /* (0070) rest mode: do not scan the process list while the PS5 suspends */
#include "cave.h"   /* (v1.4.0) 3o buffer + 4o buffer do XRS (mkcave3.py) */
#include "../shared/game_build.h"
#include "../shared/vi_guard.h"   /* (0038) coexistence with VI-Patch (by Kuri - LPZ): VI-Patch has priority */
static int game_leaving(pid_t pid);
#define EH_GONE game_leaving
#include "../shared/leonida.h"
#include "../shared/ehcave.h"    /* (0038) the 3rd-buffer routine lives at the end of the game's .eh_frame (by Kuri - LPZ) */
static uint64_t g_cave_va;
typedef struct { uint32_t app_id; uint64_t u1; uint32_t app_type; char title_id[10]; char u2[0x3c]; } app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);
/* (0042) failure notice with a reason: mark so that the launcher does not repeat a generic one */
static void notify_fail(const char *msg);
static void notify(const char *msg) {
  lpz_notify(msg);
}
#define BASE            0x400000UL
#define HEAP_IMM        (BASE + GB_HEAP_IMM)   /* b8 50350000 (Pro) bb 802d0000 (base) */
#define HEAP_CREATED    (BASE + GB_HEAP_CREATED)   /* qword: heap pages, 0 until it is created */
#define HEAP_PAGES_STOCK 0x2d80u             /* 728 MB in 64 KB pages */
#ifdef FOUR_BUF
#define POOL_CUT         0xA000000ULL        /* 160 MB: 2 screen buffers (64) + MihawkGen (94) */
#else
#define POOL_CUT         0x8000000ULL        /* 128 MB taken from the main pool */
#endif
static const uint8_t STOCK[10] = {0xb8, 0x50, 0x35, 0x00, 0x00, 0xbb, 0x80, 0x2d, 0x00, 0x00};

static FILE *g_log;
static long ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }

static pid_t find_game(void) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}; size_t sz = 0; pid_t found = -1;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
  sz += 16 * 1024;
  void *buf = malloc(sz); if (!buf) return -1;
  if (sysctl(mib, 4, buf, &sz, NULL, 0)) { free(buf); return -1; }
  for (char *p = buf; p < (char *)buf + sz;) { struct kinfo_proc *ki = (struct kinfo_proc *)p; if (ki->ki_structsize <= 0) break; p += ki->ki_structsize;
    if (strcmp(ki->ki_comm, "eboot.bin")) continue;
    app_info_t ai; memset(&ai, 0, sizeof ai);
    if (!sceKernelGetAppInfo(ki->ki_pid, &ai) && gb_app_ok(&ai, sizeof ai)) { found = ki->ki_pid; break; } }
  free(buf); return found;
}
static int read_weather_fix(void) {   /* (0004, danidomi) "weather_fix=0" in the config leaves the weather to another patch */
  int v = 1; FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "weather_fix=", 12)) v = atoi(l + 12); fclose(c); }
  return v;
}
static int read_no_vignette(void) {
  int v = 1; FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "no_vignette=", 12)) v = atoi(l + 12); fclose(c); }
  return v != 0;
}
#include <errno.h>
#ifndef P_WEXIT
#define P_WEXIT 0x02000   /* sys/proc.h: exiting */
#endif
#ifndef SZOMB
#define SZOMB 5           /* sys/proc.h: zombie */
#endif
static int game_leaving(pid_t pid) {   /* (0007/0008) the game is closing or already closed: do not touch it */
  if (pid <= 0) return 0;
  static union { struct kinfo_proc ki; char raw[4096]; } u; size_t sz = sizeof u;
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
  if (sysctl(mib, 4, &u, &sz, NULL, 0)) return errno == ESRCH;
  if (sz < __builtin_offsetof(struct kinfo_proc, ki_stat) + 1) return 0;
  return (u.ki.ki_flag & P_WEXIT) || u.ki.ki_stat == SZOMB;
}
static int lpz_copyin(pid_t pid, const void *b, intptr_t a, size_t n) { return game_leaving(pid) ? -1 : kernel_proc_copyin(pid, b, a, n); }
static int lpz_copyout(pid_t pid, intptr_t a, void *b, size_t n) { return game_leaving(pid) ? -1 : kernel_proc_copyout(pid, a, b, n); }
#define kernel_proc_copyin lpz_copyin
#define kernel_proc_copyout lpz_copyout
static int write_code1(pid_t pid, intptr_t addr, const void *buf, size_t len);
/* (warp25b) the SDK's copy wrote BEYOND the size (boot3 garbage in the injector's area) when the write crossed a
 * 4 KB boundary (0x936A000). Writes in pieces that never cross a 4 KB boundary. */
static int write_code(pid_t pid, intptr_t addr, const void *src, size_t len) {
  const uint8_t *p = src;
  while (len) { size_t n = 0x1000 - (size_t)(addr & 0xfff); if (n > len) n = len;
    int rc = write_code1(pid, addr, p, n); if (rc) return rc; addr += n; p += n; len -= n; }
  return 0;
}
static int write_code1(pid_t pid, intptr_t addr, const void *buf, size_t len) {
  if (!kernel_proc_copyin(pid, buf, addr, len)) return 0;
  intptr_t pg = addr & ~0x3fffL; size_t n = ((addr + len + 0x3fff) & ~0x3fffL) - pg;
  int old = kernel_get_vmem_protection(pid, pg, n);
  if (kernel_mprotect(pid, pg, n, PROT_READ | PROT_WRITE | PROT_EXEC)) return -1;
  int rc = kernel_proc_copyin(pid, buf, addr, len);
  kernel_mprotect(pid, pg, n, old);
  return rc;
}
static const uint32_t POOL_RVAS[10] = GB_POOL_RVAS;
static const uint64_t POOL_STOCK = 0x185c00000ULL;
#if GB_HAS_SMALL_OUTPUT
/* ---- NATIVE 1440p (port of thegl0w's fork, commits bac1bdd, 64df9e6, ee4afc5, 928b7ba). OFF by default:
 * "saida=1440" in the config turns it on; "nativo=0" leaves only the 1440p swapchain (4K screen). All with the game frozen, right after the
 * 3rd-buffer hook, before ApplySettings. Every byte is checked first; a write that fails is undone.
 *  - output: the 3 width/height reads of CSettingsManager::ApplySettings become immediates 2560x1440 (sites published
 *    by HSgod, output_res; the bytes are thegl0w's). Render size callback: only without native ("saida_cb").
 *  - native: the constant 0x9aaacc0 = {3840,2160,60,1} of the video mode table (0xe3bd480) and the entries already filled in
 *    from it (SDR 0xe3bd4ac, HDR 0xe3bd504) become 2560x1440: the whole game sees a 1440p screen (as on a 1080p TV).
 *    Console (thegl0w, exp1440-f): scale 1.0 ran for 271 s, stable; without the table it crashed after 6-7 s.
 *  - viewports/HUD ("ui_1440=0" leaves them as shipped; thegl0w's true-1440p v0.3.0, patches 4 and 5): the 12 vmovsd of the pair with
 *    the screen size 0xe7bbaa4 now read the constant (only the rel32: small loading screen); the UI made in 4K:
 *    GetWidth/GetHeight of the UI screen = 3840/2160, the layout of the roots in 3840x2160, and the size of the roots reads the game's
 *    own 2/3 (0x9c7b9ec) instead of 1.0.
 * Coexistence with VI-Patch: of its options only the resolution ones (1080p, 720p) touch a byte used here (the TAA2U of the
 * scale); with one of them on, the whole 1440p part is left out (log). */
#endif
/* (RC22) PS5 Pro, experimental: there the game scales with PSSR and the XRS reads the textures of TAA2U. One call of the game's
 * start-up check is skipped so it keeps TAA2U, like on the base console. Idea, address and bytes: ViceTuner ("pro_taa2u", GPL-3.0).
 * "pro=0" in config.txt = leave the Pro as before. The base console never gets here: the model name decides, and the mode call
 * of the system is only asked when the name cannot be read. */
static int console_pro(void) {
  pid_t me = getpid(); uint32_t h = 0; char m[64] = "";
  if (kernel_dynlib_handle(me, "libkernel_sys.sprx", &h) && kernel_dynlib_handle(me, "libkernel.sprx", &h)) return 0;
  int (*nm)(char *) = (int (*)(char *))(uintptr_t)kernel_dynlib_dlsym(me, h, "sceKernelGetHwModelName");
  if (nm && !nm(m) && m[0]) { m[sizeof m - 1] = 0; return !strncmp(m, "CFI-7", 5); }
  int (*tr)(void) = (int (*)(void))(uintptr_t)kernel_dynlib_dlsym(me, h, "sceKernelHasTrinityMode");
  return tr && tr() == 1; }
static int g_saida, g_nativo;   /* 1440 or 1080 / 1 once applied */
static int read_cfg(const char *key, int def) {
  int v = def; size_t n = strlen(key); FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, key, n) && l[n] == '=') v = atoi(l + n + 1); fclose(c); }
  return v;
}
/* (06/12) HDR at game start. The PS5's "HDR" option (Screen and Video > Video Output) is key 0x0a150000 of the system
 * registry: 1 = off, 0 = automatic (found on the console by comparing the whole registry with HDR on and off;
 * only this one changed). Off = SDR for certain. Automatic = HDR if the TV accepts it: what the last session saw counts
 * (/data/lpz/tela_hdr, "hdr key", written by mihawk) if it had the same key; otherwise it counts as HDR.
 * The registry is read through libSceRegMgr (-lSceRegMgr in the build; loading it at run time with dlsym by name did not find the function). */
int sceRegMgrGetInt(uint32_t key, int *val);
#if GB_HAS_SMALL_OUTPUT
static int read_reg_hdr(void) {   /* value of the key (0/1/...) or -1 if not read */
  int v = -1; return sceRegMgrGetInt(0x0a150000u, &v) == 0 ? v : -1;
}
static int read_tela_hdr(void) {   /* 1 = HDR, 0 = SDR, -1 = unknown */
  int reg = read_reg_hdr(), h = -1, r = -2;
  FILE *c = fopen("/data/lpz/tela_hdr", "r"); if (c) { if (fscanf(c, "%d %d", &h, &r) < 1) h = -1; fclose(c); }
  FILE *w = fopen("/data/lpz/tela_reg", "w"); if (w) { fprintf(w, "%d\n", reg); fclose(w); }   /* mihawk adds it to tela_hdr */
  int v = reg == 1 ? 0 : reg >= 0 ? (r == reg && h >= 0 ? h : 1) : h;
  fprintf(g_log, "HDR at game start: PS5 option %s (key %d), last session %s -> %s\n", reg == 1 ? "off" : reg >= 0 ? "automatic" : "not read",
          reg, h == 1 ? "HDR" : h == 0 ? "SDR" : "?", v == 1 ? "HDR" : v == 0 ? "SDR" : "unknown");
  return v;
}
static int modetab_check(pid_t pid, int filled[2]) {   /* 0 = original (may be applied), <0 = unknown bytes: leave alone */
  static const uint8_t K4[16] = {0x00, 0x0f, 0, 0, 0x70, 0x08, 0, 0, 0x3c, 0, 0, 0, 0x01, 0, 0, 0};   /* {3840,2160,60,1} */
  static const uint32_t ENT[2] = {0xe3bd4acu, 0xe3bd504u};
  uint8_t k[16]; uint32_t t[4];
  if (kernel_proc_copyout(pid, BASE + 0x9aaacc0, k, 16) || memcmp(k, K4, 16)) return -1;
  for (int i = 0; i < 2; i++) {   /* each entry: all zero (initializer has not run yet) or exactly the 4K one */
    if (kernel_proc_copyout(pid, BASE + ENT[i], t, 16)) return -2;
    filled[i] = !memcmp(t, K4, 16);
    if (!filled[i] && (t[0] | t[1] | t[2] | t[3])) return -3;
  }
  return 0;
}
static int modetab_write(pid_t pid, const int filled[2], uint32_t w, uint32_t h) {
  static const uint32_t SITE[3] = {0x9aaacc0u, 0xe3bd4acu, 0xe3bd504u};
  for (int i = 0; i < 3; i++) {
    if (i && !filled[i - 1]) continue;
    uint32_t wh[2] = {w, h}, chk[2];
    if (write_code(pid, BASE + SITE[i], wh, 8) || kernel_proc_copyout(pid, BASE + SITE[i], chk, 8) || chk[0] != w || chk[1] != h) {
      static const uint32_t K4WH[2] = {3840, 2160};   /* undo: half-written table and the spare 1080p of test d */
      for (int j = 0; j <= i; j++) if (!j || filled[j - 1]) write_code(pid, BASE + SITE[j], K4WH, 8);
      return -1 - i;
    }
  }
  return 0;
}
static const struct { uint32_t rva; uint8_t op[4]; uint32_t old, neu; } VP[12] = {
  {0x44a3343u, {0xc5,0xfb,0x10,0x05}, 0x0a318759u, 0x05607975u}, {0x44a3552u, {0xc5,0xfb,0x10,0x05}, 0x0a31854au, 0x05607766u},
  {0x44a3768u, {0xc5,0xfb,0x10,0x05}, 0x0a318334u, 0x05607550u}, {0x44a397eu, {0xc5,0xfb,0x10,0x05}, 0x0a31811eu, 0x0560733au},
  {0x44a3b94u, {0xc5,0xfb,0x10,0x05}, 0x0a317f08u, 0x05607124u}, {0x44a3daau, {0xc5,0xfb,0x10,0x05}, 0x0a317cf2u, 0x05606f0eu},
  {0x853ec26u, {0xc5,0xfb,0x10,0x0d}, 0x0627ce76u, 0x0156c092u}, {0x853ee73u, {0xc5,0xfb,0x10,0x0d}, 0x0627cc29u, 0x0156be45u},
  {0x853f0c0u, {0xc5,0xfb,0x10,0x0d}, 0x0627c9dcu, 0x0156bbf8u}, {0x853f30du, {0xc5,0xfb,0x10,0x0d}, 0x0627c78fu, 0x0156b9abu},
  {0x853f55au, {0xc5,0xfb,0x10,0x0d}, 0x0627c542u, 0x0156b75eu}, {0x853f7a7u, {0xc5,0xfb,0x10,0x0d}, 0x0627c2f5u, 0x0156b511u},
};
/* the UI places (5a getters, 5b layout of the roots, 5c rel32 of the scale) */
static const struct fix_ui { uint32_t rva; uint8_t len, old[9], neu[9]; } UI5[7] = {
  {0x1963f30u, 6, {0x8b, 0x05, 0x2a, 0xa3, 0x3e, 0x0b}, {0xb8, 0x00, 0x0f, 0x00, 0x00, 0xc3}},               /* mov eax,3840; ret */
  {0x1963f40u, 6, {0x8b, 0x05, 0x1e, 0xa3, 0x3e, 0x0b}, {0xb8, 0x70, 0x08, 0x00, 0x00, 0xc3}},               /* mov eax,2160; ret */
  {0x1c8ac97u, 7, {0x44, 0x8b, 0x2d, 0xc2, 0x35, 0x0c, 0x0b}, {0x41, 0xbd, 0x00, 0x0f, 0x00, 0x00, 0x90}},   /* mov r13d,3840 */
  {0x1c8acb2u, 6, {0x8b, 0x05, 0xac, 0x35, 0x0c, 0x0b},       {0xb8, 0x70, 0x08, 0x00, 0x00, 0x90}},         /* mov eax,2160 */
  {0x1c8b12au, 7, {0x44, 0x8b, 0x25, 0x2f, 0x31, 0x0c, 0x0b}, {0x41, 0xbc, 0x00, 0x0f, 0x00, 0x00, 0x90}},   /* mov r12d,3840 */
  {0x1c8b145u, 6, {0x8b, 0x05, 0x19, 0x31, 0x0c, 0x0b},       {0xb8, 0x70, 0x08, 0x00, 0x00, 0x90}},         /* mov eax,2160 */
  {0x1c8a400u, 9, {0xc4, 0xe2, 0x79, 0x18, 0x05, 0xd3, 0xfe, 0xfe, 0x07}, {0xc4, 0xe2, 0x79, 0x18, 0x05, 0xe3, 0x15, 0xff, 0x07}},   /* vbroadcastss [1.0] -> [2/3] (1080p: ui_write changes the rel32) */
};
/* (1080p) the same HUD scale for a 1920x1080 output: 0.5 = 1920/3840, the game's own constant 0.5f at 0x9aaa210
 * (checked in the eboot: 00 00 00 3f); rel32 of the vbroadcastss (end 0x1c8a409) = 0x07e1fe07 */
static const uint8_t UI_HALF[9] = {0xc4, 0xe2, 0x79, 0x18, 0x05, 0x07, 0xfe, 0xe1, 0x07};
static int g_ui_out;   /* 1440 or 1080: which scale ui_write writes */
static const uint8_t *ui_neu(int j) { return j == 6 && g_ui_out == 1080 ? UI_HALF : UI5[j].neu; }
static int ui_check(pid_t pid) {   /* 0 = all original */
  uint8_t cur[9]; uint32_t rel, k23 = 0, kh = 0;
  for (int i = 0; i < 12; i++)
    if (kernel_proc_copyout(pid, BASE + VP[i].rva, cur, 8) || memcmp(cur, VP[i].op, 4) || (memcpy(&rel, cur + 4, 4), rel != VP[i].old)) return -1 - i;
  for (int i = 0; i < 7; i++)
    if (kernel_proc_copyout(pid, BASE + UI5[i].rva, cur, UI5[i].len) || memcmp(cur, UI5[i].old, UI5[i].len)) return -20 - i;
  if (kernel_proc_copyout(pid, BASE + 0x9c7b9ecu, &k23, 4) || k23 != 0x3f2aaaabu) return -30;   /* the game's 2/3 */
  if (g_ui_out == 1080 && (kernel_proc_copyout(pid, BASE + 0x9aaa210u, &kh, 4) || kh != 0x3f000000u)) return -31;   /* the game's 0.5 */
  return 0;
}
static int ui_write(pid_t pid) {
  int i, j, rc = 0; uint8_t chk[9];
  for (i = 0; i < 12 && !rc; i++)
    if (write_code(pid, BASE + VP[i].rva + 4, &VP[i].neu, 4) || kernel_proc_copyout(pid, BASE + VP[i].rva + 4, chk, 4) || memcmp(chk, &VP[i].neu, 4)) rc = -1 - i;
  for (j = 0; j < 7 && !rc; j++)
    if (write_code(pid, BASE + UI5[j].rva, ui_neu(j), UI5[j].len) || kernel_proc_copyout(pid, BASE + UI5[j].rva, chk, UI5[j].len) || memcmp(chk, ui_neu(j), UI5[j].len)) rc = -20 - j;
  if (rc) {   /* gives back everything that was tried (including the one that failed) */
    for (int q = 0; q < i; q++) write_code(pid, BASE + VP[q].rva + 4, &VP[q].old, 4);
    for (int q = 0; q < j; q++) write_code(pid, BASE + UI5[q].rva, UI5[q].old, UI5[q].len);
  }
  return rc;
}
/* (14/12) small PHONE in native 1080p/1440p (PS5 recording: the phone's 3D model is fine, the CONTENT of its screen only fills
 * the top left quarter). The phone's screen is a UI root drawn into a texture of its own, and the size function of the root 0x1c8a3f0
 * (UI5[6]) puts the scale 1/2 (2/3) in +0x108 of EVERY root: the phone's shrinks inside the texture. The root keeps its own screen in
 * +0x1f0 (the update 0x1c8abc0 and 0x8cad7c3 use [root+0x1f0] and, if it is 0, the default screen [0xe76f4e0]); the constructor of the
 * roots 0x359af20 clears that field (0x359b0d3), so screen root = 0 and root with its own screen (texture) != 0.
 * Group 0x20 (default): the size becomes  scale = [root+0x1f0] ? 1.0 : 1/2 (2/3). No room in place: the stack protector of the
 * size function goes (prologue + check at the end, 0x1c8a47e) and the 1.0 part goes into its error area (0x1c8a48e, only reached
 * by the check). Old groups (inline copies of the devirtualized GetWidth/GetHeight, RC3: changed nothing visible), by mask
 * only: 2 = 0x31b7941/795c, 4 = 0x523e7aa..0x524a312, 8 = 0x8cad7f3/80a, 16 = GetSize 0x1d2b890.
 * ui_fone: 1 = only the scale per root (0x20); 0 = nothing; another value = mask (e.g. 0x3e = all). (RC5) default 0x30: group 16 (world
 * icons) + scale per root; group 4 breaks the loading screen (tested on the console). The menu rewrites config.txt without the key. */
static const uint8_t F_31A[7] = {0x44,0x8b,0x35,0x18,0x69,0xb9,0x09}, F_31B[6] = {0x8b,0x05,0x02,0x69,0xb9,0x09};
static const uint8_t F_52A[7] = {0x44,0x8b,0x3d,0xaf,0xfa,0xb0,0x07}, F_52B[6] = {0x8b,0x05,0x99,0xfa,0xb0,0x07};
static const uint8_t F_52C[7] = {0x44,0x8b,0x35,0x59,0x4b,0xb0,0x07}, F_52D[6] = {0x8b,0x05,0x43,0x4b,0xb0,0x07};
static const uint8_t F_52E[7] = {0x44,0x8b,0x35,0xb6,0x49,0xb0,0x07}, F_52F[6] = {0x8b,0x05,0xa7,0x49,0xb0,0x07};
static const uint8_t F_52G[7] = {0x44,0x8b,0x35,0x60,0x47,0xb0,0x07}, F_52H[6] = {0x8b,0x05,0x4a,0x47,0xb0,0x07};
static const uint8_t F_52I[7] = {0x44,0x8b,0x35,0xf4,0x46,0xb0,0x07}, F_52J[6] = {0x8b,0x05,0xde,0x46,0xb0,0x07};
static const uint8_t F_52K[6] = {0x8b,0x1d,0x62,0x3f,0xb0,0x07},      F_52L[6] = {0x8b,0x05,0x4c,0x3f,0xb0,0x07};
static const uint8_t F_8CA[7] = {0x44,0x8b,0x3d,0x66,0x0a,0x0a,0x04}, F_8CB[6] = {0x8b,0x05,0x54,0x0a,0x0a,0x04};
static const uint8_t N_R14[7] = {0x41,0xbe,0x00,0x0f,0x00,0x00,0x90}, N_R15[7] = {0x41,0xbf,0x00,0x0f,0x00,0x00,0x90};   /* mov r14d/r15d,3840 */
static const uint8_t N_EAX[6] = {0xb8,0x70,0x08,0x00,0x00,0x90}, N_EBX[6] = {0xbb,0x00,0x0f,0x00,0x00,0x90};             /* mov eax,2160 / ebx,3840 */
/* GetSize(int*w,int*h): mov eax,[W]; mov [rsi],eax / mov eax,[H]; mov [rdx],eax -> mov dword [rsi],3840; nop2 / mov dword [rdx],2160; nop2 */
static const uint8_t GS_OLD[16] = {0x8b,0x05,0xca,0x29,0x02,0x0b,0x89,0x06, 0x8b,0x05,0xc6,0x29,0x02,0x0b,0x89,0x02};
static const uint8_t GS_NEU[16] = {0xc7,0x06,0x00,0x0f,0x00,0x00,0x66,0x90, 0xc7,0x02,0x70,0x08,0x00,0x00,0x66,0x90};
/* size function 0x1c8a3f9..0x1c8a425 (44 bytes). Before (with UI5[6] already written: bytes 7..15 = ui_neu(6)):
 *   mov rbx,[guard] / vbroadcastss xmm0,[k] / vpbroadcastd xmm5,[0x9c7c770] / vpxor xmm4 / mov rax,[rbx] / mov [rbp-0x10],rax / vmovlps [rdi+0x108],xmm0
 * After: vbroadcastss xmm0,[k] / cmp qword [rdi+0x1f0],0 / jne 0x1c8a48e / vpbroadcastd xmm5,[0x9c7c770] / vpxor xmm4 / vmovlps (same) */
static uint8_t MS_OLD[44] = {0x48,0x8b,0x1d,0xa8,0xfb,0x75,0x08, 0,0,0,0,0,0,0,0,0, 0xc4,0xe2,0x79,0x58,0x2d,0x5e,0x23,0xff,0x07,
  0xc5,0xd9,0xef,0xe4, 0x48,0x8b,0x03, 0x48,0x89,0x45,0xf0, 0xc5,0xf8,0x13,0x87,0x08,0x01,0x00,0x00};
static uint8_t MS_NEU[44] = {0xc4,0xe2,0x79,0x18,0x05,0,0,0,0, 0x48,0x83,0xbf,0xf0,0x01,0x00,0x00,0x00, 0x0f,0x85,0x7e,0x00,0x00,0x00,
  0xc4,0xe2,0x79,0x58,0x2d,0x57,0x23,0xff,0x07, 0xc5,0xd9,0xef,0xe4, 0xc5,0xf8,0x13,0x87,0x08,0x01,0x00,0x00};
/* end 0x1c8a47e: mov rax,[rbx] / cmp rax,[rbp-0x10] / jne +7 -> nop9 (the guard is no longer stored) */
static const uint8_t MT_OLD[9] = {0x48,0x8b,0x03,0x48,0x3b,0x45,0xf0,0x75,0x07}, MT_NEU[9] = {0x66,0x0f,0x1f,0x84,0,0,0,0,0};
/* 0x1c8a48e: call falha_da_guarda / ud2 / int3 x7 -> vbroadcastss xmm0,[1.0 0x9c7a2dc] / jmp 0x1c8a410 */
static const uint8_t MJ_OLD[14] = {0xe8,0x6d,0xe5,0x2d,0x07,0x0f,0x0b,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc};
static const uint8_t MJ_NEU[14] = {0xc4,0xe2,0x79,0x18,0x05,0x45,0xfe,0xfe,0x07, 0xe9,0x74,0xff,0xff,0xff};
static const struct fix_fone { uint32_t rva; uint8_t g, len; const uint8_t *old, *neu; } FONE[20] = {
  {0x1c8a48eu, 0x20, 14, MJ_OLD, MJ_NEU}, {0x1c8a47eu, 0x20, 9, MT_OLD, MT_NEU}, {0x1c8a3f9u, 0x20, 44, MS_OLD, MS_NEU},   /* the jump last */
  {0x31b7941u, 2, 7, F_31A, N_R14}, {0x31b795cu, 2, 6, F_31B, N_EAX},
  {0x523e7aau, 4, 7, F_52A, N_R15}, {0x523e7c5u, 4, 6, F_52B, N_EAX}, {0x5249700u, 4, 7, F_52C, N_R14}, {0x524971bu, 4, 6, F_52D, N_EAX},
  {0x52498a3u, 4, 7, F_52E, N_R14}, {0x52498b7u, 4, 6, F_52F, N_EAX}, {0x5249af9u, 4, 7, F_52G, N_R14}, {0x5249b14u, 4, 6, F_52H, N_EAX},
  {0x5249b65u, 4, 7, F_52I, N_R14}, {0x5249b80u, 4, 6, F_52J, N_EAX}, {0x524a2f8u, 4, 6, F_52K, N_EBX}, {0x524a312u, 4, 6, F_52L, N_EAX},
  {0x8cad7f3u, 8, 7, F_8CA, N_R15}, {0x8cad80au, 8, 6, F_8CB, N_EAX},
  {0x1d2b890u, 16, 16, GS_OLD, GS_NEU},
};
static void apply_fone(pid_t pid, int out) {   /* only in native 1080p/1440p, after UI5 was applied (g_ui_out already = out) */
  int v = read_cfg("ui_fone", 0x30), mask = v == 1 ? 0x20 : v & 0x3e, i, n = 0, rc = 0; uint8_t cur[44];
  if (!mask) { fprintf(g_log, "phone: ui_fone=0, as shipped\n"); return; }
  { uint32_t k = out == 1080 ? 0x9aaa210u : 0x9c7b9ecu; int32_t rel = (int32_t)(k - 0x1c8a402u);   /* the game's own 1/2 or 2/3 */
    memcpy(MS_OLD + 7, ui_neu(6), 9); memcpy(MS_NEU + 5, &rel, 4); }
  for (i = 0; i < 20; i++) {   /* checks everything before writing anything */
    if (!(FONE[i].g & mask)) continue;
    if (kernel_proc_copyout(pid, BASE + FONE[i].rva, cur, FONE[i].len) || memcmp(cur, FONE[i].old, FONE[i].len)) {
      fprintf(g_log, "phone: different bytes at %#x: nothing applied\n", FONE[i].rva); return; }
  }
  for (i = 0; i < 20 && !rc; i++) {
    if (!(FONE[i].g & mask)) continue;
    if (write_code(pid, BASE + FONE[i].rva, FONE[i].neu, FONE[i].len) || kernel_proc_copyout(pid, BASE + FONE[i].rva, cur, FONE[i].len) ||
        memcmp(cur, FONE[i].neu, FONE[i].len)) rc = -1 - i;
    else n++;
  }
  if (rc) {   /* undoes everything that was tried (including the one that failed), last to first */
    for (int q = i - 1; q >= 0; q--) if (FONE[q].g & mask) write_code(pid, BASE + FONE[q].rva, FONE[q].old, FONE[q].len);
    fprintf(g_log, "phone: write failed (rc=%d), undone\n", rc); return; }
  if (mask & 0x20) fprintf(g_log, "phone: scale 1.0 for roots with a screen of their own (the phone's texture), %s for the screen's; %d places (groups %#x, %dp)\n",
                          out == 1080 ? "1/2" : "2/3", n, mask, out);
  else fprintf(g_log, "phone: %d inline copies of the screen size -> 3840x2160 (groups %#x, %dp)\n", n, mask, out);
}
/* (1080p) out = 1440 or 1080. 1080p is always native (mode table + HUD): without it the scene would follow the 4K size
 * (2304x1296), larger than the output, and the frame gen would refuse. Returns out = applied, 0 = stayed 4K */
/* (RC9) XRS (modo=baixalat, same rule as the menu) runs only with a 4K output: the PS5 scales it down for a 1080p/1440p TV */
static int xrs_cfg(void) {
  int x = 0; FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "modo=", 5)) x = !strncmp(l + 5, "baixalat", 8); fclose(c); }
  return x;
}
static int apply_saida(pid_t pid, int out) {   /* frozen, before the swapchain exists */
  static const uint32_t OUT_RVA[3] = {0x3f73db4u, 0x3f73dc9u, 0x3f73dd7u};   /* mov eax,[rbx+0xe10] / mov eax,[rbx+0xe14] / mov ecx,[rbx+0xe14] */
  static const uint8_t OUT_ORIG[3][6] = {{0x8b, 0x83, 0x10, 0x0e, 0, 0}, {0x8b, 0x83, 0x14, 0x0e, 0, 0}, {0x8b, 0x8b, 0x14, 0x0e, 0, 0}};
  static const uint8_t S1[6] = {0x8b, 0x88, 0x08, 0x06, 0, 0}, S2[6] = {0x8b, 0x90, 0x0c, 0x06, 0, 0};   /* render size callback */
  static const uint8_t C1[7] = {0x0f, 0x45, 0x88, 0xf0, 0x05, 0, 0}, C2[7] = {0x0f, 0x45, 0x90, 0xf4, 0x05, 0, 0};
  static const uint8_t NOP7[7] = {0x0f, 0x1f, 0x80, 0, 0, 0, 0};
  const uint32_t w = out == 1080 ? 1920 : 2560, h = out == 1080 ? 1080 : 1440;
  int nat = out == 1080 || read_cfg("nativo", 1) != 0, filled[2] = {0, 0}, ui = read_cfg("ui_1440", 1) != 0;
  int hdr = read_tela_hdr();   /* (06/12) reads the PS5's registry at that moment: right from the 1st game start */
  /* (06/12) also valid when the PS5 sends 1080p to the screen: measured on the console (video output 1080p, HDR), the game
   * still draws its screen buffers in 4K (32 MB per frame) and the PS5 scales down. In HDR there is no output below 4K */
  if (out == 1080 && hdr == 1) {   /* (06/12) 1080p in HDR: the game's final screen is 4K anyway (as with 1440p) and 1080p
                                    * only runs with the mode table, which makes the menu and HUD small in HDR: stays 4K */
    fprintf(g_log, "1080p: HDR (final screen 4K): output stays 4K\n"); return 0; }
  if (out == 1440 && nat && hdr == 1) {
    /* (06/12) HDR: the game draws the final screen in 4K even with the native mode table (read on the console: all 32 MB of the screen
     * buffers change every frame), so the TV gets 4K anyway. With the table, the game's menu and HUD came out in the corner
     * (drawn at 2560x1440 inside the 4K). In HDR the 1440p output without the table stays (the one that starts). /data/lpz/tela_hdr is
     * written by mihawk every session (screen format of the game); switching SDR/HDR on the PS5 counts from the next session on */
    nat = 0; fprintf(g_log, "native 1440p: HDR (final screen 4K): output stays 1440p without the mode table\n");
  }
  g_ui_out = out;
  if (vi_on("1080p") || vi_on("720p")) {   /* they change TAA2U (the scene scale): 1440p/1080p cannot live with them */
    fprintf(g_log, "%dp: VI-Patch with %s on (changes the same scale): not applied, output 4K\n", out, vi_on("1080p") ? "1080p" : "720p"); return 0; }
  for (int i = 0; i < 3; i++) {
    uint8_t c6[6]; if (kernel_proc_copyout(pid, BASE + OUT_RVA[i], c6, 6) || memcmp(c6, OUT_ORIG[i], 6)) { fprintf(g_log, "output %dp: place %d differs, output 4K\n", out, i); return 0; }
  }
  if (nat) { int rc = modetab_check(pid, filled);
    if (rc && out == 1080) { fprintf(g_log, "1080p: video mode table differs (rc=%d), output 4K\n", rc); return 0; }
    if (rc) { fprintf(g_log, "native 1440p: video mode table differs (rc=%d), output stays 1440p without it\n", rc); nat = 0; } }
  if (nat && ui) { int rc = ui_check(pid);
    if (rc) { fprintf(g_log, "native %dp: viewports/HUD with different bytes (rc=%d): left as they are\n", out, rc); ui = 0; } }
  int cb = read_cfg("saida_cb", nat ? 0 : 1) != 0;   /* native (as in test f): the callback stays as shipped */
  if (cb) {
    uint8_t a[6], b[6], c[7], d[7];
    if (kernel_proc_copyout(pid, BASE + 0x64fe33f, a, 6) || kernel_proc_copyout(pid, BASE + 0x64fe352, b, 6) ||
        kernel_proc_copyout(pid, BASE + 0x64fe368, c, 7) || kernel_proc_copyout(pid, BASE + 0x64fe375, d, 7) ||
        memcmp(a, S1, 6) || memcmp(b, S2, 6) || memcmp(c, C1, 7) || memcmp(d, C2, 7)) { fprintf(g_log, "output %dp: callback differs, left as it is\n", out); cb = 0; }
  }
  for (int i = 0; i < 3; i++) {
    uint32_t v = i == 0 ? w : h; uint8_t p[6] = {(uint8_t)(i == 2 ? 0xb9 : 0xb8), 0, 0, 0, 0, 0x90}; memcpy(p + 1, &v, 4);
    if (write_code(pid, BASE + OUT_RVA[i], p, 6)) {   /* a half write would leave width and height mixed: undo */
      for (int j = 0; j < i; j++) write_code(pid, BASE + OUT_RVA[j], OUT_ORIG[j], 6);
      fprintf(g_log, "output %dp: write %d failed, output 4K\n", out, i); return 0;
    }
  }
  if (nat) {   /* after the output places (a table that fails leaves test c: 1440p output, 4K screen) */
    int rc = modetab_write(pid, filled, w, h);
    if (rc && out == 1080) {   /* 1080p does not run without the table (the scene would be larger than the output): output back to 4K */
      for (int j = 0; j < 3; j++) write_code(pid, BASE + OUT_RVA[j], OUT_ORIG[j], 6);
      fprintf(g_log, "1080p: table write failed (rc=%d), undone: output 4K\n", rc); return 0; }
    if (rc) { fprintf(g_log, "native 1440p: table write failed (rc=%d), undone: output 1440p without it\n", rc); nat = 0; }
    else fprintf(g_log, "native %dp: video mode table %ux%u (constant; already filled in: SDR %s, HDR %s)\n",
                 out, w, h, filled[0] ? "yes" : "no", filled[1] ? "yes" : "no");
    g_nativo = nat;
    if (nat && ui) {   /* the viewports point to the constant: only after it says 2560x1440 */
      int r2 = ui_write(pid);
      if (r2) fprintf(g_log, "native %dp: viewports/HUD write failed (rc=%d), undone\n", out, r2);
      else { fprintf(g_log, "native %dp: 12 screen viewports -> %ux%u, HUD/menus in 3840x2160 at scale %s\n", out, w, h, out == 1080 ? "1/2" : "2/3");
             apply_fone(pid, out); }
    } else if (nat) fprintf(g_log, "native %dp: viewports/HUD as shipped (ui_1440=0 or different bytes)\n", out);
  }
  if (cb) {   /* mov ecx,[rax+0x608] / mov edx,[rax+0x60c] -> mov ecx,w / mov edx,h; the 2 cmovne of "forced size" -> nop */
    uint8_t pa[6] = {0xb9, 0, 0, 0, 0, 0x90}, pb[6] = {0xba, 0, 0, 0, 0, 0x90}; memcpy(pa + 1, &w, 4); memcpy(pb + 1, &h, 4);
    int rc = write_code(pid, BASE + 0x64fe33f, pa, 6) | write_code(pid, BASE + 0x64fe352, pb, 6) |
             write_code(pid, BASE + 0x64fe368, NOP7, 7) | write_code(pid, BASE + 0x64fe375, NOP7, 7);
    fprintf(g_log, "output %dp: size callback rc=%d\n", out, rc);
  }
  fprintf(g_log, "output %dp: swapchain %ux%u, callback %s, %s\n", out, w, h, cb ? "of the output size" : "as shipped", g_nativo ? "native" : "4K screen");
  return out;
}
#endif   /* GB_HAS_SMALL_OUTPUT */
#if defined(LPZ_LATENCY_TEST) && GB_HAS_FOV
#include "fov.h"
/* (warp22) WIDER FIELD OF VIEW (mkfov.py): routine in the free area + 4 hooks in the camera. Only writes if the area is
 * empty and the 4 places hold the original bytes (all or nothing). k in FOV_K starts at 0 = off; the injector writes it live. */
static void apply_fov(pid_t pid) {   /* (v1.4.0) at the end of .eh_frame (EH_FOV_OFF), outside VI-Patch's caves */
  uint64_t at = g_cave_va - EH_CAVE3_OFF + EH_FOV_OFF;
  _Static_assert(sizeof FOV_CODE <= EH_FOV_MAX, "FOV routine too big");
  for (int i = 0; i < 4; i++) { uint8_t h[8]; kernel_proc_copyout(pid, FOV_HOOKS[i].site, h, FOV_HOOKS[i].n);
    if (memcmp(h, FOV_HOOKS[i].orig, FOV_HOOKS[i].n)) { fprintf(g_log, "fov: place %d differs (another patch?): nothing applied\n", i); return; } }
  static uint8_t code[sizeof FOV_CODE]; memcpy(code, FOV_CODE, sizeof code);
  for (size_t r = 0; r < sizeof FOV_REL / sizeof FOV_REL[0]; r++) { int32_t v; memcpy(&v, code + FOV_REL[r], 4); v += (int32_t)(int64_t)(FOV_ORG - at); memcpy(code + FOV_REL[r], &v, 4); }
  int rc = eh_write(pid, at, code, sizeof code);   /* k and the mask (inside the routine) start at 0 = off */
  uint8_t pt[4][8];
  for (int i = 0; i < 4; i++) { int32_t rel = (int32_t)(at + FOV_HOOKS[i].entry - (FOV_HOOKS[i].site + 5)); pt[i][0] = 0xe9; memcpy(pt[i] + 1, &rel, 4);
    if (FOV_HOOKS[i].n == 8) { pt[i][5] = 0x0f; pt[i][6] = 0x1f; pt[i][7] = 0x00; } else { pt[i][5] = 0x66; pt[i][6] = 0x90; } }
  for (int i = 0; i < 4 && !rc; i++) rc = write_code(pid, FOV_HOOKS[i].site, pt[i], FOV_HOOKS[i].n);
  int ok = 1; for (int i = 0; i < 4; i++) { uint8_t h[8]; kernel_proc_copyout(pid, FOV_HOOKS[i].site, h, FOV_HOOKS[i].n); ok &= !memcmp(h, pt[i], FOV_HOOKS[i].n); }
  fprintf(g_log, "fov: routine at %#llx + 4 hooks rc=%d check=%d\n", (unsigned long long)at, rc, ok);
}
#ifdef LPZ_CAM   /* (v1.4.0) early camera: only on the bench (in the approved tune it only measures; it used VI-Patch's cave) */
#include "cam.h"
/* (warp25) EARLY CAMERA (mkcam.py / cam.c): routine in the free area + the call that stores the camera frame goes through
 * it. Only writes if area and state are zero and the place holds the original bytes. Parameters: the injector (tune.txt). */
static void apply_cam(pid_t pid) {
  static uint8_t ab[0x1600];
  { int n = 0, i0 = -1; if (!kernel_proc_copyout(pid, 0x936A600ULL, ab, sizeof ab)) for (int i = 0; i < (int)sizeof ab; i++) if (ab[i] && ab[i] != 0xcc) { n++; if (i0 < 0) i0 = i; }
    fprintf(g_log, "cam: injector area before: %d bytes in use (1st at %d)\n", n, i0); }
  static uint8_t cur[sizeof CAM_CODE]; static uint8_t st[CAM_STATE_LEN]; uint8_t h[5]; int used = 0;
  if (kernel_proc_copyout(pid, CAM_ADDR, cur, sizeof cur) || kernel_proc_copyout(pid, CAM_STATE, st, sizeof st)) { fprintf(g_log, "cam: read failed\n"); return; }
  for (size_t i = 0; i < sizeof cur; i++) used |= cur[i] ? 1 : 0;
  for (size_t i = 0; i < sizeof st; i++) used |= st[i] ? 2 : 0;
  if (used) { fprintf(g_log, "cam: area or state in use (%d): nothing applied\n", used); return; }
  kernel_proc_copyout(pid, CAM_SITE, h, 5);
  if (memcmp(h, CAM_ORIG, 5)) { fprintf(g_log, "cam: place differs: nothing applied\n"); return; }
  int rc = kernel_proc_copyin(pid, CAM_RO, CAM_RO_ADDR, sizeof CAM_RO);   /* constants in the DATA area (game code: execute only) */
  { static uint8_t chk[sizeof CAM_RO]; kernel_proc_copyout(pid, CAM_RO_ADDR, chk, sizeof chk); if (memcmp(chk, CAM_RO, sizeof chk)) { fprintf(g_log, "cam: constants do not match: nothing applied\n"); return; } }
  if (!rc) rc = write_code(pid, CAM_ADDR, CAM_CODE, sizeof CAM_CODE);
  if (!rc) rc = write_code(pid, CAM_SITE, CAM_PATCH, 5);
  kernel_proc_copyout(pid, CAM_SITE, h, 5);
  fprintf(g_log, "cam: routine (%d bytes) + hook rc=%d check=%d\n", (int)sizeof CAM_CODE, rc, !memcmp(h, CAM_PATCH, 5));
  /* (warp25l) hook at the entry of 0xa77140 (warp25i, count) removed: the source of the hair was the global matrix */
  { int n = 0, i0 = -1; if (!kernel_proc_copyout(pid, 0x936A600ULL, ab, sizeof ab)) for (int i = 0; i < (int)sizeof ab; i++) if (ab[i] && ab[i] != 0xcc) { n++; if (i0 < 0) i0 = i; }
    fprintf(g_log, "cam: injector area after: %d bytes in use (1st at %d)\n", n, i0); }
}
#endif
#endif
/* (fork) The 3rd-buffer routine calls imports of the game by the address of their stub and replaces one call. All must be what
 * the table says before the game is touched: each stub jumps through the slot that belongs to it, and the call goes to the register stub. */
static const char *g_wait = "?";   /* (fork) why try_patch last said "not loaded yet": without it a game that never gets ready was silent */
static int reg_check(pid_t pid) {   /* 1 = right, 0 = not loaded yet (try again), -1 = something else is there */
  static const struct { uint32_t rva; const char *name; } S[4] = {{GB_STUB_REG2, "RegisterBuffers2"}, {GB_STUB_ALLOC, "AllocateDirectMemory"}, {GB_STUB_DMSIZE, "GetDirectMemorySize"}, {GB_STUB_MAP, "MapDirectMemory"}};
  uint8_t c[6];
  for (int i = 0; i < (GB_IMPORTS_BY_NAME ? 1 : 4); i++) { if (kernel_proc_copyout(pid, BASE + S[i].rva, c, 6) || !(c[0] | c[1])) { g_wait = S[i].name; return 0; }
    if (gb_stub_ok(S[i].rva, c)) continue;
    fprintf(g_log, "import %s: %#x does not match (%02x%02x%02x%02x%02x%02x): nothing applied\n", S[i].name, S[i].rva, c[0], c[1], c[2], c[3], c[4], c[5]); return -1; }
  if (kernel_proc_copyout(pid, CAVE_HOOK, c, 5) || !(c[0] | c[1])) { g_wait = "register call"; return 0; }
  if (memcmp(c, CAVE_ORIG, 5)) {
    fprintf(g_log, "register call differs at %#x: %02x%02x%02x%02x%02x: nothing applied\n", GB_REG_HOOK, c[0], c[1], c[2], c[3], c[4]); return -1; }
  return 1; }
#define CAVE_HOLD 4u   /* record state: routine in place, memory functions not known yet */
#if GB_IMPORTS_BY_NAME
/* Writes the real addresses of the memory functions into the routine, then lets it work. 1 = done, 0 = not possible yet, <0 = error */
static int imports_by_name(pid_t pid) {
  static const struct { uint32_t rva; const char *name; } S[4] = {{GB_STUB_ALLOC, "sceKernelAllocateDirectMemory"}, {GB_STUB_DMSIZE, "sceKernelGetDirectMemorySize"}, {GB_STUB_MAP, "sceKernelMapDirectMemory"}, {0, "mmap"}};
  static uint8_t code[sizeof CAVE_CODE]; uint32_t h = 0; uint64_t fn[4];
  if (game_leaving(pid) || kernel_dynlib_handle(pid, "libkernel.sprx", &h)) return 0;
  for (int i = 0; i < 4; i++) if (!(fn[i] = (uint64_t)kernel_dynlib_dlsym(pid, h, S[i].name)) || (int64_t)fn[i] < 0) return 0;
  memcpy(code, CAVE_CODE, sizeof code);
  for (int i = 0; i < 4; i++) { const uint64_t old = S[i].rva ? BASE + S[i].rva : CAVE_MMAP; int n = 0;
    for (size_t k = 0; k + 8 <= sizeof code; k++) if (!memcmp(code + k, &old, 8)) { memcpy(code + k, &fn[i], 8); n++; k += 7; }
    fprintf(g_log, "function %s = %#lx (%d in the code)\n", S[i].name, (unsigned long)fn[i], n); if (n != 1) return -1; }
  uint32_t st = 0, go = 0; int frozen = !kill(pid, SIGSTOP), rc = -2;
  if (!kernel_proc_copyout(pid, CAVE_STATE, &st, 4) && st == CAVE_HOLD && !eh_write(pid, g_cave_va, code, sizeof code) && !kernel_proc_copyin(pid, &go, CAVE_STATE, 4)) rc = 1;
  if (frozen) kill(pid, SIGCONT);
  return rc;
}
#endif
static int g_claim;   /* RATE_* */
static void leonida_claim_rate(pid_t pid) {
  uint8_t c[7]; if (kernel_proc_copyout(pid, BASE + GB_RATE_SITE, c, 7) || !(c[0] | c[1])) return;
  if (!memcmp(c, RATE_LPZ, 7)) { g_claim = RATE_CLAIMED; return; }
  if (memcmp(c, RATE_GAME, 7)) { g_claim = RATE_FOREIGN;
    fprintf(g_log, "Leonida: the frame rate place already holds other bytes (%02x%02x%02x%02x%02x%02x%02x): 60 or 40 FPS is in the game\n", c[0], c[1], c[2], c[3], c[4], c[5], c[6]); return; }
  int rc = write_code(pid, BASE + GB_RATE_SITE, RATE_LPZ, 1); kernel_proc_copyout(pid, BASE + GB_RATE_SITE, c, 7);
  g_claim = !rc && !memcmp(c, RATE_LPZ, 7) ? RATE_CLAIMED : RATE_FAILED;
  fprintf(g_log, "Leonida: frame rate and 120 Hz claimed for LPZ rc=%d ok=%d (Leonida leaves both alone, its other options stay)\n", rc, g_claim == RATE_CLAIMED); }
#if LPZ_GAME == 1003
/* What the way to the screen looks like, for the log: Leonida's 120 Hz hooks and the places of its frame rate */
static void screen_diag(pid_t pid) {
  static const struct { uint32_t rva; int n; const char *name; } P[] = {
    {GB_REG_HOOK, 5, "register call (LPZ)"}, {0xa346af8u, 8, "sceVideoOutOpen slot"}, {0x8491431u, 5, "2nd screen open"}, {0x402dfb5u, 5, "1st screen close"},
    {0xe6e3e98u, 24, "Leonida 120 Hz state"}, {GB_RATE_SITE, 7, "frame rate 1"}, {0x3d1dd04u, 6, "frame rate 2"}, {GB_PASSO, 4, "time step"},
    {0xe2da8a0u, 4, "frame time"}, {0xe6d8228u, 1, "frame lock"}, {GB_CAVE_STATE + 0x6c, 4, "register calls seen"}, {GB_DISP_BUF0, 16, "screen buffer 1"}};
  for (size_t i = 0; i < sizeof P / sizeof P[0]; i++) { uint8_t b[24] = {0}; int rc = kernel_proc_copyout(pid, BASE + P[i].rva, b, (size_t)P[i].n);
    fprintf(g_log, "  screen: %-22s %#x rc=%d:", P[i].name, P[i].rva, rc); for (int k = 0; k < P[i].n; k++) fprintf(g_log, " %02x", b[k]); fprintf(g_log, "\n"); } }
#else
static void screen_diag(pid_t pid) { (void)pid; }
#endif
/* Follows the game until the 3rd buffer is there (and 30 s more), so the log tells at which step a crash happened */
static void watch_start(pid_t pid) {
  uint32_t last[10], g[10]; int first = 1, told = 0; long t0 = ms_now(), done = 0;
  while (ms_now() - t0 < 180000 && (!done || ms_now() - done < 30000)) {
    if (game_leaving(pid) || find_game() != pid) { fprintf(g_log, "watch: the game closed %ld ms after boot3; last state=%u\n", ms_now() - t0, first ? 99u : last[0]); return; }
    if (lpz_power_ok() && !kernel_proc_copyout(pid, CAVE_STATE, g, sizeof g) && (first || memcmp(g, last, sizeof g))) {
      fprintf(g_log, "watch: +%ld ms state=%u index=%u rc_alloc=%#x rc_map=%#x buffers=%u options=%u\n", ms_now() - t0, g[0], g[1], g[6], g[7], g[8], g[9]);
      memcpy(last, g, sizeof g); first = 0; if (g[0] == 2 && !done) done = ms_now(); }
    if ((!told && ms_now() - t0 > 15000) || (told == 1 && !done && ms_now() - t0 > 60000)) { told++; screen_diag(pid); }
    usleep(20000);
  }
  fprintf(g_log, "watch: end, the game is still open; state=%u\n", first ? 99u : last[0]);
}
/* with the process frozen: 1 = applied, 0 = not loaded yet (try again), <0 = give up */
static int try_patch(pid_t pid) {
  uint8_t cur[10]; uint64_t created = 0;
  if (kernel_proc_copyout(pid, HEAP_IMM, cur, sizeof cur)) { g_wait = "game code not readable"; return 0; }      /* eboot not mapped yet */
  if (cur[0] == 0 && cur[5] == 0) { g_wait = "game code empty"; return 0; }
  if (memcmp(cur, STOCK, 10)) {
    fprintf(g_log, "heap bytes differ: "); for (int i = 0; i < 10; i++) fprintf(g_log, "%02x", cur[i]);
    fprintf(g_log, "\n(this LPZ is for game " GB_NAME ")\n");
    notify_fail("LPZ: 60 FPS off - this LPZ build needs game version " GB_NAME " (or another mod changed the game)"); return -9;
  }
  if (g_claim == RATE_NOT_LOADED && leonida_installed()) leonida_claim_rate(pid);   /* first of all writes: before Leonida looks */
  if (kernel_proc_copyout(pid, HEAP_CREATED, &created, 8)) { g_wait = "heap state not readable"; return 0; }
  if (created) { fprintf(g_log, "too late: heap already created (%lu pages)\n", created); return -2; }
  /* memory for the frame gen: taken from the game's MAIN POOL (streaming, 6236 MB), as the
   * unlocker does in base_highres; the render heap keeps its original size (higher resolution). */
  { uint8_t rec[0x80]; int used = 0;   /* (v1.2.1) the record of the 3rd buffer has to be free: another game patch using the area? touch nothing */
    if (kernel_proc_copyout(pid, CAVE_STATE, rec, sizeof rec)) { g_wait = "LPZ state area not readable"; return 0; }
    for (size_t i = 0; i < sizeof rec; i++) used |= rec[i];
    if (used) { fprintf(g_log, "3rd-buffer record (%#llx) in use by another patch: nothing applied\n", (unsigned long long)CAVE_STATE);
      notify_fail("LPZ: 60 FPS off - another mod uses the memory LPZ needs. The game runs at 30 FPS"); return -8; } }
  { const char *vc = vi_hard_conflict();   /* (0038) an option that is on in VI-Patch uses the same memory: touch nothing */
    if (vc) { fprintf(g_log, "VI-Patch \"%s\" is on: it uses the same memory as LPZ; nothing applied (VI-Patch has priority)\n", vc);
      { char m[160]; snprintf(m, sizeof m, "LPZ: 60 FPS off - turn off the VI-Patch option \"%s\" to use LPZ", vc); notify_fail(m); } return -9; } }
  { static int eh_fails;   /* (0040) boot3 catches the game in the 1st millisecond: the module may not be complete in the list yet */
    uint64_t ehb = eh_cave_base(pid, eh_fails ? NULL : g_log);   /* (0038) outside VI-Patch's .text/bss caves */
    if ((!ehb || eh_make_exec(pid, ehb, 1, NULL)) && ++eh_fails < 1500) { g_wait = "eh_frame area not ready"; return 0; }   /* (0040) tries again */
    if (eh_fails) fprintf(g_log, "eh-cave: %d tries until the area was ready\n", eh_fails);
    if (!ehb || eh_make_exec(pid, ehb, 1, g_log)) { if (game_leaving(pid)) return 0;   /* (RC25) closing: no warning, the caller waits for the next one */
      fprintf(g_log, "code area in .eh_frame not available: nothing applied\n");
      notify_fail("LPZ: 60 FPS couldn't start. Restart the game to try again"); return -9; }
    g_cave_va = ehb + EH_CAVE3_OFF; }
  _Static_assert(sizeof CAVE_CODE <= EH_CAVE3_MAX, "3rd-buffer routine too big");
  const uint64_t POOL_NEW = POOL_STOCK - POOL_CUT;
  { int k = reg_check(pid); if (k <= 0) return k ? -5 : 0; }   /* (fork) before anything is written */
  for (int i = 0; i < 10; i++) {
    uint64_t v = 0; kernel_proc_copyout(pid, BASE + POOL_RVAS[i], &v, 8);
    if (v != POOL_STOCK) { fprintf(g_log, "pool: place %d differs (%#lx)\n", i, v); return -7; }
  }
  int rc = 0;
  for (int i = 0; i < 10 && !rc; i++) {
    rc = write_code(pid, BASE + POOL_RVAS[i], &POOL_NEW, 8);
    uint64_t v = 0; kernel_proc_copyout(pid, BASE + POOL_RVAS[i], &v, 8);
    if (v != POOL_NEW) rc = -1;
  }
  fprintf(g_log, "main pool: %lu -> %lu MB rc=%d (original render heap, %u MB)\n",
          POOL_STOCK >> 20, POOL_NEW >> 20, rc, HEAP_PAGES_STOCK / 16);
  if (rc != 0) return -3;
  /* 3rd-buffer routine + replacing the register call */
  uint8_t h[5]; kernel_proc_copyout(pid, CAVE_HOOK, h, 5);
  if (memcmp(h, CAVE_ORIG, 5)) { fprintf(g_log, "register call differs: %02x%02x%02x%02x%02x\n", h[0], h[1], h[2], h[3], h[4]); return -5; }
  static const uint8_t zero[0x80];   /* (0037) up to +0x5f: entry of the 2nd output saved by the routine; (0039) +0x60 memory type */
  kernel_proc_copyin(pid, zero, CAVE_STATE, sizeof zero);
#if GB_IMPORTS_BY_NAME   /* the routine only passes the call on until imports_by_name() is done */
  { uint32_t hold = CAVE_HOLD; if (kernel_proc_copyin(pid, &hold, CAVE_STATE, 4)) return -6; }
#endif
  /* (0036) bit 0: 3rd buffer in HDR too. Always on: the option left the menu, but an hdr_mode=0 written by an old version
   * kept LPZ out in HDR and the player could not change it (fw 12.40, the menu never opened) */
  uint32_t opts = 1u;
  kernel_proc_copyin(pid, &opts, CAVE_STATE + 0x24, 4);
  fprintf(g_log, "HDR: 3rd buffer in HDR too (always; hdr_mode in the config is ignored)\n");
  /* (0038) the routine first (checked byte by byte, the area stays executable); the hook only if it is right */
  int32_t crel = (int32_t)(g_cave_va - (CAVE_HOOK + 5));
  uint8_t call[5] = {0xe8}; memcpy(call + 1, &crel, 4);
  int r1 = eh_write(pid, g_cave_va, CAVE_CODE, sizeof CAVE_CODE);
  int r2 = r1 ? -1 : write_code(pid, CAVE_HOOK, call, 5);
  uint8_t c2[5]; kernel_proc_copyout(pid, CAVE_HOOK, c2, 5);
  int ok = !r1 && !memcmp(c2, call, 5);
  fprintf(g_log, "3rd buffer: routine %#llx rc=%d hook rc=%d check=%d\n", (unsigned long long)g_cave_va, r1, r2, ok);
#if !GB_HAS_SMALL_OUTPUT
  { int so = read_cfg("saida", 0); if (so) fprintf(g_log, "saida=%d ignored: in game " GB_NAME " only the 4K output is known\n", so); }
#else
  { int so = read_cfg("saida", 0);   /* (06/12) -1 = Auto: the resolution the PS5 sends to the TV. (0068) without the key = 4K */
    if (ok && so == -1) { int src = 0, tv = tv_res_detect(&src); so = tv_res_to_saida(tv);
      fprintf(g_log, "output Auto: TV at %dp (%s) -> %s\n", tv, src == 1 ? "system log" : src == 2 ? "saved" : "not found", so ? (so == 1440 ? "1440p" : "1080p") : "4K"); }
#ifdef LPZ_XRS1080   /* (RC25) test build only: config xrs_1080=1 lets XRS run at the native 1080p SDR output (cost measurement) */
    if (so == 1080 && xrs_cfg() && read_cfg("xrs_1080", 0) == 1) fprintf(g_log, "xrs_1080=1: XRS with native 1080p output (measurement; SDR only)\n"); else
#endif
    if ((so == 1440 || so == 1080) && xrs_cfg()) { fprintf(g_log, "XRS: 4K output only (saida=%d in the config ignored)\n", so); so = 0; }   /* (RC9) */
    if (ok && (so == 1440 || so == 1080)) g_saida = apply_saida(pid, so); }   /* (1440p) in the same freeze: before ApplySettings */
#endif
#if defined(LPZ_LATENCY_TEST) && GB_HAS_FOV   /* (v1.4.0) XRS: field of view and game camera (free areas, all or nothing) */
  if (ok) { apply_fov(pid);
#ifdef LPZ_CAM
    apply_cam(pid);
#endif
  }
#endif
  return ok ? 1 : -6;
}
/* Game fixes taken from FPS Unlocker, only the fixes (addresses of 01.003.001: ViceTuner, GPL-3.0):
 *  close_fix   - CE-108255-1 when closing the game: skips the synchronous check of SAVEDATAA00/SPACECHECK00.dat
 *  weather_fix - brings the weather variation back
 * Each part is only written if it holds the original bytes; if already fixed (by the unlocker),
 * it stays as it is. Group with unknown or mixed bytes: leave alone. */
#if LPZ_GAME == 1003
#define GV(a1003, a1002) (a1003)
#else
#define GV(a1003, a1002) (a1002)
#endif
struct fix_site { uint32_t rva; uint8_t len; uint8_t orig[20], patch[20]; };
#if GB_HAS_CLOSE_FIX
static const struct fix_site CLOSE_FIX[] = {
  {0x65742c0u, 7, {0x48,0x8d,0x9d,0x54,0xfe,0xff,0xff}, {0x31,0xdb,0xe9,0x49,0x04,0x00,0x00}},   /* lea rbx,[rbp-0x1ac] -> xor ebx,ebx; jmp */
};
#endif
#define WX(a) GV((a) - 0x2e920u, a)   /* the whole function moved by one distance */
static const struct fix_site WEATHER_FIX[] = {
  {WX(0x14e749fu), 4, {0x41,0x8b,0x0c,0x90}, {0x89,0xd1,0x66,0x90}},
  {WX(0x14e744du), 3, {0x8d,0x42,0xff}, {0x8d,0x42,0x72}},
  {WX(0x14e7445u), 4, {0x41,0x8b,0x04,0x90}, {0x89,0xd0,0x66,0x90}},
  {WX(0x14e7439u), 5, {0x4c,0x8b,0x44,0xfe,0x08}, {0x0f,0x1f,0x44,0x00,0x00}},
  {WX(0x14e7435u), 4, {0x41,0x89,0x57,0x08}, {0x0f,0x1f,0x40,0x00}},
  {WX(0x14e742cu), 6, {0x44,0x0f,0xb7,0x4c,0xfe,0x10}, {0x41,0xb9,0xb5,0x00,0x00,0x00}},
  {WX(0x14e7421u), 9, {0x48,0x8b,0x74,0xd6,0x08,0x48,0x8d,0x3c,0xbf}, {0x6b,0xc0,0x43,0x66,0x0f,0x1f,0x44,0x00,0x00}},
};
#if defined(LPZ_SKIP_INTRO) && LPZ_GAME == 1002
/* (0028, only in the test build: -DLPZ_SKIP_INTRO) skips the logo video at game start. "Skip intro logos" of
 * VI-Patch (ZiZc3, github.com/ZiZc3/VI-Patch), same bytes. Originals checked in the eboot of 01.002.001: 9 free bytes
 * (int3) and the jmp the routine now uses; if another patch already applied it, it stays as it is. */
static const struct fix_site INTRO_FIX[] = {
  {0x4477f43u, 9, {0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc}, {0xc7,0x47,0x08,0x01,0x00,0x00,0x00,0xeb,0x0f}},
  {0x4477f50u, 16, {0xe9,0x4b,0xe8,0xff,0xff,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc},
                   {0x81,0x7f,0x04,0xa4,0x5f,0x0e,0x05,0x75,0x02,0xeb,0xe8,0xe9,0x40,0xe8,0xff,0xff}},
};
#endif
/* graphics for the frame gen (addresses per version: GV(01.003.001, 01.002.001); only applied if the original matches):
 *   motion blur off (the blur spoils the generated frame), lighter shadows and volumetrics (GPU headroom
 *   so that the frame gen keeps the game's 30 FPS). Findings published by FPS Unlocker (leomars32012-cyber). */
static const struct fix_site MB_FIX[] = {
  {GB_MB_RVA0, 6, {0x8a,0x80,0x28,0x05,0x00,0x00}, {0x30,0xc0,0x90,0x90,0x90,0x90}},   /* motion blur: mov al,[rax+0x528] -> xor al,al */
  {GB_MB_RVA1, 6, {0x8a,0x80,0x28,0x05,0x00,0x00}, {0x30,0xc0,0x90,0x90,0x90,0x90}},   /* motion blur (2o) */
};
/* vignette (dark edges when driving/aiming): the 2 places found by FPS Unlocker. In HDR the darkening is
 * much more visible. "no_vignette=0" in LPZ's config leaves it as shipped. */
#if GB_HAS_VIGNETTE
static const struct fix_site VIG_FIX[] = {
  {0x00a722afu, 6, {0x0f,0x85,0xa3,0x00,0x00,0x00}, {0xe9,0xa4,0x00,0x00,0x00,0x90}},
  {0x00a724cdu, 6, {0x0f,0x85,0x30,0x01,0x00,0x00}, {0xe9,0x31,0x01,0x00,0x00,0x90}},
};
#endif
/* Performance mode (default; menu: Graphics): lighter shadows and volumetrics. Native: as shipped */
static const struct fix_site GFX_FIX[] = {
  {GV(0x3d1e2d8u, 0x3f74417u), 6, {0x8b,0x83,0x64,0x0c,0x00,0x00}, {0xb8,0x01,0x00,0x00,0x00,0x90}},   /* shadows: map tier 1 (1280) */
  {GV(0x3d1e06cu, 0x3f741b9u), 6, {0x8b,0x83,0xa8,0x0d,0x00,0x00}, {0x31,0xc0,0x90,0x90,0x90,0x90}},   /* volumetricos (raymarch) tier 0 */
  {GV(0x3d1e078u, 0x3f741c5u), 6, {0x8b,0x83,0xa4,0x0d,0x00,0x00}, {0x31,0xc0,0x90,0x90,0x90,0x90}},   /* volumetrics (light) tier 0 */
};
/* internal resolution: TAA2U::Update() becomes a "fixed scale" (18 bytes): mov eax,<scale>; mov [rdi+0x90],eax;
 * mov [rdi+0x94],eax; ret. The frame gen was made for 60% (2304x1296 with a 4K output). */
static struct fix_site g_res_fix = {GB_RES_FN, 18,
  {0xc4,0xe2,0x79,0x18,0x05,0x23,0x0c,0x99,0x03,0xc5,0xf8,0x13,0x87,0x90,0x00,0x00,0x00,0xc3}, {0}};
/* "res_pct=" in LPZ's config (menu: Render resolution). (RC23) the same rule as settings_load (menu_logic.h): no config, or a config
 * from before 2.0 (without cfg_rc18=1, which the migration moves to Recommended), = 55; in 2.0 the choice counts; outside 50..67 = 55. */
static int read_res_pct(void) {
  static const int RV[4] = {50, 55, 60, 67}; int v = read_cfg("res_pct", 55), b = 0;
  if (!read_cfg("cfg_rc18", 0) || v < 50 || v > 67) return 55;
  if (v > 60 && v < 67) v = 60;   /* above 60 only 67 ("Heavy") */
  for (int i = 1; i < 4; i++) if (abs(RV[i] - v) < abs(RV[b] - v)) b = i;
  return RV[b];
}
#ifdef LPZ_RES_TEST
/* (2.0, test) LIVE RESOLUTION: the original TAA2U::Update() reads the scale from a constant (0x9c7b9ec = 0.6667) with EVERY
 * update. Instead of a fixed scale only the address of the read changes: it now reads a float in LPZ's record
 * (CAVE_STATE + 0x40, inside the 0x80 bytes checked to be free), which the injector changes while the game runs. */
#define RES_LIVE_ADDR (CAVE_STATE + 0x40)
static int read_res_dyn(void) {
  int v = 1; FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "res_dyn=", 8)) v = atoi(l + 8); fclose(c); }
  return v == 1;
}
static void build_res_live(void) {
  int32_t rel = (int32_t)((RES_LIVE_ADDR - BASE) - (GB_RES_FN + 9));
  memcpy(g_res_fix.patch, g_res_fix.orig, 18); memcpy(g_res_fix.patch + 5, &rel, 4);
}
#endif
static int read_native_gfx(void) {   /* (30/11) default: graphics as shipped (many people already use other patches).
   * "gfx_leve=1" in LPZ's config turns lighter shadows and volumetrics on. (The old key graficos_nativos is ignored.) */
  int v = 1; FILE *c = fopen("/data/lpz/config.txt", "r");   /* default: on (GPU headroom for the frame gen); the menu turns it off */
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "gfx_leve=", 9)) v = atoi(l + 9); fclose(c); }
  return v == 0;
}
/* the distance to the game's 2/3 changes with every build: take the original bytes from the game when they really read that constant */
static void res_learn(pid_t pid) {
  uint8_t c[18]; uint32_t k = 0;
  if (kernel_proc_copyout(pid, BASE + GB_RES_FN, c, sizeof c) || !gb_res_shape(c)) return;   /* patched already, or another function */
  if (kernel_proc_copyout(pid, BASE + gb_res_k_rva(c), &k, 4) || k != 0x3f2aaaabu) { fprintf(g_log, "resolution: the constant at %#lx is not 2/3 (%08x)\n", (unsigned long)gb_res_k_rva(c), k); return; }
  memcpy(g_res_fix.orig, c, sizeof c); }
static void build_res_fix(int pct) {
  float f = pct / 100.0f; uint32_t b; memcpy(&b, &f, 4);
  static const uint8_t tail[13] = {0x89,0x87,0x90,0x00,0x00,0x00, 0x89,0x87,0x94,0x00,0x00,0x00, 0xc3};
  g_res_fix.patch[0] = 0xb8; memcpy(g_res_fix.patch + 1, &b, 4); memcpy(g_res_fix.patch + 5, tail, 13);
}
static void apply_fix_group(pid_t pid, const struct fix_site *s, int n, const char *name) {
  int orig = 1, done = 1; uint8_t cur[sizeof s->orig];   /* same size as the stored bytes (it was 10: the one with 18 overflowed) */
  for (int i = 0; i < n; i++) {
    if (s[i].len > sizeof cur) { fprintf(g_log, "%s: invalid size\n", name); return; }
    if (kernel_proc_copyout(pid, BASE + s[i].rva, cur, s[i].len)) { fprintf(g_log, "%s: read failed\n", name); return; }
    if (memcmp(cur, s[i].orig, s[i].len)) orig = 0;
    if (memcmp(cur, s[i].patch, s[i].len)) done = 0;
  }
  if (done) { fprintf(g_log, "%s: was already applied\n", name); return; }
  if (!orig) { fprintf(g_log, "%s: bytes other than expected, not applied\n", name); return; }
  int rc = 0;
  for (int i = 0; i < n && !rc; i++) {
    rc = write_code(pid, BASE + s[i].rva, s[i].patch, s[i].len);
    if (!rc && (kernel_proc_copyout(pid, BASE + s[i].rva, cur, s[i].len) || memcmp(cur, s[i].patch, s[i].len))) rc = -1;
  }
  fprintf(g_log, "%s: applied rc=%d\n", name, rc);
}
#include "../shared/gfx_extra.h"   /* (RC7) no_dark_edges, gfx_refl, gfx_bvh, gfx_softshadow (keys, default 0) */
static const struct fix_site PRO_FIX[] = {{GV(0x299b0d9u, 0x2afc2c9u), 3, {0xff,0x50,0x10}, {0x90,0x90,0x90}}};   /* (RC22) console_pro */
static void notify_fail(const char *msg) { FILE *w = fopen("/data/lpz/boot3_avisou", "w"); if (w) fclose(w); notify(msg); }
int main(void) {
  mkdir("/data/lpz", 0777);
  g_log = fopen("/data/lpz/LPZ_LOG.txt", "a"); if (!g_log) return 1;   /* (0036) a single log */
  setvbuf(g_log, NULL, _IONBF, 0);
  fprintf(g_log, "----- boot3 (patches at game start) -----\n");
  fprintf(g_log, "lpz framegen boot3 (game " GB_NAME "): waiting for the game to open\n");
  int pro = console_pro();   /* (RC22) */
  if (pro) { pro = read_cfg("pro", 1) != 0; fprintf(g_log, "console: PS5 Pro (pro=%d)\n", pro); }
  /* (0058) started by the launcher (mark boot3_quieto) with the game already opening (reopened quickly): tries to catch it anyway; the
   * heap check ("too late") prevents touching a game that is already loaded */
  if (find_game() > 0 && access("/data/lpz/boot3_quieto", F_OK)) { fprintf(g_log, "the game is already open: close it and run again\n"); fclose(g_log); notify("LPZ: close the game first, then load LPZ"); return 1; }
  if (find_game() > 0) fprintf(g_log, "(0058) the game is already opening: trying to catch its start\n");
#ifndef WAIT_FOREVER
  /* (0035) started again by the launcher after the game closed (or after the 10 min): waits silently */
  if (access("/data/lpz/boot3_quieto", F_OK)) notify("LPZ: ready. Start the game");
  else { remove("/data/lpz/boot3_quieto"); fprintf(g_log, "(again, no notification)\n"); }
#endif
  long start = ms_now(); pid_t pid = -1;
#ifdef WAIT_FOREVER
  for (;;) { pid = find_game(); if (pid > 0) break; usleep(2000); }   /* automatic mode: waits for the game forever */
#else
  /* (0070) issue #96 (KP when waking up with the game CLOSED, only the resident LPZ): the wait scanned the process list 1000 times
   * per second, also during rest mode. Now: no scan while the PS5 is suspending/suspended (250 ms pause), and after
   * 30 s without the game a scan every 2 ms (the game takes seconds to reach the heap; 2 ms still catches it easily) */
  lpz_power_open(g_log);
  static unsigned g_parar_n;   /* (51) checks the key every 64 rounds (~100 ms): the clock-based test missed it and the launcher gave up */
  while (ms_now() - start < 600000) {
    if (!lpz_power_ok()) { usleep(250000); continue; }
    pid = find_game(); if (pid > 0) break; usleep(ms_now() - start < 30000 ? 1000 : 2000);
    /* (49) the launcher found a new build on disk and is about to relaunch: this boot3 (of the old build) leaves before the game opens */
    if ((++g_parar_n & 63) == 0 && !access("/data/lpz/boot3_parar", F_OK)) { remove("/data/lpz/boot3_parar"); fprintf(g_log, "boot3: new build, leaving for the new launcher\n"); fclose(g_log); return 0; } }
#endif
  if (pid <= 0) { fprintf(g_log, "the game did not open in 10 min (the launcher starts it again)\n"); fclose(g_log); return 1; }   /* (0003) no notice: not an error */
  fprintf(g_log, "pid=%d found after %ld ms\n", pid, ms_now() - start);
  { FILE *v = fopen("/data/lpz/boot3_viu", "w"); if (v) fclose(v); }   /* (fork) tells the launcher that boot3 is alive and saw the game */
  int r = 0, tries = 0;
  for (; tries < 5000; tries++) {                       /* up to ~5 s of tries */
    if (game_leaving(pid)) { r = 0; break; }          /* (0008) the game closed halfway */
    int frozen = !kill(pid, SIGSTOP);
    r = try_patch(pid);
    if (frozen) kill(pid, SIGCONT);
    if (r != 0) break;
    usleep(1000);
  }
  fprintf(g_log, "result=%d tries=%d\n", r, tries);
  if (r == 0 && game_leaving(pid)) fprintf(g_log, "the game (pid=%d) closed before it was ready (%s)\n", pid, g_wait);
  if (r == 0 && !game_leaving(pid)) {   /* (fork) found but never ready: say so now, not after the launcher's 10 minutes */
    static const uint32_t A[] = {0, GB_HEAP_IMM, GB_REG_HOOK, GB_STUB_REG2, GB_STUB_ALLOC, GB_STUB_DMSIZE, GB_STUB_MAP, GB_FLIP_HOOK, GB_RES_FN};
    fprintf(g_log, "the game was found but never became ready: %s\n", g_wait);
    for (size_t i = 0; i < sizeof A / sizeof A[0]; i++) { uint8_t b[16] = {0}; int rc = kernel_proc_copyout(pid, BASE + A[i], b, sizeof b);
      fprintf(g_log, "  rva %#x rc=%d:", A[i], rc); for (int k = 0; k < 16; k++) fprintf(g_log, " %02x", b[k]); fprintf(g_log, "\n"); }
    char m[160]; snprintf(m, sizeof m, "LPZ: game found, but 60 FPS couldn't start (%s). Please send /data/lpz/LPZ_LOG.txt", g_wait); notify_fail(m);
  }
  if (r != 0 && !game_leaving(pid)) { int frozen = !kill(pid, SIGSTOP);         /* game fixes (from the unlocker) */
    if (pro && r == 1) apply_fix_group(pid, PRO_FIX, 1, "PS5 Pro: TAA2U instead of PSSR");   /* (RC22) */
#if GB_HAS_CLOSE_FIX
    apply_fix_group(pid, CLOSE_FIX, 1, "close_fix (closing the game)");
#else
    fprintf(g_log, "close_fix: game " GB_NAME " already ships fixed\n");
#endif
#if defined(LPZ_SKIP_INTRO) && LPZ_GAME == 1002
    apply_fix_group(pid, INTRO_FIX, 2, "skip the intro (test build)");
#endif
    if (vi_on("Weather fix") || vi_on("Weather fix Classic")) fprintf(g_log, "weather_fix: VI-Patch takes care of it (vipatch.txt): LPZ does not apply it\n");   /* (0038) */
    else if (read_weather_fix()) apply_fix_group(pid, WEATHER_FIX, 7, "weather_fix (weather)");
    else fprintf(g_log, "weather_fix: off (weather_fix=0 in the config)\n");
    apply_fix_group(pid, MB_FIX, 2, "motion blur");
#if GB_HAS_VIGNETTE
    if (vi_on("No Vignette")) fprintf(g_log, "vignette: VI-Patch takes care of it (No Vignette): LPZ does not apply it\n");   /* (0038) */
    else if (read_no_vignette()) apply_fix_group(pid, VIG_FIX, 2, "vignette (dark edges)");
    else fprintf(g_log, "vignette: as shipped (no_vignette=0)\n");
#else
    fprintf(g_log, "vignette: as shipped (no known address in " GB_NAME ")\n");
#endif
    if (read_native_gfx()) fprintf(g_log, "graphics: as shipped (gfx_leve=1 in the config turns light shadows and volumetrics on)\n");
    else apply_fix_group(pid, GFX_FIX, 3, "graphics (shadows, volumetrics)");
    gfx_extra_apply(pid);   /* (RC7) */
    int pct = read_res_pct(); res_learn(pid);
    if (g_saida == 1080) {   /* (1080p, always native and SDR only) % of 1920x1080: the same render size as in 4K would be Render
                              * resolution x 2 (60% = 2304x1296 > 1080p), so it stays 100% (1920x1080) unless res_1080 is set */
      /* (06/12) the TAA2U scale applies to the size of the game's screen buffers (the maximum size function, 0x62eade0, multiplies by it). Measured on the console: SDR native 1080p, 50% = targets of 960x540 (buffers 1920x1080); HDR, where the buffers are always 4K, 90% = 3456x1944 (HDR overflowed the video memory pool). That is why HDR does not use native (see apply_saida); in native (SDR only) the percentage is of the output. */
      int p = read_cfg("res_1080", -1); if (p < 50 || p > 100) { p = pct * 2; if (p > 100) p = 100; }
      fprintf(g_log, "internal resolution (native 1080p): %d%% = %dx%d\n", p, 1920 * p / 100, 1080 * p / 100);
      build_res_fix(p); apply_fix_group(pid, &g_res_fix, 1, "internal resolution (TAA2U)");
    } else if (g_saida == 1440) {   /* (1440p) the scene scale also goes through apply_fix_group (bytes checked, VI-Patch respected) */
      int p;
      if (g_nativo) {   /* native: res_1440 = % of the 2560x1440 output (50..100); without it, the same render size as in 4K:
                         * Render resolution x 1.5 (60% = 2304x1296; thegl0w p29: 1.0 + frame gen left the game at 36.7 ms) */
        p = read_cfg("res_1440", -1); if (p < 50 || p > 100) { p = pct * 3 / 2; if (p > 100) p = 100; }   /* % of the output (see 1080p) */
        fprintf(g_log, "internal resolution (native 1440p): %d%% = %dx%d\n", p, 2560 * p / 100, 1440 * p / 100);
      } else {          /* (06/12) only the 1440p swapchain (HDR or nativo=0): the game's final screen is 4K and mihawk uses the 4K pipes,
                         * which need a scene of 2304x1296 at most. The 4K Render resolution stays (res_1440 below 2/3 counts) */
        p = read_cfg("res_1440", -1);
        if (p < 50 || p >= 67) p = pct;
        fprintf(g_log, "internal resolution (1440p output, 4K screen): %d%% of 4K = %dx%d\n", p, 3840 * p / 100, 2160 * p / 100);
      }
      if (p) { build_res_fix(p); apply_fix_group(pid, &g_res_fix, 1, "internal resolution (TAA2U)"); }
    } else {
    /* (0046) "1080p" in VI-Patch: LPZ used to leave the resolution to it, but the game stayed at 2560x1440 (the default, 1440p)
     * and the frame gen refused ("unexpected textures"; base PS5, fw 11.00). LPZ has priority (user, 03/12): it applies
     * its resolution (60% by default) even with 1080p on; if VI-Patch already changed the same place, apply_fix_group
     * sees the different bytes and does not write (it is in the log). */
    if (vi_on("1080p")) fprintf(g_log, "internal resolution: %d%% (VI-Patch has 1080p on: LPZ has priority)\n", pct);
    else fprintf(g_log, "internal resolution: %d%%\n", pct);
    /* (10/12, test "native 67%") with /data/lpz/nativa_on TAA2U stays as shipped (2/3, the factory value): only to see if the game
     * starts with LPZ's memory. The frame gen refuses by itself (unexpected textures). Without the file nothing changes. */
#ifdef LPZ_TEST_CODE   /* (RC21d) test file: only in the test build */
    if (!access("/data/lpz/nativa_on", F_OK)) fprintf(g_log, "NATIVE TEST: internal resolution as shipped (67%%), TAA2U not patched\n");
    else
#endif
    { build_res_fix(pct);
    apply_fix_group(pid, &g_res_fix, 1, "internal resolution (TAA2U)"); }
    }
    if (frozen) kill(pid, SIGCONT); }
#if GB_IMPORTS_BY_NAME
  if (r == 1) { int k = 0; long t0 = ms_now(); while (!(k = imports_by_name(pid)) && ms_now() - t0 < 20000 && find_game() == pid) usleep(2000);
    fprintf(g_log, "memory functions by name: %d after %ld ms\n", k, ms_now() - t0);
    if (k != 1 && !game_leaving(pid)) { fclose(g_log); notify_fail("LPZ: 60 FPS couldn't start (memory functions not found). The game runs at 30 FPS"); return 1; } }
#endif
  if (r != 1) fclose(g_log);
  if (r == 1 && g_saida == 1080) notify("LPZ: game detected, 1080p output. 60 FPS turns on by itself after loading");
  else if (r == 1 && g_saida == 1440) notify(g_nativo ? "LPZ: game detected, native 1440p. 60 FPS turns on by itself after loading"
                                                 : "LPZ: game detected, 1440p output. 60 FPS turns on by itself after loading");
  else if (r == 1 && g_claim == RATE_FOREIGN) notify("LPZ: Leonida's 60/40 FPS was faster. Set Frame Rate to 30 in the LEONIDA tab and restart the game");
  else if (r == 1) notify("LPZ: game detected. 60 FPS turns on by itself after loading - just play");   /* (0042) */
  else if (r == -2) notify_fail("LPZ: game reopened too fast for 60 FPS. Close it, wait 2 s, open again");   /* (0059) */
  else if (r != 0 && r != -8 && r != -9) notify_fail("LPZ: 60 FPS couldn't start. Restart the game to try again");   /* -8/-9 already gave a notice; 0 = the game closed */
  if (r == 1) { watch_start(pid); fclose(g_log); }
  return r == 1 ? 0 : 1;
}
