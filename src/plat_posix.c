#include "plat.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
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

gboolean plat_open_image(const char *path, void *out, guint64 *size, GError **error)
{
	struct stat st;
	/* O_NONBLOCK: do not hang when given a pipe */
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0 || fstat(fd, &st) < 0) {
		int e = errno;
		g_set_error_literal(error, G_FILE_ERROR, g_file_error_from_errno(e), g_strerror(e));
	} else if (!S_ISREG(st.st_mode)) {
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_FORMAT, "Not a regular file");
	} else {
		*(int *)out = fd;
		*size = st.st_size;
		return TRUE;
	}
	if (fd >= 0)
		close(fd);
	return FALSE;
}

void plat_close_image(void *fd)
{
	close(*(int *)fd);
}

/* --- extraction --- */

typedef struct {
	Opk *opk;
	OpkExtractFlags flags;
	guint skipped;
	GCancellable *cancel;
	char *buf;
} Extract;

#define COPY_BUF (256 * 1024)

static gboolean io_fail(GError **error, const char *what, const char *name)
{
	int e = errno;
	g_autofree char *shown = g_filename_display_name(name);
	g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(e),
		"Cannot %s %s: %s", what, shown, g_strerror(e));
	return FALSE;
}

static gboolean write_all(int fd, const char *p, gsize len)
{
	while (len) {
		ssize_t n = write(fd, p, len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return FALSE;
		p += n;
		len -= n;
	}
	return TRUE;
}

/* Everything is created relative to an open directory and without following
 * links, so links in the package cannot redirect a later write. */
static gboolean extract_node(Extract *x, const OpkNode *n, int dir, GError **error)
{
	struct timespec times[2] = { { .tv_sec = n->mtime }, { .tv_sec = n->mtime } };

	if (g_cancellable_set_error_if_cancelled(x->cancel, error))
		return FALSE;

	if (S_ISDIR(n->mode)) {
		if (mkdirat(dir, n->name, 0700) < 0 && errno != EEXIST)
			return io_fail(error, "create", n->name);
		int fd = openat(dir, n->name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		if (fd < 0)
			return io_fail(error, "create", n->name);
		gboolean ok = TRUE;
		for (guint i = 0; ok && i < n->children->len; i++)
			ok = extract_node(x, n->children->pdata[i], fd, error);
		if (ok) {
			fchmod(fd, n->mode & 0777);
			futimens(fd, times);
		}
		close(fd);
		return ok;
	}

	if (!S_ISREG(n->mode) && !S_ISLNK(n->mode)) {
		x->skipped++;
		if (!(x->flags & OPK_EXTRACT_STRICT))
			return TRUE;
		g_set_error(error, OPK_ERROR, OPK_ERROR_EXTRACT,
			"%s is a device or another special file", n->name);
		return FALSE;
	}

	if (x->flags & OPK_EXTRACT_OVERWRITE && unlinkat(dir, n->name, 0) < 0 && errno != ENOENT)
		return io_fail(error, "replace", n->name);

	if (n->target) {
		if (symlinkat(n->target, dir, n->name) < 0)
			return io_fail(error, "create", n->name);
		utimensat(dir, n->name, times, AT_SYMLINK_NOFOLLOW);
		return TRUE;
	}

	int fd = openat(dir, n->name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
		return io_fail(error, "create", n->name);
	for (guint64 pos = 0; pos < n->size;) {
		gssize got = opk_pread(x->opk, n, x->buf, COPY_BUF, pos, error);
		if (got < 0 || g_cancellable_set_error_if_cancelled(x->cancel, error))
			goto fail;
		if (!write_all(fd, x->buf, got)) {
			io_fail(error, "write", n->name);
			goto fail;
		}
		pos += got;
	}
	/* no setuid, setgid or sticky bits from a downloaded package */
	fchmod(fd, n->mode & 0777);
	futimens(fd, times);
	if (close(fd) < 0) {
		io_fail(error, "write", n->name);
		unlinkat(dir, n->name, 0);
		return FALSE;
	}
	return TRUE;
fail:
	close(fd);
	unlinkat(dir, n->name, 0);
	return FALSE;
}

static guint64 tree_size(const OpkNode *n)
{
	guint64 sum = S_ISREG(n->mode) ? n->size : 0;
	for (guint i = 0; n->children && i < n->children->len; i++)
		sum += tree_size(n->children->pdata[i]);
	return sum;
}

gboolean opk_make_dir(const char *path, GError **error)
{
	if (g_mkdir_with_parents(path, 0777) == 0)
		return TRUE;
	return io_fail(error, "create", path);
}

gboolean opk_extract(Opk *opk, const OpkNode *node, const char *dest,
	OpkExtractFlags flags, guint *skipped, GCancellable *cancel, GError **error)
{
	Extract x = { opk, flags, 0, cancel, NULL };
	struct statvfs vfs;
	gboolean ok = TRUE;
	int fd = open(dest, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0)
		return io_fail(error, "open", dest);
	if (fstatvfs(fd, &vfs) == 0 && tree_size(node) / vfs.f_frsize > vfs.f_bavail) {
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_EXTRACT,
			"Not enough free space in the destination folder");
		close(fd);
		return FALSE;
	}
	x.buf = g_malloc(COPY_BUF);
	if (!node->parent)
		for (guint i = 0; ok && i < node->children->len; i++)
			ok = extract_node(&x, node->children->pdata[i], fd, error);
	else
		ok = extract_node(&x, node, fd, error);
	g_free(x.buf);
	close(fd);
	if (skipped)
		*skipped = x.skipped;
	return ok;
}
