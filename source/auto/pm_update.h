/* SPDX-License-Identifier: GPL-3.0-or-later
 * Automatic update through PS5 Payload Manager (0.6.5 or newer), with its Payload API:
 * https://github.com/itsPLK/ps5-payload-manager/blob/main/PAYLOAD_API.md
 *
 * Payload Manager does everything that touches the internet and the disk: it reads the catalog LPZ was installed from (payloads.json),
 * downloads the new ELF, checks its SHA-256 and replaces the stored file. LPZ only asks for it over 127.0.0.1:8084, and only while the
 * game is closed. A thread does the asking (a download can take a minute); the main loop restarts LPZ at a safe moment (pm_ready).
 * Nothing happens if LPZ was not installed from a catalog, if Payload Manager is missing or too old, or if its Payload API is off.
 * config.txt: auto_update=0 only gives a notice; network=0 turns it off completely.
 *
 * Needs from the file that includes it: find_game(), notify(), logf2(), lpz_power_ok(), LPZ_VERSION, LPZ_GAME. */
#pragma once
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#ifndef PM_PORT
#define PM_PORT 8084
#endif
#ifndef PM_CONFIG
#define PM_CONFIG "/data/lpz/config.txt"
#endif
#define PM_STR2(x) #x
#define PM_STR(x) PM_STR2(x)
#define PM_ID "lpz-framegen-" PM_STR(LPZ_GAME)   /* the "id" in payloads.json: one per game version. Never changes */
#define PM_FIRST_S 20              /* first check: after Payload Manager's autoload sequence */
#define PM_RETRY_S 60              /* no answer yet (no internet, busy): again after this, up to PM_TRIES times */
#define PM_TRIES 5
#define PM_AGAIN_S (6 * 60 * 60)   /* LPZ stays loaded for days */
enum { PM_DONE = 0, PM_RETRY = 1, PM_READY = 2 };
static volatile int g_pm_ready;    /* 1 = a newer version is stored: the main loop starts it while the game is closed */
static char g_pm_launch[420], g_pm_ver[64], g_pm_buf[16384];

