#include "info.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

OpkEdit *opk_edit_new(const char *path, GBytes *data)
{
	OpkEdit *e = g_new0(OpkEdit, 1);
	e->path = g_strdup(path);
	e->data = data ? g_bytes_ref(data) : NULL;
	return e;
}

void opk_edit_free(OpkEdit *e)
{
	if (!e)
		return;
	g_free(e->path);
	if (e->data)
		g_bytes_unref(e->data);
	g_free(e);
}

static void remove_tree(int parent, const char *name)
{
	if (unlinkat(parent, name, 0) == 0 || (errno != EISDIR && errno != EPERM))
		return;
	/* folders in the package may be read-only */
	fchmodat(parent, name, 0700, 0);
	int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return;
	g_autofree char *self = g_strdup_printf("/proc/self/fd/%d", fd);
	GDir *d = g_dir_open(self, 0, NULL);
	const char *child;
	while (d && (child = g_dir_read_name(d)))
		remove_tree(fd, child);
	if (d)
		g_dir_close(d);
	close(fd);
	unlinkat(parent, name, AT_REMOVEDIR);
}

static gboolean run_mksquashfs(const char *dir, const char *out, const char *comp, guint block,
	GCancellable *cancel, GError **error)
{
	g_autofree char *bs = g_strdup_printf("%u", block ? block : 131072);
	const char *argv[] = { "mksquashfs", dir, out, "-noappend", "-all-root", "-no-xattrs",
		"-no-progress", "-comp", comp, "-b", bs, NULL };
	g_autoptr(GSubprocess) p = g_subprocess_newv(argv,
		G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE, error);
	g_autofree char *msg = NULL;
	if (!p) {
		if (error && g_error_matches(*error, G_SPAWN_ERROR, G_SPAWN_ERROR_NOENT)) {
			g_clear_error(error);
			g_set_error_literal(error, OPK_ERROR, OPK_ERROR_PACK,
				"mksquashfs was not found. Install squashfs-tools to write packages.");
		}
		return FALSE;
	}
	if (!g_subprocess_communicate_utf8(p, NULL, cancel, NULL, &msg, error)) {
		g_subprocess_force_exit(p);
		g_subprocess_wait(p, NULL, NULL);
		return FALSE;
	}
	if (!g_subprocess_get_successful(p)) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_PACK, "mksquashfs failed: %s",
			msg && *g_strstrip(msg) ? msg : "unknown reason");
		return FALSE;
	}
	return TRUE;
}

static OpkEdit *find_edit(GPtrArray *edits, const char *path)
{
	for (guint i = 0; edits && i < edits->len; i++) {
		OpkEdit *e = edits->pdata[i];
		if (!strcmp(e->path, path))
			return e;
	}
	return NULL;
}

static guint count(OpkNode *n)
{
	guint c = 1;
	for (guint i = 0; n->children && i < n->children->len; i++)
		c += count(n->children->pdata[i]);
	return c;
}

/* mksquashfs only warns about files it cannot read, so compare the result. */
static gboolean verify(Opk *old, OpkNode *dir, Opk *new, GPtrArray *edits,
	guint *seen, GCancellable *cancel, GError **error)
{
	for (guint i = 0; i < dir->children->len; i++) {
		OpkNode *a = dir->children->pdata[i];
		g_autofree char *path = opk_node_path(a);
		if (find_edit(edits, path))
			continue;
		/* not opk_lookup(path): that would follow a link */
		g_autofree char *up = opk_node_path(dir);
		OpkNode *updir = opk_lookup(new, up), *b = NULL;
		for (guint j = 0; updir && updir->children && j < updir->children->len; j++)
			if (!strcmp(((OpkNode *)updir->children->pdata[j])->name, a->name))
				b = updir->children->pdata[j];
		gboolean ok = b && (a->mode & ~07000) == (b->mode & ~07000) && !g_strcmp0(a->target, b->target);
		if (ok && S_ISREG(a->mode)) {
			GError *err = NULL;
			ok = opk_same_content(old, a, new, b, cancel, &err);
			if (err) {
				g_propagate_error(error, err);
				return FALSE;
			}
		}
		if (!ok) {
			g_autofree char *shown = g_filename_display_name(path);
			g_set_error(error, OPK_ERROR, OPK_ERROR_PACK,
				"The new package does not match: %s differs. Nothing was changed.", shown);
			return FALSE;
		}
		++*seen;
		if (a->children && !verify(old, a, new, edits, seen, cancel, error))
			return FALSE;
	}
	return TRUE;
}

