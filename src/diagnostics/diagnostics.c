#include "diagnostics.h"

#include <glib.h>
#include <stdlib.h>

static gint64 start_time = 0;

void f_diag_startup_mark(void) {
  start_time = g_get_monotonic_time();
}

double f_diag_startup_ms(void) {
  if (start_time == 0) {
    return 0;
  }
  return (double)(g_get_monotonic_time() - start_time) / 1000.0;
}

void f_diag_startup_report(const char *phase) {
  if (g_getenv("FOLIO_STARTUP_LOG") == NULL) {
    return;
  }
  g_printerr("startup: %s %.1f ms\n", phase, f_diag_startup_ms());
}
