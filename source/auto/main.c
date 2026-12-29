/* Menoli auto - resident launcher of the frame generation.
 * It stays running: starts boot3 (waits for the game to open and applies heap + 3rd buffer at game start) and,
 * once the 3rd buffer is registered, starts MihawkGen (on until the game closes).
 * A single elf: boot3 and MihawkGen are embedded here (.incbin) and sent from memory to the local loader
 * (127.0.0.1:9021). Nothing has to stay in /data/lpz/bin. */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <signal.h>
#include <ps5/kernel.h>
#include "../shared/lpz_notify.h"
#include "../shared/game_build.h"
#include "../shared/power_state.h"   /* (0070) rest mode */
typedef struct { uint32_t app_id; uint64_t u1; uint32_t app_type; char title_id[10]; char u2[0x3c]; } app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);
#include "../shared/rest_trace.h"   /* (0071) rest mode trace, test builds only */
static void notify(const char *msg) {
  lpz_notify(msg);
}
static pid_t find_game(void) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}; size_t sz = 0; pid_t found = -1;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
  void *buf = malloc(sz); if (!buf || sysctl(mib, 4, buf, &sz, NULL, 0)) return -1;
  for (char *p = buf; p < (char *)buf + sz;) { struct kinfo_proc *ki = (struct kinfo_proc *)p; p += ki->ki_structsize;
    app_info_t ai; memset(&ai, 0, sizeof ai);
    if (!sceKernelGetAppInfo(ki->ki_pid, &ai) && !strcmp(ki->ki_comm, "eboot.bin") && gb_app_ok(&ai, sizeof ai)) { found = ki->ki_pid; break; } }
  free(buf); return found;
}
/* (fork) the game is only recognised by its title ID: while waiting, write every other running eboot.bin to the log once, so a game that
 * starts under an ID LPZ does not know (or whose ID cannot be read) no longer goes unnoticed */
static void logf2(const char *msg);
static void log_other_titles(void) {
  static char seen[16][24]; static int n;
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}; size_t sz = 0;
  if (n >= 16 || sysctl(mib, 4, NULL, &sz, NULL, 0)) return;
  sz += 16 * 1024; char *buf = malloc(sz); if (!buf) return;
  if (!sysctl(mib, 4, buf, &sz, NULL, 0)) for (char *p = buf; p < buf + sz && n < 16;) { struct kinfo_proc *ki = (struct kinfo_proc *)p; if (ki->ki_structsize <= 0) break; p += ki->ki_structsize;
    if (strcmp(ki->ki_comm, "eboot.bin")) continue;
    app_info_t ai; memset(&ai, 0, sizeof ai); int rc = sceKernelGetAppInfo(ki->ki_pid, &ai);
    if (!rc && gb_app_ok(&ai, sizeof ai)) continue;
    char t[24]; if (rc) snprintf(t, sizeof t, "rc=%#x", (unsigned)rc); else snprintf(t, sizeof t, "%.4s%.10s", (const char *)&ai.app_type, ai.title_id);   /* "PPSA" + digits, see gb_app_ok */
    int old = 0; for (int i = 0; i < n; i++) old |= !strcmp(seen[i], t); if (old) continue;
    strcpy(seen[n++], t); char l[128]; snprintf(l, sizeof l, "another eboot.bin is open (not LPZ's game): pid=%d title=%s", ki->ki_pid, t); logf2(l);
    if (rc) snprintf(l, sizeof l, "LPZ: a game started, but its title ID can't be read (%s)", t); else snprintf(l, sizeof l, "LPZ: %s started. It is not a game LPZ supports", t);
    if (rc || !strncmp(t, "PPSA", 4)) notify(l); }
  free(buf);
}
static intptr_t sym(pid_t pid, const char *lib, const char *name) {
  uint32_t h = 0; if (kernel_dynlib_handle(pid, lib, &h)) return 0; return kernel_dynlib_dlsym(pid, h, name);
}
#define BASE 0x400000
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
static FILE *g_log;
static void logf2(const char *msg) { if (g_log) { fprintf(g_log, "[launcher] %s\n", msg); fflush(g_log); } }
/* the two embedded payloads (paths given by the build: -DBOOT3_ELF / -DMIHAWK_ELF) */
#define STR2(x) #x
#define STR(x) STR2(x)
#define EMBED(name, file) __asm__(".section .rodata\n.balign 16\n.global " #name "\n" #name ":\n.incbin \"" file "\"\n" \
  ".global " #name "_end\n" #name "_end:\n.previous\n"); extern const unsigned char name[], name##_end[];
