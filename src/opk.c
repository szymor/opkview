#include "opk.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <dir.h>
#include <file.h>
#include <fs.h>

/* Limits against damaged or hostile images, far above any real package. */
#define MAX_DEPTH 64
#define MAX_NODES 500000
#define MAX_LINKS 16

struct Opk {
	sqfs fs;
	int fd;
	gboolean ready;
	char *path;
	guint64 file_size, content_size;
	guint nodes;
	OpkNode *root;
};

G_DEFINE_QUARK(opk-error-quark, opk_error)

static void node_free(gpointer p)
{
	OpkNode *n = p;
	if (!n)
		return;
	g_free(n->name);
	g_free(n->target);
	if (n->children)
		g_ptr_array_unref(n->children);
	g_free(n);
}

static int by_name(gconstpointer a, gconstpointer b)
{
	return strcmp((*(OpkNode *const *)a)->name, (*(OpkNode *const *)b)->name);
}

static gboolean good_name(const char *s, gsize len)
{
	return len > 0 && strlen(s) == len && !strchr(s, '/') &&
		strcmp(s, ".") && strcmp(s, "..");
}

static gboolean damaged(GError **error, const char *what)
{
	g_set_error(error, OPK_ERROR, OPK_ERROR_FORMAT, "The package is damaged (%s)", what);
	return FALSE;
}

static OpkNode *load_node(Opk *opk, sqfs_inode_id id, const char *name,
	OpkNode *parent, guint depth, GError **error)
{
	sqfs_inode inode;
	if (++opk->nodes > MAX_NODES || depth > MAX_DEPTH) {
		damaged(error, "too many or too deeply nested files");
		return NULL;
	}
	if (sqfs_inode_get(&opk->fs, &inode, id)) {
		damaged(error, "unreadable file entry");
		return NULL;
	}
	OpkNode *n = g_new0(OpkNode, 1);
	n->name = g_strdup(name);
	n->mode = inode.base.mode;
	n->mtime = inode.base.mtime;
	n->inode = id;
	n->parent = parent;

	if (S_ISREG(n->mode)) {
		n->size = inode.xtra.reg.file_size;
		if (n->size > G_MAXINT64 || opk->content_size > G_MAXINT64 - n->size) {
			damaged(error, "impossible file size");
			goto fail;
		}
		opk->content_size += n->size;
	} else if (S_ISLNK(n->mode)) {
		size_t len = inode.xtra.symlink_size;
		if (len > 65536) {
			damaged(error, "impossible link");
			goto fail;
		}
		len++;
		n->target = g_malloc0(len);
		if (sqfs_readlink(&opk->fs, &inode, n->target, &len)) {
			damaged(error, "unreadable link");
			goto fail;
		}
	} else if (S_ISDIR(n->mode)) {
		sqfs_dir dir;
		sqfs_name buf;
		sqfs_dir_entry e;
		sqfs_err err = SQFS_OK;
		n->children = g_ptr_array_new_with_free_func(node_free);
		if (sqfs_dir_open(&opk->fs, &inode, &dir, 0)) {
			damaged(error, "unreadable directory");
			goto fail;
		}
		sqfs_dentry_init(&e, buf);
		while (sqfs_dir_next(&opk->fs, &dir, &e, &err)) {
			const char *cname = sqfs_dentry_name(&e);
			if (!good_name(cname, sqfs_dentry_name_size(&e))) {
				damaged(error, "forbidden file name");
				goto fail;
			}
			OpkNode *c = load_node(opk, sqfs_dentry_inode(&e), cname, n, depth + 1, error);
			if (!c)
				goto fail;
			g_ptr_array_add(n->children, c);
		}
		if (err) {
			damaged(error, "unreadable directory");
			goto fail;
		}
		g_ptr_array_sort(n->children, by_name);
	}
	return n;
fail:
	node_free(n);
	return NULL;
}

Opk *opk_open(const char *path, GError **error)
{
	struct stat st;
	Opk *opk = g_new0(Opk, 1);
	opk->path = g_strdup(path);
	/* O_NONBLOCK: do not hang when given a pipe */
	opk->fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (opk->fd < 0 || fstat(opk->fd, &st) < 0) {
		int e = errno;
		g_set_error_literal(error, G_FILE_ERROR, g_file_error_from_errno(e), g_strerror(e));
		goto fail;
	}
	if (!S_ISREG(st.st_mode)) {
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_FORMAT, "Not a regular file");
		goto fail;
	}
	opk->file_size = st.st_size;

	switch (sqfs_init(&opk->fs, opk->fd, 0)) {
	case SQFS_OK:
		break;
	case SQFS_BADFORMAT:
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_FORMAT,
			"Not an OPK package (no squashfs image found)");
		goto fail;
	case SQFS_BADVERSION:
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_FORMAT, "Unsupported squashfs version");
		goto fail;
	case SQFS_BADCOMP: {
		const char *c = sqfs_compression_name(sqfs_compression(&opk->fs));
		g_set_error(error, OPK_ERROR, OPK_ERROR_FORMAT,
			"Unsupported compression: %s", c ? c : "unknown");
		goto fail;
	}
	default:
		damaged(error, "unreadable header");
		goto fail;
	}
	opk->ready = TRUE;
	opk->root = load_node(opk, sqfs_inode_root(&opk->fs), "", NULL, 0, error);
	if (!opk->root)
		goto fail;
	if (!S_ISDIR(opk->root->mode)) {
		damaged(error, "no root directory");
		goto fail;
	}
	return opk;
