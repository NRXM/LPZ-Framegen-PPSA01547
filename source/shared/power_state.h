/* (0070) rest mode is coming: the system's event flags SceSystemStateMgrInfo / SceSystemStateMgrStatus tell
 * when the PS5 starts to suspend. Mechanism and mask of PR #95 (melon0918, github.com/Lilpez/LPZ-Framegen/pull/95):
 * "working" = state 1000 and none of the bits 0x200000|0x400|0x200|0x100 in the status. Tested by them on a Slim with FW 12.00.
 * Our difference: FAILS OPEN. If the flags do not open or cannot be read (another firmware), lpz_power_ok() answers 1 (as before
 * 0070) and LPZ goes on as usual; the log says once what opened. */
#ifndef LPZ_POWER_STATE_H
#define LPZ_POWER_STATE_H
#include <stdint.h>
#include <stdio.h>
typedef intptr_t lpz_ef_t;
int sceKernelOpenEventFlag(lpz_ef_t *ef, const char *name);
int sceKernelPollEventFlag(lpz_ef_t ef, uint64_t bits, unsigned mode, uint64_t *result);
int sceKernelCloseEventFlag(lpz_ef_t ef);

static lpz_ef_t g_pw_ef[2]; static int g_pw_open;   /* 3 = both opened */
static void lpz_power_open(FILE *log) {
  static const char *const names[2] = {"SceSystemStateMgrInfo", "SceSystemStateMgrStatus"};
  int rc[2];
  for (int i = 0; i < 2; i++) { rc[i] = sceKernelOpenEventFlag(&g_pw_ef[i], names[i]); if (!rc[i]) g_pw_open |= 1 << i; }
  if (log) fprintf(log, "rest mode: system flags info=%#x status=%#x (%s)\n", (unsigned)rc[0], (unsigned)rc[1],
                   g_pw_open == 3 ? "LPZ switches itself off before the PS5 suspends" : "did not open: going on as before");
}
/* (0073) false notice: the masks came from two consoles (FW 12.00 and 13.60). On a console where those bits are on
 * while playing, LPZ stood still forever (boot3 not finding the game, frame gen and menu paused: "the menu does not open" in v1.3.5).
 * Two safeguards: (1) a "suspending" only counts after the system was seen in its normal state at least once; if the first reads
 * already say suspending, this firmware means something else by them and the signal is turned off (as before 0070).
 * (2) lpz_power_false_alarm(): the injector calls it when the game did NOT freeze within 3 s after the notice; the bits that are on at that
 * moment are ignored from then on (and, if the state is not 1000, the whole signal is turned off). */
#define LPZ_PW_MASK (UINT64_C(0x200000) | UINT64_C(0x80000) | UINT64_C(0x40000) | UINT64_C(0x400) | UINT64_C(0x200) | UINT64_C(0x100))
static uint64_t g_pw_ign, g_pw_last[2]; static int g_pw_seen_ok, g_pw_bad0, g_pw_off;   /* g_pw_off: 1 = turned off because of an odd read */
static int lpz_power_read(uint64_t v[2]) {
  for (int i = 0; i < 2; i++) {
    v[i] = 0; int rc = sceKernelPollEventFlag(g_pw_ef[i], UINT64_MAX, 2u, &v[i]);
    if (rc && !(i == 1 && (uint32_t)rc == 0x80020010u)) return -1;   /* status without any bit = EBUSY = 0; another error: unknown */
    if (rc) v[i] = 0;
  }
  g_pw_last[0] = v[0]; g_pw_last[1] = v[1]; return 0;
}
/* 1 = working (or unknown), 0 = suspend starting/in progress */
static int lpz_power_ok(void) {
  if (g_pw_open != 3) return 1;
  uint64_t v[2];
  if (lpz_power_read(v)) return 1;
  /* (0071) trace of test4 on FW 13.60: the status turns on 0x40000 and then 0x80000 about 130 ms BEFORE the PS5 freezes the game;
   * 0x200000 (the mask of PR #95) only shows up 20 ms AFTER the freeze, too late. The first two go into the mask */
  if ((uint16_t)v[0] == 1000 && !(v[1] & LPZ_PW_MASK & ~g_pw_ign)) { g_pw_seen_ok = 1; return 1; }
  if (!g_pw_seen_ok) { if (++g_pw_bad0 >= 8) { g_pw_open = 0; g_pw_off = 1; } return 1; }   /* (0073) safeguard 1 */
  return 0;
}
static uint64_t lpz_power_false_alarm(void) {   /* (0073) safeguard 2: returns the bits that are ignored from now on */
  uint64_t v[2]; if (g_pw_open != 3 || lpz_power_read(v)) return 0;
  if ((uint16_t)v[0] != 1000) { g_pw_open = 0; g_pw_off = 1; return 0; }
  uint64_t b = v[1] & LPZ_PW_MASK & ~g_pw_ign; g_pw_ign |= b;
  if (!b) { g_pw_open = 0; g_pw_off = 1; }
  return b;
}
#endif
