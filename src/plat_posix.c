#include "plat.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

FILE *plat_open(const char *path, const char *mode)
{
	return fopen(path, mode);
}

FILE *plat_temp(const char *dest, char **tmp, GError **error)
{
	char *name = g_strconcat(dest, ".XXXXXX", NULL);
	int fd = mkstemp(name);
	FILE *f = fd < 0 ? NULL : fdopen(fd, "w+b");
	if (!f) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_PACK, "Cannot write to %s: %s", dest, g_strerror(errno));
		g_free(name);
		return NULL;
	}
	*tmp = name;
	return f;
}

gboolean plat_replace(const char *tmp, const char *dest, GError **error)
{
	struct stat st;
	/* writing through a link must not replace the link itself */
	char *real = realpath(dest, NULL);
	chmod(tmp, stat(dest, &st) == 0 ? st.st_mode & 0777 : 0644);
	int rc = rename(tmp, real ? real : dest);
	int e = errno;
	free(real);
	if (rc < 0)
		g_set_error(error, OPK_ERROR, OPK_ERROR_PACK, "Cannot write %s: %s", dest, g_strerror(e));
	return rc == 0;
}

void plat_remove(const char *path)
{
	unlink(path);
}

char *plat_absolute(const char *path)
{
	/* the folder is resolved, the last part may not exist yet */
	char *full = realpath(path, NULL), *result;
	if (full) {
		result = g_strdup(full);
		free(full);
		return result;
	}
	const char *slash = strrchr(path, '/');
	g_autofree char *dir = slash ? g_strndup(path, MAX(1, slash - path)) : g_strdup(".");
	full = realpath(dir, NULL);
	result = full ? g_strconcat(full, "/", slash ? slash + 1 : path, NULL) : g_strdup(path);
	free(full);
	return result;
}

gboolean plat_is_inside(const char *path, const char *dir)
{
	gsize n = strlen(dir);
	return !strncmp(path, dir, n) && (path[n] == '/' || (n && dir[n - 1] == '/'));
}

gboolean plat_stat(const char *path, PlatStat *out)
{
	struct stat st;
	char buf[PATH_MAX];
	if (lstat(path, &st) < 0)
		return FALSE;
	*out = (PlatStat){ .mode = st.st_mode, .mtime = st.st_mtime, .size = st.st_size };
	if (S_ISLNK(st.st_mode)) {
		ssize_t n = readlink(path, buf, sizeof buf - 1);
		if (n < 0)
			return FALSE;
		out->target = g_strndup(buf, n);
	}
	return TRUE;
}
