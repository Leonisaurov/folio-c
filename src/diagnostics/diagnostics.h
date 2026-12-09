#pragma once

/* Lightweight startup diagnostics. Nothing is printed unless
 * FOLIO_STARTUP_LOG is set in the environment, so normal runs stay silent. */

void f_diag_startup_mark(void);
void f_diag_startup_report(const char *phase);
double f_diag_startup_ms(void);
