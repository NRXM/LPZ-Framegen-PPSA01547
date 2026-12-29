/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host test program for auto/pm_update.h: one check against a Payload Manager on PM_PORT, and the restart if it stored a newer version.
 * Prints "check=<0 done|1 retry|2 ready> launch=<0|1|->". Run by check_pm_update.py. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static int find_game(void) { return getenv("GAME") ? 100 : -1; }
static void notify(const char *m) { printf("notify: %s\n", m); }
static void logf2(const char *m) { printf("log: %s\n", m); }
#define PM_HOST_TEST
#include "../../auto/pm_update.h"
int main(void) {
  int r = pm_check();
  if (r == PM_READY) printf("check=%d launch=%d\n", r, pm_launch()); else printf("check=%d launch=-\n", r);
  return 0;
}