fail:
	opk_close(opk);
	return NULL;
}

void opk_close(Opk *opk)
{
	if (!opk)
		return;
	node_free(opk->root);
	if (opk->ready)
		sqfs_destroy(&opk->fs);
	if (opk->fd >= 0)
		close(opk->fd);
	g_free(opk->path);
	g_free(opk);
}

OpkNode *opk_root(Opk *opk) { return opk->root; }
const char *opk_path(Opk *opk) { return opk->path; }
guint opk_block_size(Opk *opk) { return opk->fs.sb.block_size; }
guint64 opk_file_size(Opk *opk) { return opk->file_size; }
guint64 opk_content_size(Opk *opk) { return opk->content_size; }

const char *opk_compression(Opk *opk)
{
	const char *c = sqfs_compression_name(sqfs_compression(&opk->fs));
	return !c ? "unknown" : !strcmp(c, "zlib") ? "gzip" : c;
}

static OpkNode *lookup(OpkNode *root, OpkNode *dir, const char *path, int *links)
{
	g_auto(GStrv) parts = g_strsplit(path, "/", -1);
	OpkNode *n = *path == '/' ? root : dir;
	for (char **p = parts; *p; p++) {
		if (!**p || !strcmp(*p, "."))
			continue;
		if (!n->children)
			return NULL;
		if (!strcmp(*p, "..")) {
			n = n->parent ? n->parent : root;
			continue;
		}
		OpkNode *found = NULL;
		for (guint i = 0; i < n->children->len && !found; i++) {
			OpkNode *c = n->children->pdata[i];
			if (!strcmp(c->name, *p))
				found = c;
		}
		if (found && found->target)
			found = ++*links > MAX_LINKS ? NULL : lookup(root, n, found->target, links);
		if (!found)
			return NULL;
		n = found;
	}
	return n;
}

OpkNode *opk_lookup(Opk *opk, const char *path)
{
	int links = 0;
	return lookup(opk->root, opk->root, path, &links);
}

char *opk_node_path(const OpkNode *node)
{
	if (!node->parent)
		return g_strdup("");
	g_autofree char *up = opk_node_path(node->parent);
	return *up ? g_strconcat(up, "/", node->name, NULL) : g_strdup(node->name);
}

static gboolean get_file(Opk *opk, const OpkNode *node, sqfs_inode *inode, GError **error)
{
	if (S_ISREG(node->mode) && !sqfs_inode_get(&opk->fs, inode, node->inode))
		return TRUE;
	g_set_error(error, OPK_ERROR, OPK_ERROR_READ, "Cannot read %s", node->name);
	return FALSE;
}

static gssize read_at(Opk *opk, const OpkNode *node, sqfs_inode *inode,
	void *buf, gsize len, guint64 offset, GError **error)
{
	gsize done = 0;
	if (offset >= node->size)
		return 0;
	len = MIN(len, node->size - offset);
	while (done < len) {
		sqfs_off_t n = len - done;
		if (sqfs_read_range(&opk->fs, inode, offset + done, &n, (char *)buf + done) || n <= 0) {
			g_set_error(error, OPK_ERROR, OPK_ERROR_READ,
				"Cannot read %s: the package is damaged", node->name);
			return -1;
		}
		done += n;
	}
	return done;
}

gssize opk_pread(Opk *opk, const OpkNode *node, void *buf, gsize len,
	guint64 offset, GError **error)
{
	sqfs_inode inode;
	if (!get_file(opk, node, &inode, error))
		return -1;
	return read_at(opk, node, &inode, buf, len, offset, error);
}

GBytes *opk_read(Opk *opk, const OpkNode *node, gsize max, GError **error)
{
	/* Grow step by step: the size in a damaged image cannot be trusted. */
	const gsize step = 1 << 20;
	GByteArray *a = g_byte_array_new();
	sqfs_inode inode;
	gsize want = MIN(node->size, max);
	if (!get_file(opk, node, &inode, error))
		goto fail;
	while (a->len < want) {
		gsize pos = a->len, len = MIN(step, want - pos);
		g_byte_array_set_size(a, pos + len);
		if (read_at(opk, node, &inode, a->data + pos, len, pos, error) != (gssize)len)
			goto fail;
	}
	return g_byte_array_free_to_bytes(a);
fail:
	g_byte_array_unref(a);
	return NULL;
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

	sqfs_inode inode;
	if (!get_file(x->opk, n, &inode, error))
		return FALSE;
	int fd = openat(dir, n->name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
		return io_fail(error, "create", n->name);
	for (guint64 pos = 0; pos < n->size;) {
		gssize got = read_at(x->opk, n, &inode, x->buf, COPY_BUF, pos, error);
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
