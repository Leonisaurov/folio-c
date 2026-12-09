#pragma once

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/* Current instant as RFC3339 with the local UTC offset, e.g.
 * "2026-10-29T09:10:00+02:00". Caller owns the string. */
char *f_time_now_rfc3339(void);

/* Same instant in UTC, "2026-10-29T07:10:00Z". */
char *f_time_now_utc(void);

/* "YYYY-MM-DD" of the logical day: the day starts at `cutoff_hour` local
 * time (entries before the cutoff belong to the previous date). */
char *f_time_logical_date(int cutoff_hour);

/* "YYYY-MM-DD" of today in the given IANA timezone (NULL/empty = local).
 * Timezone switching is process-global; the app is single-threaded at the
 * points where it is used. */
char *f_time_date_in_zone(const char *timezone);

/* Formats the current time for a daily-book title: "29/10/2026". */
char *f_time_title_spanish(int cutoff_hour);

/* Milliseconds since the Unix epoch. */
int64_t f_time_now_ms(void);

/* Returns true when `text` is a valid "YYYY-MM-DD" date. */
bool f_time_is_iso_date(const char *text);

/* Adds `days` to a "YYYY-MM-DD" date; returns a fresh string. */
char *f_time_add_days(const char *iso_date, int days);

/* Sleep helper used by workers/tests (no busy wait). */
void f_time_sleep_ms(unsigned int ms);