EMBED(elf_boot3, STR(BOOT3_ELF))
EMBED(elf_mihawk, STR(MIHAWK_ELF))
/* sends an ELF (from memory) to the local loader (elfldr) */
static int launch(const unsigned char *p, const unsigned char *end) {
  int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) return -2;
  struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(9021); a.sin_addr.s_addr = htonl(0x7f000001);
  if (connect(s, (struct sockaddr *)&a, sizeof a)) { close(s); return -3; }
  int rc = 0;
  while (p < end) { size_t n = end - p > 65536 ? 65536 : (size_t)(end - p); ssize_t w = write(s, p, n); if (w <= 0) { rc = -4; break; } p += w; }
  close(s); return rc;
}
/* (0058) the loader (9021) sometimes refuses at first (seen on the console: "frame gen started rc=-3" and the game stayed at 30):
 * tries again for up to `secs` seconds while `pid` (if > 0) stays open */
static int launch_retry(const unsigned char *p, const unsigned char *end, int secs, pid_t pid) {
  int r = launch(p, end);
  for (int i = 0; r && i < secs * 2 && (pid <= 0 || find_game() == pid); i++) { usleep(500000); r = launch(p, end); }
  return r;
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
/* (0051) the game is suspended (rest mode): stat SSTOP or P_STOPPED, like game_state in the injector */
static int game_suspended(pid_t pid) {
  if (pid <= 0) return 0;
  static union { struct kinfo_proc ki; char raw[4096]; } u; size_t sz = sizeof u;
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
  if (sysctl(mib, 4, &u, &sz, NULL, 0)) return 0;
  if (sz < __builtin_offsetof(struct kinfo_proc, ki_stat) + 1) return 0;
  return u.ki.ki_stat == 4 /* SSTOP */ || (u.ki.ki_flag & (0x20000 | 0x40000 | 0x80000)) /* P_STOPPED */;
}
/* state of the 3rd-buffer routine (boot3): 2 = ready, 3 = game in HDR (nothing added; frame gen does not run in HDR yet) */
static uint32_t third_buffer_state(pid_t pid) {
  if (game_leaving(pid)) return 0;   /* (0008) */
  uint32_t st = 0; kernel_proc_copyout(pid, BASE + GB_CAVE_STATE, &st, 4); return st;
}
/* is the unlocker (FPS Unlocker: FPS 30, resolution, shadows, volumetrics, motion blur, fixes) already running? */
static int unlocker_running(void) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}; size_t sz = 0; int found = 0;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return 0;
  void *buf = malloc(sz); if (!buf || sysctl(mib, 4, buf, &sz, NULL, 0)) { free(buf); return 0; }
  for (char *p = buf; p < (char *)buf + sz;) { struct kinfo_proc *ki = (struct kinfo_proc *)p; p += ki->ki_structsize;
    if (strstr(ki->ki_comm, "gtavi_fps") || strstr(ki->ki_comm, "unlockfps")) { found = 1; break; } }
  free(buf); return found;
}
#include <time.h>
#include <sys/time.h>
#define NO_LSFG
#include "../mihawk/state.h"
#include "../mihawk/menu_logic.h"   /* the same menu as in the game, for the page */
#define WEB_IN_GAME 0
#include "../mihawk/web_menu.h"   /* (v1.2.1) http://<PS5 IP>:7979 with the game closed: writes to the config */
/* (fix 0001) the version check uses libSceHttp2/libSceSsl, and with them the launcher did not start on FW 11.60
 * (not even the 1st notification). Off by default: only built in with -DLPZ_UPDATE_CHECK (and -lSceHttp2 -lSceSsl). */
