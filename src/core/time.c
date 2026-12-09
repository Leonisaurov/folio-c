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

char *f_time_logical_date(int cutoff_hour) {
  if (cutoff_hour < 0 || cutoff_hour > 23) {
    cutoff_hour = 0;
  }
  GDateTime *now = g_date_time_new_now_local();
  GDateTime *shifted = g_date_time_add_hours(now, -cutoff_hour);
  char *text = g_date_time_format(shifted, "%Y-%m-%d");
  g_date_time_unref(shifted);
  g_date_time_unref(now);
  return text;
}

char *f_time_date_in_zone(const char *timezone) {
  if (timezone == NULL || *timezone == '\0') {
    return f_time_logical_date(0);
  }
  GTimeZone *zone = g_time_zone_new_identifier(timezone);
  if (zone == NULL) {
    zone = g_time_zone_new_local();
  }
  GDateTime *now = g_date_time_new_now(zone);
  char *text = g_date_time_format(now, "%Y-%m-%d");
  g_date_time_unref(now);
  g_time_zone_unref(zone);
  return text;
}

char *f_time_title_spanish(int cutoff_hour) {
  char *iso = f_time_logical_date(cutoff_hour);
  int year = 0, month = 0, day = 0;
  if (sscanf(iso, "%4d-%2d-%2d", &year, &month, &day) != 3) {
    g_free(iso);
    return g_strdup("Sin fecha");
  }
  g_free(iso);
  return g_strdup_printf("%02d/%02d/%04d", day, month, year);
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
  if (month < 1 || month > 12 || day < 1 || day > 31) {
    return false;
  }
  return true;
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
