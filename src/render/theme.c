#include "theme.h"

#include <string.h>

static void set_rgb(double target[3], double r, double g, double b) {
  target[0] = r;
  target[1] = g;
  target[2] = b;
}

FTheme f_theme_for(bool dark) {
  FTheme theme;
  memset(&theme, 0, sizeof theme);
  theme.dark = dark;
  if (dark) {
    set_rgb(theme.window_bg, 0.118, 0.118, 0.118);    /* #1e1e1e */
    set_rgb(theme.paper_bg, 0.141, 0.141, 0.141);     /* #242424 */
    set_rgb(theme.text, 0.949, 0.949, 0.949);         /* #f2f2f2 */
    set_rgb(theme.text_secondary, 0.690, 0.690, 0.690); /* #b0b0b0 */
    set_rgb(theme.accent, 0.471, 0.682, 0.929);       /* #78aeed */
    set_rgb(theme.border, 0.227, 0.227, 0.227);       /* #3a3a3a */
    set_rgb(theme.grid, 0.20, 0.20, 0.20);
    theme.selection[0] = 0.471;
    theme.selection[1] = 0.682;
    theme.selection[2] = 0.929;
    theme.selection[3] = 0.22;
  } else {
    set_rgb(theme.window_bg, 0.965, 0.961, 0.957);    /* #f6f5f4 */
    set_rgb(theme.paper_bg, 1.0, 1.0, 1.0);           /* #ffffff */
    set_rgb(theme.text, 0.122, 0.122, 0.122);         /* #1f1f1f */
    set_rgb(theme.text_secondary, 0.420, 0.420, 0.420); /* #6b6b6b */
    set_rgb(theme.accent, 0.208, 0.518, 0.894);       /* #3584e4 */
    set_rgb(theme.border, 0.871, 0.867, 0.855);       /* #deddda */
    set_rgb(theme.grid, 0.90, 0.90, 0.90);
    theme.selection[0] = 0.208;
    theme.selection[1] = 0.518;
    theme.selection[2] = 0.894;
    theme.selection[3] = 0.18;
  }
  theme.radius = 10;
  theme.spacing = 4;
  return theme;
}

void f_theme_color(double out[3], const double rgb[3]) {
  out[0] = rgb[0];
  out[1] = rgb[1];
  out[2] = rgb[2];
}