#include "../shared/lpz_logs.h"   /* (RC21d) /data/lpz/logs */
#ifdef LPZ_UPDATE_CHECK
#include "update_check.h"
#endif   /* (v1.2.1) notice about a new version (only a notice) */
static void web_before(void) {
  g_has_lsfg = access("/data/lpz/lossless.pack", R_OK) == 0; settings_load();   /* (RC21f) the pack first: settings_load may save */
  FILE *f = fopen("/data/lpz/id.txt", "r"); if (f) { if (fgets(g_player_id, sizeof g_player_id, f)) g_player_id[strcspn(g_player_id, "\r\n")] = 0; fclose(f); }
}
static void web_after(void) {
  if (g_report_req) { g_report_req = 0; snprintf(g_msg, sizeof g_msg, "  Reports are sent while the game runs"); }
  g_modo_saved = g_set.modo; settings_save();
}
/* (v1.2.1) first run of a new version: old test/diagnostic files in /data/lpz change the behavior
 * (no vsync, Guard stopped in HDR, recordings...) and a config of an old version may hold values that break (65/67%,
 * "MihawkGen without Guard", test vector stage). Deletes the test files and writes the corrected config. */
static void upgrade_clean(void) {
  char v[32] = ""; FILE *f = fopen("/data/lpz/version.txt", "r");
  if (f) { if (fgets(v, sizeof v, f)) v[strcspn(v, "\r\n")] = 0; fclose(f); }
  if (!strcmp(v, LPZ_VERSION)) return;
  static const char *const junk[] = {"/data/lpz/sem_vsync", "/data/lpz/hdr_sem_guard", "/data/lpz/quadro_extra", "/data/lpz/gravar",
    "/data/lpz/capturar", "/data/lpz/diag_texturas", "/data/lpz/ib_em_teste", "/data/lpz/modo_em_teste", "/data/lpz/update.txt"};
  int n = 0; for (size_t i = 0; i < sizeof junk / sizeof junk[0]; i++) if (!remove(junk[i])) n++;
  if (!access("/data/lpz/config.txt", F_OK)) {
    g_has_lsfg = access("/data/lpz/lossless.pack", R_OK) == 0;   /* (0067) without this, Lossless + Guard turned into MihawkGen with every new version */
    settings_load();                                   /* (already corrects: resolution up to 60%, mode without Guard -> default) */
    if (!strncmp(v, "v1.3.4", 6) && g_saida == -1) g_saida = 0;   /* (0068) Auto was the default of v1.3.4: back to 4K (map and phone
                                                                   * wrong in native 1080p/1440p, issue #98); who picks Auto afterwards keeps it */
    g_ib = 0; g_vg_stage = 2; g_hdr_guard = 1; g_set.fluxo = 0;
    g_modo_saved = g_set.modo; g_fluxo_saved = 0; settings_save();
  }
  f = fopen("/data/lpz/version.txt", "w"); if (f) { fprintf(f, "%s\n", LPZ_VERSION); fclose(f); }
  char line[120]; snprintf(line, sizeof line, "updated from %s to %s: %d test files deleted, config revised", v[0] ? v : "old version", LPZ_VERSION, n); logf2(line);
}
static int g_web_want = 1;   /* the injector has the port while it runs */
/* (fix 0002, idea by thegl0w) one LPZ at a time: the running launcher stamps /data/lpz/auto.pid with its pid,
 * the console's boot time and the current time, every 5 s. A second launcher that finds a recent stamp (under 15 s) of the
 * same boot leaves without touching anything. (Checking by process name does not work on the console.) */