/* sends a request to Payload Manager; the answer (headers + JSON) goes to g_pm_buf. Returns the HTTP status, 0 = no answer */
static int pm_request(const char *method, const char *path, int timeout_s) {
  g_pm_buf[0] = 0;
  int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) return 0;
  struct timeval tv = {.tv_sec = timeout_s}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(PM_PORT); a.sin_addr.s_addr = htonl(0x7f000001);
  if (connect(s, (struct sockaddr *)&a, sizeof a)) { close(s); return 0; }
  char q[640]; int n = snprintf(q, sizeof q, "%s /api/v1/%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-PLDMGR-Request: 1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", method, path, PM_PORT);
  if (n <= 0 || n >= (int)sizeof q || write(s, q, (size_t)n) != n) { close(s); return 0; }
  size_t t = 0; ssize_t r;
  while (t + 1 < sizeof g_pm_buf && (r = read(s, g_pm_buf + t, sizeof g_pm_buf - 1 - t)) > 0) t += (size_t)r;
  g_pm_buf[t] = 0; close(s);
  int st = 0; if (sscanf(g_pm_buf, "HTTP/%*d.%*d %d", &st) != 1) return 0;
  return st;
}
/* value of "key" between p and end (one flat JSON object). A string is unescaped; true/false/numbers are copied as they are */
static int pm_get(const char *p, const char *end, const char *key, char *out, size_t size) {
  size_t k = strlen(key), n = 0; int depth = 0; out[0] = 0;
  while (p < end) {
    if (*p == '{' || *p == '[') depth++; else if (*p == '}' || *p == ']') depth--;
    if (*p != '"') { p++; continue; }
    const char *s = ++p; while (p < end && *p != '"') p += *p == '\\' ? 2 : 1;
    if (p >= end) return 0;
    int hit = depth == 1 && (size_t)(p - s) == k && !memcmp(s, key, k); p++;
    const char *v = p; while (v < end && (*v == ' ' || *v == '\n' || *v == '\r' || *v == '\t')) v++;
    if (!hit || v >= end || *v != ':') continue;
    for (v++; v < end && (*v == ' ' || *v == '\n' || *v == '\r' || *v == '\t'); v++) { }
    if (v < end && *v == '"') { for (v++; v < end && *v != '"'; v++) { if (*v == '\\' && v + 1 < end) v++; if (n + 1 < size) out[n++] = *v; } }
    else for (; v < end && *v != ',' && *v != '}' && *v != ']' && *v > ' '; v++) if (n + 1 < size) out[n++] = *v;
    out[n] = 0; return 1;
  }
  return 0;
}
/* the next {...} from *p on; 0 = no more */
static int pm_object(const char **p, const char **from, const char **to) {
  const char *c = *p; int depth = 0;
  for (; *c; c++) {
    if (*c == '"') { for (c++; *c && *c != '"'; c++) if (*c == '\\' && c[1]) c++; if (!*c) return 0; continue; }
    if (*c == ']' && !depth) return 0;
    if (*c == '{' && !depth++) *from = c;
    if (*c == '}' && depth && !--depth) { *to = c + 1; *p = c + 1; return 1; }
  }
  return 0;
}
/* is version a newer than b? Only the numbers count ("2.0.0-1003.10" > "2.0.0-1003.9") */
static int pm_newer(const char *a, const char *b) {
  for (;;) {
    while (*a && (*a < '0' || *a > '9')) a++;
    while (*b && (*b < '0' || *b > '9')) b++;
    if (!*a || !*b) return *a && !*b;
    unsigned long x = strtoul(a, (char **)&a, 10), y = strtoul(b, (char **)&b, 10);
    if (x != y) return x > y;
  }
}
static void pm_cfg(int *on, int *net) {
  *on = *net = 1; FILE *c = fopen(PM_CONFIG, "r"); if (!c) return;
  char l[128]; while (fgets(l, sizeof l, c)) { sscanf(l, "auto_update=%d", on); sscanf(l, "network=%d", net); }
  fclose(c);
}
/* writes a line to the log only when it differs from the last one (a check every few hours must not fill the log) */
static void pm_log(const char *m) { static char last[200]; if (strcmp(last, m)) { snprintf(last, sizeof last, "%s", m); logf2(m); } }
static const char *pm_body(void) { const char *b = strstr(g_pm_buf, "\r\n\r\n"); return b ? b + 4 : ""; }
/* why a request failed, for the log. Returns PM_RETRY if it can work later */
static int pm_failed(const char *what, int st) {
  char e[48] = "", l[200]; const char *b = pm_body(); pm_get(b, b + strlen(b), "error", e, sizeof e);
  if (!st) snprintf(l, sizeof l, "auto update: no answer from PS5 Payload Manager (%s)", what);
  else if (!strcmp(e, "api_disabled")) snprintf(l, sizeof l, "auto update: off, the Payload API is turned off in PS5 Payload Manager's settings");
  else if (st == 404 && strcmp(e, "not_installed") && strcmp(e, "not_in_catalog")) snprintf(l, sizeof l, "auto update: off, it needs PS5 Payload Manager 0.6.5 or newer");
  else snprintf(l, sizeof l, "auto update: %s failed: HTTP %d %s", what, st, e);
  pm_log(l);
  return !st || !strcmp(e, "busy") || !strcmp(e, "download_failed") ? PM_RETRY : PM_DONE;
}
/* "<action>?slot=<slot key>", URL-encoded (slot keys contain / and @) */
static void pm_path(char *out, size_t size, const char *action, const char *slot) {
  size_t n = (size_t)snprintf(out, size, "%s?slot=", action);
  for (const char *c = slot; *c && n + 4 < size; c++) n += (size_t)snprintf(out + n, size - n,
    (*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || strchr("-._~", *c) ? "%c" : "%%%02X", (unsigned char)*c);
}
static int pm_check(void) {
  char l[256], slot[128] = "", old[64] = "", ver[64] = "", v[64]; int on, net, found = 0, stale = 0;
  pm_cfg(&on, &net); if (!net) { pm_log("auto update: off (network=0 in the config)"); return PM_DONE; }
  int st = pm_request("GET", "status?id=" PM_ID, 120);
  const char *b = pm_body(), *end = b + strlen(b), *p, *f, *t;
  if (st != 200 || !pm_get(b, end, "ok", v, sizeof v) || strcmp(v, "true")) return pm_failed("the check", st);
  if (!(p = strstr(b, "\"slots\"")) || !(p = strchr(p, '['))) return pm_failed("the check", st);
  for (p++; pm_object(&p, &f, &t); ) {
    if (!pm_get(f, t, "kind", v, sizeof v) || strcmp(v, "repo")) continue;
    found = 1;
    if (pm_get(f, t, "stale", v, sizeof v) && !strcmp(v, "true")) stale = 1;
    if (!pm_get(f, t, "update_available", v, sizeof v) || strcmp(v, "true") || !pm_get(f, t, "updatable", v, sizeof v) || strcmp(v, "true")) continue;
    pm_get(f, t, "slot", slot, sizeof slot); pm_get(f, t, "installed_version", old, sizeof old); pm_get(f, t, "latest_version", ver, sizeof ver);
    if (slot[0]) break;
  }
  if (!found) { pm_log("auto update: off, LPZ was not installed from its Payload Manager source (see the README)"); return PM_DONE; }
  if (!slot[0]) { pm_log(stale ? "auto update: the catalog could not be downloaded" : "auto update: " LPZ_VERSION " is up to date"); return stale ? PM_RETRY : PM_DONE; }
  snprintf(l, sizeof l, "auto update: %s is available (installed: %s, running: " LPZ_VERSION ")", ver, old); pm_log(l);
  if (!on) { static char told[64]; if (strcmp(told, ver) && pm_newer(ver, LPZ_VERSION)) { snprintf(told, sizeof told, "%s", ver);
      snprintf(l, sizeof l, "LPZ %s is available. Update it in PS5 Payload Manager", ver); notify(l); } return PM_DONE; }
  if (find_game() > 0) return PM_RETRY;   /* opened meanwhile: not while playing */
  char path[420]; pm_path(path, sizeof path, "update", slot);
  st = pm_request("POST", path, 300); b = pm_body(); end = b + strlen(b);
  if (st != 200 || !pm_get(b, end, "ok", v, sizeof v) || strcmp(v, "true")) return pm_failed("the update", st);
  if (!pm_get(b, end, "updated", v, sizeof v) || strcmp(v, "true")) { pm_log("auto update: nothing to update"); return PM_DONE; }
  { char s2[sizeof slot]; if (pm_get(b, end, "slot", s2, sizeof s2) && s2[0]) memcpy(slot, s2, sizeof slot); }
  if (pm_get(b, end, "version", v, sizeof v) && v[0]) snprintf(ver, sizeof ver, "%s", v);
  /* only a really newer version is started: a build loaded by hand is never replaced by an older one, and no version can restart itself forever */
  if (!pm_newer(ver, LPZ_VERSION)) { snprintf(l, sizeof l, "auto update: %s stored, it is not newer than the running " LPZ_VERSION ": no restart", ver); pm_log(l); return PM_DONE; }
  snprintf(l, sizeof l, "auto update: %s stored by PS5 Payload Manager", ver); pm_log(l);
  snprintf(g_pm_ver, sizeof g_pm_ver, "%s", ver);
  pm_path(g_pm_launch, sizeof g_pm_launch, "launch", slot);
  return PM_READY;
}
#ifndef PM_HOST_TEST
static void *pm_thread(void *arg) {
  (void)arg; int tries = 0; sleep(PM_FIRST_S);
  for (;;) {
    if (!lpz_power_ok() || find_game() > 0) { sleep(10); continue; }   /* only with the PS5 awake and the game closed */
    int r = pm_check();
    if (r == PM_READY) { g_pm_ready = 1; return NULL; }
    if (r == PM_RETRY && ++tries < PM_TRIES) { sleep(PM_RETRY_S); continue; }
    tries = 0; sleep(PM_AGAIN_S);
  }
}
static void pm_start(void) { pthread_t t; if (!pthread_create(&t, NULL, pm_thread, NULL)) pthread_detach(t); else logf2("auto update: no thread"); }
#endif
/* asks Payload Manager to start the stored version. 1 = started. Only called by the main loop, after the thread has ended */
static int pm_launch(void) {
  g_pm_ready = 0;
  int st = pm_request("POST", g_pm_launch, 60); char v[16]; const char *b = pm_body();
  if (st == 200 && pm_get(b, b + strlen(b), "ok", v, sizeof v) && !strcmp(v, "true")) return 1;
  pm_failed("the restart", st); return 0;
}