static gboolean apply(const char *root, Opk *opk, OpkEdit *e, GError **error)
{
	g_autofree char *full = g_build_filename(root, e->path, NULL);
	g_autofree char *name = g_path_get_basename(e->path);
	g_autofree char *up = g_path_get_dirname(e->path);
	OpkNode *dir = opk_lookup(opk, up), *old = NULL;
	g_auto(GStrv) parts = g_strsplit(e->path, "/", -1);
	if (*e->path == '/' || g_strv_contains((const char *const *)parts, "..") || !dir || !dir->children) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_ARG, "There is no folder for %s in the package", e->path);
		return FALSE;
	}
	/* the real folder, in case the path went through a link */
	g_autofree char *real = opk_node_path(dir);
	g_free(full);
	full = g_build_filename(root, real, name, NULL);
	for (guint i = 0; i < dir->children->len; i++)
		if (!strcmp(((OpkNode *)dir->children->pdata[i])->name, name))
			old = dir->children->pdata[i];

	g_autofree char *folder = g_path_get_dirname(full);
	g_chmod(folder, 0700);
	gboolean ok = TRUE;
	if (g_unlink(full) < 0 && errno != ENOENT) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_PACK, "Cannot replace %s: %s", e->path, g_strerror(errno));
		ok = FALSE;
	} else if (e->data) {
		gsize len;
		const char *p = g_bytes_get_data(e->data, &len);
		ok = g_file_set_contents(full, p ? p : "", len, error);
		g_chmod(full, old && S_ISREG(old->mode) ? old->mode & 0777 : 0644);
	}
	g_chmod(folder, dir->parent ? dir->mode & 0777 : 0755);
	return ok;
}

/* A new file next to dest, so that it can be renamed over it. */
static char *temp_beside(const char *dest, GError **error)
{
	char *tmp = g_strconcat(dest, ".XXXXXX", NULL);
	int fd = g_mkstemp_full(tmp, O_RDWR | O_CLOEXEC, 0600);
	if (fd < 0) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_PACK, "Cannot write to %s: %s", dest, g_strerror(errno));
		g_free(tmp);
		return NULL;
	}
	close(fd);
	return tmp;
}

static gboolean finish(char *tmp, const char *dest, GError **error)
{
	GStatBuf st;
	mode_t mode = 0644;
	/* writing through a link must not replace the link itself */
	g_autofree char *real = realpath(dest, NULL);
	if (g_stat(dest, &st) == 0)
		mode = st.st_mode & 0777;
	g_chmod(tmp, mode);
	if (g_rename(tmp, real ? real : dest) < 0) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_PACK, "Cannot write %s: %s", dest, g_strerror(errno));
		return FALSE;
	}
	return TRUE;
}

gboolean opk_pack(const char *dir, const char *dest, const char *comp, guint block,
	GCancellable *cancel, GError **error)
{
	g_autofree char *full = g_canonicalize_filename(dir, NULL);
	g_autofree char *out = g_canonicalize_filename(dest, NULL);
	g_autofree char *inside = g_strconcat(full, "/", NULL);
	if (!g_file_test(full, G_FILE_TEST_IS_DIR)) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_ARG, "%s is not a folder", dir);
		return FALSE;
	}
	if (g_str_has_prefix(out, inside)) {
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_ARG,
			"The new package cannot be inside the folder being packed");
		return FALSE;
	}
	g_autofree char *tmp = temp_beside(out, error);
	if (!tmp)
		return FALSE;
	gboolean ok = run_mksquashfs(full, tmp, comp ? comp : "gzip", block, cancel, error);
	if (ok) {
		g_autoptr(Opk) check = opk_open(tmp, error);
		ok = check && finish(tmp, out, error);
	}
	if (!ok)
		g_unlink(tmp);
	return ok;
}

gboolean opk_repack(const char *src, const char *dest, GPtrArray *edits,
	GCancellable *cancel, GError **error)
{
	g_autoptr(Opk) old = opk_open(src, error);
	if (!old)
		return FALSE;
	g_autofree char *out = g_canonicalize_filename(dest, NULL);
	g_autofree char *work = g_dir_make_tmp("opkview-XXXXXX", error);
	if (!work)
		return FALSE;
	g_autofree char *tmp = temp_beside(out, error);
	/* squashfs-tools cannot write the old LZMA format by default */
	const char *comp = opk_compression(old);
	if (!strcmp(comp, "lzma"))
		comp = "xz";

	gboolean ok = tmp && opk_extract(old, opk_root(old), work, OPK_EXTRACT_STRICT, NULL, cancel, error);
	g_chmod(work, (opk_root(old)->mode & 0777) | 0700);
	for (guint i = 0; ok && i < edits->len; i++)
		ok = apply(work, old, edits->pdata[i], error);
	ok = ok && run_mksquashfs(work, tmp, comp, opk_block_size(old), cancel, error);
	if (ok) {
		g_autoptr(Opk) new = opk_open(tmp, error);
		guint seen = 1, extra = 0;
		ok = new && verify(old, opk_root(old), new, edits, &seen, cancel, error);
		for (guint i = 0; ok && i < edits->len; i++)
			extra += ((OpkEdit *)edits->pdata[i])->data != NULL;
		if (ok && count(opk_root(new)) != seen + extra) {
			g_set_error_literal(error, OPK_ERROR, OPK_ERROR_PACK,
				"The new package does not match the old one. Nothing was changed.");
			ok = FALSE;
		}
	}
	ok = ok && finish(tmp, out, error);
	if (!ok && tmp)
		g_unlink(tmp);
	remove_tree(AT_FDCWD, work);
	return ok;
}