static long boot_time(void) {
  int mib[2] = {CTL_KERN, KERN_BOOTTIME}; struct timeval tv; size_t sz = sizeof tv;
  return sysctl(mib, 2, &tv, &sz, NULL, 0) ? 0 : (long)tv.tv_sec;
}
static void heartbeat(void) {   /* at most every 5 s: a file of ~40 bytes */
  static long last; long now = (long)time(NULL); if (last && now - last < 5) return;
  if (!lpz_power_ok()) return;   /* (0070) PS5 suspending/suspended (also with the game closed, issue #96): nothing to disk */
  /* (0051) issues #83/#90: while the game is suspended (rest mode) nothing is written to disk; the stamp returns when the game runs.
   * (A 2nd launcher is only loaded with the console awake; an old stamp until then is normal) */
  { pid_t g = find_game(); if (g > 0 && game_suspended(g)) return; }
  last = now;
  FILE *pf = fopen("/data/lpz/auto.pid", "w"); if (pf) { fprintf(pf, "%d %ld %ld\n", getpid(), boot_time(), now); fclose(pf); }
}
/* (0042) boot3 already gave the reason (another mod, VI-Patch): the launcher does not repeat a generic notice */
static int boot3_warned(void) { FILE *w = fopen("/data/lpz/boot3_avisou", "r"); if (!w) return 0; fclose(w); remove("/data/lpz/boot3_avisou"); return 1; }
static int another_launcher(void) {
  FILE *pf = fopen("/data/lpz/auto.pid", "r"); int op = 0; long ob = 0, ot = 0;
  if (pf) { if (fscanf(pf, "%d %ld %ld", &op, &ob, &ot) != 3) op = 0; fclose(pf); }
  long now = (long)time(NULL);
  if (op > 0 && op != getpid() && ob && ob == boot_time() && now - ot >= 0 && now - ot < 15) return 1;
  heartbeat(); return 0;
}
static void idle(int secs) {   /* waits while serving the page */
  time_t end = time(NULL) + secs;
  for (;;) { time_t now = time(NULL); heartbeat(); if (now >= end) return;
    if (!lpz_power_ok()) { if (g_web >= 0) web_close(); sleep(1); continue; }   /* (0070) rest mode: port 7979 closed */
    if (g_web_want && g_web < 0) web_open();
    if (g_web >= 0) web_poll(1000); else sleep(1); }
}
/* (49) NEW BUILD WITHOUT A RESTART: the launcher stays resident with the frame gen embedded and never read the file again; installing
 * with the game closed changed nothing until the PS5 restarted (12/12: build 48 installed, every session ran 47). At the start of each
 * cycle (game closed) it compares size+date of the installed elf with those at launch; changed: reads the file, closes the page, releases
 * auto.pid and sends the new elf to the loader (9021); worked -> this launcher leaves and the new one takes over. Failed -> the old one goes on. */
