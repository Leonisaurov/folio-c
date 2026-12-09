#include "image.h"

GdkPixbuf *f_image_load(const char *path, int max_width, int max_height) {
  if (path == NULL) {
    return NULL;
  }
  GError *error = NULL;
  GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(
      path, max_width, max_height, TRUE, &error);
  g_clear_error(&error);
  return pixbuf;
}

cairo_surface_t *f_image_surface(GdkPixbuf *pixbuf) {
  if (pixbuf == NULL) {
    return NULL;
  }
  int width = gdk_pixbuf_get_width(pixbuf);
  int height = gdk_pixbuf_get_height(pixbuf);
  int channels = gdk_pixbuf_get_n_channels(pixbuf);
  int rowstride = gdk_pixbuf_get_rowstride(pixbuf);
  guchar *src = gdk_pixbuf_get_pixels(pixbuf);
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  guint32 *dst = (guint32 *)cairo_image_surface_get_data(surface);
  int dst_stride = cairo_image_surface_get_stride(surface);
  for (int y = 0; y < height; y++) {
    guchar *row = src + (gsize)y * (gsize)rowstride;
    guint32 *out = (guint32 *)((guchar *)dst + (gsize)y * (gsize)dst_stride);
    for (int x = 0; x < width; x++) {
      guint r = row[x * channels + 0];
      guint g = row[x * channels + 1];
      guint b = row[x * channels + 2];
      guint a = channels == 4 ? row[x * channels + 3] : 255u;
      out[x] = ((guint32)a << 24) | ((guint32)(r * a / 255u) << 16) |
               ((guint32)(g * a / 255u) << 8) | (guint32)(b * a / 255u);
    }
  }
  cairo_surface_mark_dirty(surface);
  return surface;
}
