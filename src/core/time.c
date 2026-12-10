#include "time.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

char *f_time_now_rfc3339(void) {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  struct tm local;
  time_t seconds = tv.tv_sec;
  localtime_r(&seconds, &local);
  char date[32];
  strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &local);
  long offset_minutes = local.tm_gmtoff / 60;
  char sign = offset_minutes < 0 ? '-' : '+';
  long absolute = offset_minutes < 0 ? -offset_minutes : offset_minutes;
  return g_strdup_printf("%s%c%02ld:%02ld", date, sign, absolute / 60,
                         absolute % 60);
}

char *f_time_now_utc(void) {
  GDateTime *now = g_date_time_new_now_utc();
  char *text = g_date_time_format(now, "%Y-%m-%dT%H:%M:%SZ");
  g_date_time_unref(now);
  return text;
}

static GDateTime *pinned_now = NULL;

void f_time_set_now_for_tests(GDateTime *now) {
  if (pinned_now != NULL) {
    g_date_time_unref(pinned_now);
    pinned_now = NULL;
  }
  if (now != NULL) {
    pinned_now = g_date_time_ref(now);
  }
}

static GDateTime *now_in_zone(GTimeZone *zone) {
  if (pinned_now != NULL) {
    return g_date_time_to_timezone(pinned_now, zone);
  }
  return g_date_time_new_now(zone);
}

/* NULL for an unresolvable IANA name: callers must not silently fall back
 * to the local zone and compute a different day than the book stores. */
static GTimeZone *zone_resolve(const char *timezone) {
  if (timezone == NULL || *timezone == '\0' ||
      strcmp(timezone, "system") == 0) {
    return g_time_zone_new_local();
  }
  return g_time_zone_new_identifier(timezone);
}


char *f_time_logical_date_at(GDateTime *instant, const char *timezone,
                             int cutoff_hour) {
  if (cutoff_hour < 0 || cutoff_hour > 23) {
    cutoff_hour = 0;
  }
  if (instant == NULL) {
    return NULL;
  }
  GTimeZone *zone = zone_resolve(timezone);
  if (zone == NULL) {
    return NULL; /* unresolvable zone: never guess a different day */
  }
  GDateTime *local = g_date_time_to_timezone(instant, zone);
  char *text = g_date_time_format(local, "%Y-%m-%d");
  if (g_date_time_get_hour(local) < cutoff_hour) {
    char *previous = f_time_add_days(text, -1);
    g_free(text);
    text = previous;
  }
  g_date_time_unref(local);
  g_time_zone_unref(zone);
  return text;
}

char *f_time_logical_date_in_zone(const char *timezone, int cutoff_hour) {
  GTimeZone *zone = zone_resolve(timezone);
  if (zone == NULL) {
    return NULL;
  }
  GDateTime *now = now_in_zone(zone);
  /* Convert back through the pure path so "now" handling lives in one place. */
  char *text = f_time_logical_date_at(now, timezone, cutoff_hour);
  g_date_time_unref(now);
  g_time_zone_unref(zone);
  return text;
}

char *f_time_logical_date(int cutoff_hour) {
  return f_time_logical_date_in_zone(NULL, cutoff_hour);
}

char *f_time_date_in_zone(const char *timezone) {
  GTimeZone *zone = zone_resolve(timezone);
  if (zone == NULL) {
    return NULL;
  }
  GDateTime *now = now_in_zone(zone);
  char *text = g_date_time_format(now, "%Y-%m-%d");
  g_date_time_unref(now);
  g_time_zone_unref(zone);
  return text;
}

static const char *const MONTHS_FULL[] = {
    "enero", "febrero", "marzo", "abril", "mayo", "junio",
    "julio",  "agosto", "septiembre", "octubre", "noviembre", "diciembre"};
static const char *const MONTHS_ABBR[] = {"ene", "feb", "mar", "abr", "may",
                                          "jun", "jul", "ago", "sep", "oct",
                                          "nov", "dic"};
static const char *const DAYS_FULL[] = {"lunes",   "martes", "miércoles",
                                        "jueves",  "viernes", "sábado",
                                        "domingo"};