#define SELF_ELF "/data/pldmgr/payloads/local/lpz-framegen/lpz_framegen.elf"
static struct stat g_self0; static int g_self_ok;
static void self_mark(void) { g_self_ok = stat(SELF_ELF, &g_self0) == 0; }
static int g_self_skip;
static int self_changed(void) { struct stat st; return !g_self_skip && g_self_ok && !stat(SELF_ELF, &st) && (st.st_size != g_self0.st_size || st.st_mtime != g_self0.st_mtime); }
static void self_update(void) {
  struct stat st; if (!g_self_ok || stat(SELF_ELF, &st) || (st.st_size == g_self0.st_size && st.st_mtime == g_self0.st_mtime)) return;
  if (st.st_size < 4096 || st.st_size > 64 * 1024 * 1024) return;
  sleep(2); struct stat s2; if (stat(SELF_ELF, &s2) || s2.st_size != st.st_size) return;   /* still being copied */
  unsigned char *b = malloc((size_t)st.st_size); FILE *e = b ? fopen(SELF_ELF, "rb") : NULL;
  size_t n = e ? fread(b, 1, (size_t)st.st_size, e) : 0; if (e) fclose(e);
  if (n != (size_t)st.st_size || memcmp(b, "\x7f" "ELF", 4)) { free(b); logf2("new build on disk: read failed, keeping the current one"); return; }
  char l[160]; snprintf(l, sizeof l, "new build on disk (%ld bytes): relaunching the launcher with it", (long)st.st_size); logf2(l);
  if (g_web >= 0) web_close();
  remove("/data/lpz/auto.pid");
  int r = launch(b, b + n); free(b);
  if (r) { snprintf(l, sizeof l, "new build: the loader refused it rc=%d, keeping the current one", r); logf2(l); g_self0 = st; return; }
  logf2("new build: sent, this launcher exits"); _exit(0);
}
#include "pm_update.h"   /* automatic update through PS5 Payload Manager */
/* asks boot3, which waits for the game, to leave (up to 10 s): 1 = no boot3 waits any more */
static int boot3_stop(void) {
  FILE *q = fopen("/data/lpz/boot3_parar", "w"); if (q) fclose(q);
  for (int w = 0; w < 100 && !access("/data/lpz/boot3_parar", F_OK); w++) usleep(100000);
  if (access("/data/lpz/boot3_parar", F_OK)) return 1;
  remove("/data/lpz/boot3_parar"); return 0;
}
/* a newer version is stored: starts it and leaves. Returns only if that failed or the game opened meanwhile */
static void pm_restart(void) {
  char l[160]; if (find_game() > 0) return;
  snprintf(l, sizeof l, "auto update: restarting with %s", g_pm_ver); logf2(l);
  if (g_web >= 0) web_close();
  remove("/data/lpz/auto.pid");
  if (pm_launch()) { logf2("auto update: new version started, this launcher exits"); _exit(0); }
  notify("LPZ: the update is stored and starts after the next PS5 restart");
}
int main(void) {
  mkdir("/data/lpz", 0777);
  /* (0002) before opening the log: auto.txt belongs to the launcher that already runs */
  if (another_launcher()) { notify("LPZ is already running. To load another version, restart the PS5"); return 1; }
  /* (0036) one log: launcher, boot3 and frame gen write to /data/lpz/LPZ_LOG.txt (each opens it with "a", unbuffered, one
   * line per write). The one of the previous load becomes LPZ_LOG_prev.txt (after a kernel panic the crash is in it). The old
   * separate files are removed so that nobody sends an outdated log. */
  remove("/data/lpz/LPZ_LOG_prev.txt"); rename("/data/lpz/LPZ_LOG.txt", "/data/lpz/LPZ_LOG_prev.txt");
  { static const char *const old[] = {"/data/lpz/auto.txt", "/data/lpz/auto_prev.txt", "/data/lpz/boot3.txt",
                                      "/data/lpz/mihawk.txt", "/data/lpz/mihawk_prev.txt"};
    for (size_t i = 0; i < sizeof old / sizeof *old; i++) remove(old[i]); }
  g_log = fopen("/data/lpz/LPZ_LOG.txt", "a");   /* (0040) "a": boot3 and the frame gen write to the same file; with "w" the launcher wrote over them */
  if (g_log) { uint32_t fw = kernel_get_fw_version(); char id[16] = "-";
    FILE *fi = fopen("/data/lpz/id.txt", "r"); if (fi) { if (fgets(id, sizeof id, fi)) id[strcspn(id, "\r\n")] = 0; fclose(fi); }
    setvbuf(g_log, NULL, _IONBF, 0); int lk = lpz_logs_link();
    fprintf(g_log, "===== LPZ Framegen " LPZ_VERSION " | fw %x.%02x | ID %s | launcher, boot3 and frame gen in this file =====\n",
            (fw >> 24) & 0xff, (fw >> 16) & 0xff, id);
    if (lk != 1) fprintf(g_log, "logs: %s\n", lk == 2 ? "symbolic link" : "no link in /data/lpz/logs"); }
  logf2("lpz framegen auto: resident");
  logf2("step 1: update cleanup");
  upgrade_clean();
  logf2("step 2: looking for another unlocker");
  /* what the frame gen needs from FPS Unlocker is now part of LPZ itself (boot3). If the unlocker runs too,
   * it may unlock the FPS (its default is fps=60) and fight over the same fixes: give a notice. */
  if (unlocker_running()) { logf2("warning: FPS Unlocker is running too (not needed)"); notify("LPZ: the FPS Unlocker is not needed - remove it from autoload"); }
  logf2("step 3: opening the page (port 7979)");
  { int wo = web_open(); char l3[64]; snprintf(l3, sizeof l3, "step 3: page rc=%d", wo); logf2(l3); }
  logf2("step 4: looking up the IP");
  { char ip[32] = "", m[160]; for (int i = 0; i < 10 && !web_ip(ip, sizeof ip); i++) { heartbeat(); sleep(1); }   /* (the network can take a while at boot) */
    { char l5[80]; snprintf(l5, sizeof l5, "step 5: IP=%s, sending the notification", ip[0] ? ip : "(none)"); logf2(l5); }
    if (ip[0]) snprintf(m, sizeof m, "LPZ " LPZ_VERSION " ready - open the game (settings: http://%s:%d)", ip, WEB_PORT); else snprintf(m, sizeof m, "LPZ " LPZ_VERSION " ready - open the game");   /* (0042) */
    notify(m); }
#ifdef LPZ_UPDATE_CHECK
  logf2("step 6: version check");
  update_check_start();
#endif
  lpz_power_open(NULL); logf2(g_pw_open == 3 ? "rest mode: system flags open (0070)" : "rest mode: the system flags did not open, going on as before (0070)"); lpz_rest_trace_start();   /* (0070) */
  self_mark(); pm_start();
  logf2("step 7: entering the game cycle");
  remove("/data/lpz/boot3_quieto");   /* (0035) the 1st wait gives a notice ("ready"); the next ones do not */
  pid_t last_pid = -1;   /* (0058) the game of the previous cycle */
  for (int ciclo = 1; ; ciclo++) {
    char line[200];
    /* (RC21d) over 3 MB: cut inside the file itself (start + last 1 MB); the previous session is never pushed out */
    lpz_log_trim();
    /* 1. no game: starts boot3 (it waits for the game forever) */
    if (ciclo == 1) { if (find_game() > 0) { logf2("the game was already open when LPZ was loaded: waiting for it to close"); notify("LPZ: the game is already open. Close it and start it again"); }
      while (find_game() > 0) idle(2); }   /* (if it started with the game open, it waits for it to close) */
    else {   /* (0035) the game has just closed: the system is still tearing it down. No new payload and no notification
              * meanwhile. (0058) 3 s in a row without the game are enough (it was 10: reopening quickly left the player without LPZ,
              * boot3 found the game already open); and if the game opens again meanwhile (another pid), boot3 goes at once to catch the start */
      /* (0059) on the console: reopening within ~2 s boot3 still came too late (game heap already created). Now: the old process
       * is gone from the list -> half a second -> boot3 is already waiting (it watches every 1 ms) */
      /* (0061) crash when closing the game on the console with 0059 (cause not proven: the log did not reach the disk). Waits again for
       * the system to tear the game down (5 s in a row without it), looking every 0.1 s: if the game opens again meanwhile, boot3 goes
       * at once (then no teardown is in progress any more) */
      for (int quiet = 0; quiet < 50; ) { pid_t g = find_game(); if (g > 0 && g != last_pid && !game_leaving(g)) break;
        quiet = g > 0 ? 0 : quiet + 1; usleep(100000); }
    }
    g_self_skip = 0; self_update();   /* (49) game closed: new build installed? */
    if (g_pm_ready) pm_restart();
    { FILE *q = fopen("/data/lpz/boot3_quieto", "w"); if (q) fclose(q); }   /* (0042) boot3 always silent about "ready": the notice comes from the launcher */
    remove("/data/lpz/boot3_avisou");                                       /* (0042) mark of a failure already reported: only valid for this cycle */
    remove("/data/lpz/boot3_viu");
    int r = launch_retry(elf_boot3, elf_boot3_end, 10, -1);   /* (0058) */
    { static int told; if (r && !told) { told = 1; char m[128]; snprintf(m, sizeof m, "LPZ: can't reach the payload loader on port 9021 (%d). Is elfldr running?", r); notify(m); } }
    snprintf(line, sizeof line, "cycle %d: boot3 started rc=%d", ciclo, r); logf2(line);
    if (r) { if (find_game() > 0) last_pid = find_game(); idle(10); continue; }
    /* 2. waits for the game to open and for the 3rd buffer to be registered */
    pid_t pid = -1;
    last_pid = -1;
    /* (fix 0003) boot3 gives up after 10 min without the game (it watches every 1 ms); without it nobody prepares the game:
     * starts it again right after it leaves (601 s), until the game opens */
    { time_t t0 = time(NULL);
      for (;;) { pid = find_game(); if (pid > 0) break; if (lpz_power_ok()) log_other_titles(); idle(1);
        if (self_changed()) {   /* (49) new build installed while boot3 already waits: asks it to leave (up to 3 s) and relaunches */
          { struct stat s1, s2; if (stat(SELF_ELF, &s1)) continue; sleep(3);   /* (51e) still being copied over FTP: waits until it stops changing before telling boot3 to leave */
            if (stat(SELF_ELF, &s2) || s1.st_size != s2.st_size || s1.st_mtime != s2.st_mtime) continue; }
          FILE *q = fopen("/data/lpz/boot3_parar", "w"); if (q) fclose(q);
          for (int w = 0; w < 100 && !access("/data/lpz/boot3_parar", F_OK); w++) usleep(100000);   /* (51) up to 10 s */
          if (access("/data/lpz/boot3_parar", F_OK) || find_game() <= 0) { if (!access("/data/lpz/boot3_parar", F_OK)) { remove("/data/lpz/boot3_parar"); logf2("new build: the old boot3 did not answer (no key), relaunching anyway"); } self_update(); g_self_skip = 1; }
        }
        if (g_pm_ready && lpz_power_ok()) {   /* automatic update: boot3 leaves first, then the new version starts */
          { char m[128]; snprintf(m, sizeof m, "LPZ: updating to %s. Please wait a moment before you open the game", g_pm_ver); notify(m); }
          if (boot3_stop()) { pm_restart();   /* still here: it failed or the game is opening. boot3 has to wait again at once */
            r = launch(elf_boot3, elf_boot3_end); t0 = time(NULL); snprintf(line, sizeof line, "cycle %d: boot3 started again rc=%d", ciclo, r); logf2(line); }
          else { g_pm_ready = 0; logf2("auto update: boot3 did not answer, the new version starts after the next PS5 restart"); }
          continue;
        }
        if (!lpz_power_ok()) { t0 = time(NULL); continue; }   /* (0070) does not start boot3 in rest mode; counts again after waking up */
        if (time(NULL) - t0 >= 601) { FILE *q = fopen("/data/lpz/boot3_quieto", "w"); if (q) fclose(q);   /* (0035) without a notification */
          r = launch(elf_boot3, elf_boot3_end); t0 = time(NULL);
          snprintf(line, sizeof line, "cycle %d: 10 min without the game, boot3 started again rc=%d", ciclo, r); logf2(line); } } }
    int ok = 0;
    /* safety net: boot3 freezes the game (SIGSTOP) to apply the fixes; if it crashed halfway the game
     * would stand still forever. In the first 30 s, sends SIGCONT every second (no effect if it already runs). */
    int hdr = 0, waited = 0;
    snprintf(line, sizeof line, "cycle %d: game found pid=%d", ciclo, pid); logf2(line);
    notify("LPZ: game start seen, preparing 60 FPS");   /* (fork) every step shows on screen */
    for (int t = 0; t < 600 && find_game() == pid && !game_leaving(pid); t++, waited = t) {   /* (0008) */
      if (t >= 3 && t < 30) kill(pid, SIGCONT);
      if (t == 8 && access("/data/lpz/boot3_viu", F_OK)) { logf2("boot3 did not answer: it is not running or has crashed");
        notify("LPZ: the preparation part (boot3) isn't running. Please send http://<PS5 IP>:7979/log"); }
      if (t == 90) { uint32_t g[10] = {0}; kernel_proc_copyout(pid, BASE + GB_CAVE_STATE, g, sizeof g); char m[160];
        snprintf(line, sizeof line, "cycle %d: 90 s without the 3rd buffer: state=%u rc_alloc=%d rc_map=%d count=%u", ciclo, g[0], (int)g[6], (int)g[7], g[8]); logf2(line);
        snprintf(m, sizeof m, "LPZ: still no 60 FPS after 90 s (state %u). Please send http://<PS5 IP>:7979/log", g[0]); if (access("/data/lpz/boot3_avisou", F_OK)) notify(m); }
      uint32_t st = third_buffer_state(pid);
      if (st == 2) { ok = 1; break; }
      if (st == 3) { hdr = 1; break; }
      idle(1);
    }
    { uint8_t fm = 0; if (find_game() == pid) kernel_proc_copyout(pid, BASE + GB_DISP_FMT, &fm, 1);   /* (0042) the real screen format */
      snprintf(line, sizeof line, "cycle %d: game pid=%d 3rd buffer=%d screen=%s", ciclo, pid, ok, fm == 24 ? "HDR" : fm == 28 ? "SDR" : "?"); logf2(line); }
    if (ok) { uint32_t ax[2] = {0}; kernel_proc_copyout(pid, BASE + GB_CAVE_STATE + 0x28, ax, sizeof ax);   /* (0037) */
      snprintf(line, sizeof line, "cycle %d: the game's 2nd video output=%s, its entry %s", ciclo, ax[1] ? "ON" : "off",
               ax[0] == 2 ? "given back" : ax[0] == 1 ? "NOT given back" : "(old routine)"); logf2(line); }
    if (!ok) {   /* (0036) the reason in full, with the record of the 3rd-buffer routine */
      uint32_t g[10] = {0}; if (find_game() == pid) kernel_proc_copyout(pid, BASE + GB_CAVE_STATE, g, sizeof g);
      snprintf(line, sizeof line, "cycle %d: 3rd-buffer record: state=%u index=%u rc_alloc=%d rc_map=%d count=%u options=%u (waited %d s)",
               ciclo, g[0], g[1], (int)g[6], (int)g[7], g[8], g[9], waited); logf2(line);
      { uint32_t ax[2] = {0}; if (find_game() == pid) kernel_proc_copyout(pid, BASE + GB_CAVE_STATE + 0x28, ax, sizeof ax);   /* (0037) */
        snprintf(line, sizeof line, "cycle %d: 2nd video output=%u entry=%u", ciclo, ax[1], ax[0]); logf2(line); }
      const char *why = hdr ? "game in HDR and the routine has no HDR mode (old boot3?)"
                      : find_game() != pid || game_leaving(pid) ? "the game closed before it registered its screen buffers"
                      : g[0] == 0 ? "the 3rd-buffer routine did not run (boot3 missed the game start: see the boot3 lines above)"
                      : g[0] == 1 ? "the routine ran but the buffer was not created (see rc_alloc/rc_map)"
                      : g[0] == 4 ? "the game registered its buffers before the memory functions were found (see boot3)"
                      : g[0] > 3 ? "another tool wrote to LPZ's memory (mod menu or patch)"
                      : "10 min without the 3rd buffer";
      snprintf(line, sizeof line, "cycle %d: frame gen NOT started: %s", ciclo, why); logf2(line);
    }
    if (hdr) {
      if (!boot3_warned()) notify("LPZ: 60 FPS couldn't start. The game runs at 30 FPS - restart the game to try again");
    } else if (ok) {
      idle(8);                                     /* lets the start settle */
      if (find_game() == pid) {
        g_web_want = 0; web_close();               /* the page moves to the injector (changes at once) */
        r = launch_retry(elf_mihawk, elf_mihawk_end, 30, pid);   /* (0058) */
        snprintf(line, sizeof line, "cycle %d: frame gen started rc=%d", ciclo, r); logf2(line);
      }
    } else {
      if (find_game() == pid && !game_leaving(pid) && !boot3_warned()) notify("LPZ: 60 FPS couldn't start. The game runs at 30 FPS - restart the game to try again");
    }
    /* 3. waits for the game to close */
    while (find_game() == pid) { if (g_web_want) idle(1); else { heartbeat(); usleep(100000); }
      if (lpz_power_ok() && !access("/data/lpz/repouso_parou", F_OK)) { remove("/data/lpz/repouso_parou");   /* (0070) */
        logf2("the PS5 woke up: frame gen had switched itself off before rest mode");
        notify("LPZ: 60 FPS turned off for rest mode. Restart the game to turn it back on"); } }   /* (0059) with the frame gen running (it has the page) notices the close within 0.1 s (it was up to 2 s) */
    last_pid = pid;
    snprintf(line, sizeof line, "cycle %d: game closed", ciclo); logf2(line);
    g_web_want = 1;   /* (0059) without the 2 s wait here: boot3 has to be waiting before the game opens again */
  }
  return 0;
}
