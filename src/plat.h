/* What differs between Linux and Windows. All paths are UTF-8 on Windows. */
#pragma once
#include "opk.h"

#include <stdio.h>

FILE *plat_open(const char *path, const char *mode);
/* Creates a new file in the folder of dest, open for writing. */
FILE *plat_temp(const char *dest, char **tmp, GError **error);
/* Renames tmp over dest and keeps the permissions dest had. */
gboolean plat_replace(const char *tmp, const char *dest, GError **error);
void plat_remove(const char *path);
char *plat_absolute(const char *path);
/* Compares paths the way the system does. */
gboolean plat_is_inside(const char *path, const char *dir);

typedef struct {
	mode_t mode;
	gint64 mtime;
	guint64 size;
	char *target;         /* links, to free */
} PlatStat;
/* Does not follow links. Windows has no modes; those are made up. */
gboolean plat_stat(const char *path, PlatStat *st);

/* fd points to an sqfs_fd_t. Fails for anything but regular files. */
gboolean plat_open_image(const char *path, void *fd, guint64 *size, GError **error);
void plat_close_image(void *fd);