static const char *const DAYS_ABBR[] = {"lun", "mar", "mié", "jue", "vie",
                                        "sáb", "dom"};

char *f_time_title_for_date(const char *iso_date, const char *pattern) {
  if (!f_time_is_iso_date(iso_date) || pattern == NULL || *pattern == '\0') {
    return NULL;
  }
  int year = 0, month = 0, day = 0;
  sscanf(iso_date, "%4d-%2d-%2d", &year, &month, &day);
  /* f_time_is_iso_date already validated with g_date_valid_dmy, so this
   * construction cannot assert. */
  GDate *date = g_date_new_dmy(day, month, year);
  if (date == NULL || !g_date_valid(date)) {
    g_date_free(date);
    return NULL;
  }
  int weekday = (int)g_date_get_weekday(date); /* 1=Mon .. 7=Sun */
  int yearday = (int)g_date_get_day_of_year(date);
  GString *out = g_string_new(NULL);
  for (const char *p = pattern; *p != '\0'; p++) {
    if (*p != '%') {
      g_string_append_c(out, *p);
      continue;
    }
    p++;
    switch (*p) {
      case '\0':
        g_string_free(out, TRUE);
        g_date_free(date);
        return NULL;
      case '%': g_string_append_c(out, '%'); break;
      case 'Y': g_string_append_printf(out, "%04d", year); break;
      case 'y': g_string_append_printf(out, "%02d", year % 100); break;
      case 'm': g_string_append_printf(out, "%02d", month); break;
      case 'd': g_string_append_printf(out, "%02d", day); break;
      case 'e': g_string_append_printf(out, "%2d", day); break;
      case 'F': g_string_append_printf(out, "%04d-%02d-%02d", year, month, day); break;
      case 'j': g_string_append_printf(out, "%03d", yearday); break;
      case 'B': g_string_append(out, MONTHS_FULL[month - 1]); break;
      case 'b': g_string_append(out, MONTHS_ABBR[month - 1]); break;
      case 'A':
        g_string_append(out, weekday >= 1 && weekday <= 7
                                 ? DAYS_FULL[weekday - 1]
                                 : "");
        break;
      case 'a':
        g_string_append(out, weekday >= 1 && weekday <= 7
                                 ? DAYS_ABBR[weekday - 1]
                                 : "");
        break;
      default:
        g_string_free(out, TRUE);
        g_date_free(date);
        return NULL;
    }
  }
  g_date_free(date);
  return g_string_free(out, FALSE);
}

char *f_time_title_spanish(int cutoff_hour) {
  char *iso = f_time_logical_date(cutoff_hour);
  char *title = f_time_title_for_date(iso, "%d/%m/%Y");
  g_free(iso);
  return title != NULL ? title : g_strdup("Sin fecha");
}

int64_t f_time_now_ms(void) {
  return g_get_real_time() / 1000;
}

bool f_time_is_iso_date(const char *text) {
  if (text == NULL || strlen(text) != 10) {
    return false;
  }
  for (int i = 0; i < 10; i++) {
    if (i == 4 || i == 7) {
      if (text[i] != '-') {
        return false;
      }
    } else if (!g_ascii_isdigit(text[i])) {
      return false;
    }
  }
  int year = 0, month = 0, day = 0;
  sscanf(text, "%4d-%2d-%2d", &year, &month, &day);
  /* Real calendar validation: 2026-02-31 or a non-leap Feb 29 are not dates. */
  return g_date_valid_dmy(day, month, year);
}

char *f_time_add_days(const char *iso_date, int days) {
  if (!f_time_is_iso_date(iso_date)) {
    return g_strdup(iso_date == NULL ? "1970-01-01" : iso_date);
  }
  int year = 0, month = 0, day = 0;
  sscanf(iso_date, "%4d-%2d-%2d", &year, &month, &day);
  GDateTime *dt = g_date_time_new_utc(year, month, day, 12, 0, 0);
  GDateTime *shifted = g_date_time_add_days(dt, days);
  char *text = g_date_time_format(shifted, "%Y-%m-%d");
  g_date_time_unref(shifted);
  g_date_time_unref(dt);
  return text;
}

void f_time_sleep_ms(unsigned int ms) {
  g_usleep((gulong)ms * 1000u);
}
