#pragma once

#include <stdbool.h>

/* Visual tokens shared by the canvas and the widgets drawn with Cairo. */
typedef struct {
  bool dark;
  double window_bg[3];
  double paper_bg[3];
  double text[3];
  double text_secondary[3];
  double accent[3];
  double border[3];
  double selection[4];
  double grid[3];
  int radius;
  int spacing;
} FTheme;

FTheme f_theme_for(bool dark);
void f_theme_color(double out[3], const double rgb[3]);
