#pragma once

#include <glib.h>
#include <stdbool.h>

/* Atomic file operations: temp file in the same directory, fsync, rename and
 * directory fsync, so a crash never leaves a half-written file. */
bool f_atomic_write(const char *path, const void *data, gsize length,
                    GError **error);
bool f_atomic_write_string(const char *path, const char *text, GError **error);
bool f_copy_atomic(const char *from, const char *to, GError **error);
bool f_link_or_copy(const char *from, const char *to, GError **error);
bool f_fsync_dir(const char *dir, GError **error);
bool f_ensure_dir(const char *path, GError **error);
char *f_read_file(const char *path, gsize *length, GError **error);
bool f_path_exists(const char *path);
bool f_remove_tree(const char *path, GError **error);
