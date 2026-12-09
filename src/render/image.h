#pragma once

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>

/* Loads and downscales an image; returns NULL when unreadable. */
GdkPixbuf *f_image_load(const char *path, int max_width, int max_height);

/* Converts a GdkPixbuf (non-premultiplied RGBA/RGB) into a Cairo ARGB32
 * surface with premultiplied alpha. Caller owns the surface. */
cairo_surface_t *f_image_surface(GdkPixbuf *pixbuf);
