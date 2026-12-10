#include <glib.h>
#include <string.h>

#include "core/time.h"

static char *logical_at(const char *iso_instant, const char *zone, int cutoff) {
  GDateTime *instant = g_date_time_new_from_iso8601(iso_instant, NULL);
  g_assert_nonnull(instant);
  /* from_iso8601 without offset would be local; all cases carry an offset. */
  char *result = f_time_logical_date_at(instant, zone, cutoff);
  g_date_time_unref(instant);
  return result;
}

static void assert_logical(const char *instant, const char *zone, int cutoff,
                           const char *expected) {
  char *got = logical_at(instant, zone, cutoff);
  if (g_strcmp0(got, expected) != 0) {
    g_error("logical(%s, %s, %d) = %s, expected %s", instant,
            zone != NULL ? zone : "(local)", cutoff, got, expected);
  }
  g_free(got);
}

static void test_logical_cutoff_and_zones(void) {
  /* Cutoff: 02:30 with cutoff 4 still belongs to the previous day. */
  assert_logical("2026-01-10T02:30:00+01:00", "Europe/Madrid", 4, "2026-01-09");
  assert_logical("2026-01-10T04:00:00+01:00", "Europe/Madrid", 4, "2026-01-10");
  assert_logical("2026-01-10T04:00:00+01:00", "Europe/Madrid", 0, "2026-01-10");

  /* Same instant, different zones: New York is still on the 31st. */
  assert_logical("2026-01-01T01:00:00Z", "America/New_York", 0, "2025-12-31");
  assert_logical("2026-01-01T01:00:00Z", "Asia/Tokyo", 0, "2026-01-01");
  assert_logical("2026-01-01T01:00:00Z", "Europe/Madrid", 0, "2026-01-01");

  /* An unresolvable zone must not silently fall back to the local day. */
  char *bad = logical_at("2026-01-01T01:00:00Z", "Nope/Zone", 0);
  g_assert_null(bad);
  g_assert_null(f_time_logical_date_in_zone("Nope/Zone", 0));
  g_assert_null(f_time_date_in_zone("Nope/Zone"));
}

static void test_logical_dst(void) {
  /* Spring forward in Europe/Madrid: 2026-03-29 02:00 -> 03:00 (23h day).
   * 01:30 local is before the 04:00 cutoff: previous calendar day. */
  assert_logical("2026-03-29T01:30:00+01:00", "Europe/Madrid", 4, "2026-03-28");
  assert_logical("2026-03-29T03:30:00+02:00", "Europe/Madrid", 4, "2026-03-28");
  assert_logical("2026-03-29T04:30:00+02:00", "Europe/Madrid", 4, "2026-03-29");

  /* Fall back: 2026-10-25 wall hour 02 occurs twice (25h day). Both 02:30
   * occurrences are before the 04:00 cutoff: previous day, no duplication. */
  assert_logical("2026-10-25T02:30:00+02:00", "Europe/Madrid", 4, "2026-10-24");
  assert_logical("2026-10-25T02:30:00+01:00", "Europe/Madrid", 4, "2026-10-24");
  assert_logical("2026-10-25T04:30:00+01:00", "Europe/Madrid", 4, "2026-10-25");
}

static void test_pinned_now(void) {
  GDateTime *instant =
      g_date_time_new_from_iso8601("2026-06-15T03:00:00+02:00", NULL);
  g_assert_nonnull(instant);
  f_time_set_now_for_tests(instant);
  char *date = f_time_logical_date_in_zone("Europe/Madrid", 4);
  g_assert_cmpstr(date, ==, "2026-06-14");
  g_free(date);
  char *zoned = f_time_date_in_zone("Asia/Tokyo");
  g_assert_cmpstr(zoned, ==, "2026-06-15");
  g_free(zoned);
  char *title = f_time_title_spanish(4);
  g_assert_cmpstr(title, ==, "14/06/2026");
  g_free(title);
  f_time_set_now_for_tests(NULL);
  g_date_time_unref(instant);
}

static void test_titles(void) {
  char *t = NULL;
  t = f_time_title_for_date("2026-10-29", "%d/%m/%Y");
  g_assert_cmpstr(t, ==, "29/10/2026");
  g_free(t);
  t = f_time_title_for_date("2026-10-29", "%F");
  g_assert_cmpstr(t, ==, "2026-10-29");
  g_free(t);
  /* 2026-10-29 is a Thursday. */
  t = f_time_title_for_date("2026-10-29", "%A %e de %B de %Y");
  g_assert_cmpstr(t, ==, "jueves 29 de octubre de 2026");
  g_free(t);
  t = f_time_title_for_date("2026-01-05", "%A %e %b %y %j");
  g_assert_cmpstr(t, ==, "lunes  5 ene 26 005");
  g_free(t);
  t = f_time_title_for_date("2024-02-29", "%d/%m/%Y (%j)");
  g_assert_cmpstr(t, ==, "29/02/2024 (060)");
  g_free(t);
  t = f_time_title_for_date("2026-01-05", "100%%");
  g_assert_cmpstr(t, ==, "100%");
  g_free(t);
  /* Invalid patterns and dates are rejected, never rendered silently. */
  g_assert_null(f_time_title_for_date("2026-01-05", "%Q"));
  g_assert_null(f_time_title_for_date("2026-01-05", "abc%"));
  g_assert_null(f_time_title_for_date("2026-02-31", "%d/%m/%Y"));
  g_assert_null(f_time_title_for_date("2026-01-05", NULL));
  g_assert_null(f_time_title_for_date("2026-01-05", ""));
}

static void test_dates_validity_and_arithmetic(void) {
  g_assert_true(f_time_is_iso_date("2024-02-29"));
  g_assert_false(f_time_is_iso_date("2026-02-29")); /* 2026 is not leap */
  g_assert_false(f_time_is_iso_date("2026-02-31"));
  g_assert_false(f_time_is_iso_date("2026-13-01"));
  g_assert_false(f_time_is_iso_date("2026-00-10"));
  g_assert_false(f_time_is_iso_date("2026-1-05"));
  g_assert_false(f_time_is_iso_date("abcd-01-01"));
  g_assert_false(f_time_is_iso_date(NULL));

  char *next = f_time_add_days("2026-03-28", 1);
  g_assert_cmpstr(next, ==, "2026-03-29"); /* DST day is still a calendar day */
  g_free(next);
  next = f_time_add_days("2026-01-01", -1);
  g_assert_cmpstr(next, ==, "2025-12-31");
  g_free(next);
  next = f_time_add_days("2024-02-28", 1);
  g_assert_cmpstr(next, ==, "2024-02-29");
  g_free(next);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/time/logical-cutoff-zones", test_logical_cutoff_and_zones);
  g_test_add_func("/time/logical-dst", test_logical_dst);
  g_test_add_func("/time/pinned-now", test_pinned_now);
  g_test_add_func("/time/titles", test_titles);
  g_test_add_func("/time/validity-arithmetic", test_dates_validity_and_arithmetic);
  return g_test_run();
}
