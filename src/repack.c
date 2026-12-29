#include "info.h"
#include "plat.h"
#include "write.h"

#include <string.h>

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

/* --- where file contents come from --- */

static gboolean read_package(NewNode *n, void *buf, gsize len, guint64 offset, GError **error)
{
	gssize got = opk_pread(n->owner, n->data, buf, len, offset, error);
	if (got >= 0 && got != (gssize)len)
		g_set_error(error, OPK_ERROR, OPK_ERROR_READ, "Cannot read %s", n->name);
	return got == (gssize)len;
}

static gboolean read_bytes(NewNode *n, void *buf, gsize len, guint64 offset, GError **error)
{
	memcpy(buf, (const char *)g_bytes_get_data(n->data, NULL) + offset, len);
	return TRUE;
}

/* data is the path; owner keeps the file open until the last byte was read */
static gboolean read_disk(NewNode *n, void *buf, gsize len, guint64 offset, GError **error)
{
	if (!offset)
		n->owner = plat_open(n->data, "rb");
	FILE *f = n->owner;
	gboolean ok = f && fread(buf, 1, len, f) == len;
	if (f && (!ok || offset + len == n->size)) {
		/* a file that grew meanwhile would be cut */
		ok = ok && fgetc(f) == EOF;
		fclose(f);
		n->owner = NULL;
	}
	if (!ok) {
		g_autofree char *shown = g_filename_display_name(n->data);
		g_set_error(error, OPK_ERROR, OPK_ERROR_READ, "Cannot read %s, or it is changing", shown);
	}
	return ok;
}

/* --- building the new tree --- */

static NewNode *copy_tree(Opk *opk, OpkNode *n, GError **error)
{
	if (!n->children && !n->target && !S_ISREG(n->mode)) {
		g_autofree char *path = node_display_path(n);
		g_set_error(error, OPK_ERROR, OPK_ERROR_PACK, "%s is a device or another special file", path);
		return NULL;
	}
	NewNode *c = new_node(n->name, n->mode, n->mtime);
	c->size = n->size;
	c->target = g_strdup(n->target);
	c->read = read_package;
	c->owner = opk;
	c->data = n;
	for (guint i = 0; n->children && i < n->children->len; i++) {
		NewNode *k = copy_tree(opk, n->children->pdata[i], error);
		if (!k) {
			new_node_free(c);
			return NULL;
		}
		g_ptr_array_add(c->children, k);
	}
	return c;
}

static NewNode *child(NewNode *dir, const char *name, guint *index)
{
	for (guint i = 0; dir->children && i < dir->children->len; i++) {
		NewNode *c = dir->children->pdata[i];
		if (!strcmp(c->name, name)) {
			if (index)
				*index = i;
			return c;
		}
	}
	return NULL;
}

/* Finds the folder that will hold path, going through links like the package does. */
static NewNode *edit_folder(NewNode *root, Opk *opk, const char *path, char **name)
{
	g_auto(GStrv) parts = g_strsplit(path, "/", -1);
	guint n = g_strv_length(parts);
	if (g_strv_contains((const char *const *)parts, "..") || g_strv_contains((const char *const *)parts, ".") ||
	    g_strv_contains((const char *const *)parts, ""))
		return NULL;
	*name = g_strdup(parts[n - 1]);
	g_autofree char *up = g_strndup(path, n > 1 ? strlen(path) - strlen(*name) - 1 : 0);
	OpkNode *dir = opk_lookup(opk, up);
	if (!dir || !dir->children)
		return NULL;
	g_autofree char *real = opk_node_path(dir);
	g_auto(GStrv) steps = g_strsplit(real, "/", -1);
	for (char **s = steps; root && *s && **s; s++)
		root = child(root, *s, NULL);
	return root;
}

static gboolean apply(NewNode *root, Opk *opk, OpkEdit *e, GError **error)
{
	g_autofree char *name = NULL;
	NewNode *dir = edit_folder(root, opk, e->path, &name), *old;
	guint i;
	mode_t mode = S_IFREG | 0644;
	if (!dir) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_ARG, "There is no folder for %s in the package", e->path);
		return FALSE;
	}
	if ((old = child(dir, name, &i))) {
		if (old->children) {
			g_set_error(error, OPK_ERROR, OPK_ERROR_ARG, "%s is a folder", e->path);
			return FALSE;
		}
		if (S_ISREG(old->mode))
			mode = old->mode;
		g_ptr_array_remove_index(dir->children, i);
	}
	if (e->data) {
		NewNode *n = new_node(name, mode, g_get_real_time() / G_USEC_PER_SEC);
		n->size = g_bytes_get_size(e->data);
		n->read = read_bytes;
		n->data = g_bytes_ref(e->data);
		n->free_data = (GDestroyNotify)g_bytes_unref;
		g_ptr_array_add(dir->children, n);
	}
	return TRUE;
}

static NewNode *load_folder(const char *path, const char *name, int depth, GCancellable *cancel, GError **error)
{
	PlatStat st;
	g_autofree char *shown = g_filename_display_name(path);
	if (g_cancellable_set_error_if_cancelled(cancel, error))
		return NULL;
	if (depth > 60 || !plat_stat(path, &st)) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_READ, "Cannot read %s", shown);
		return NULL;
	}
	if (!S_ISDIR(st.mode) && !S_ISREG(st.mode) && !S_ISLNK(st.mode)) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_PACK, "%s is a device or another special file", shown);
		return NULL;
	}
	NewNode *n = new_node(name, st.mode, st.mtime);
	n->target = st.target;
	n->size = S_ISREG(st.mode) ? st.size : 0;
	if (S_ISREG(st.mode)) {
		n->read = read_disk;
		n->data = g_strdup(path);
		n->free_data = g_free;
	}
	if (S_ISDIR(st.mode)) {
		GDir *d = g_dir_open(path, 0, error);
		const char *c;
		while (d && (c = g_dir_read_name(d))) {
			g_autofree char *sub = g_build_filename(path, c, NULL);
			NewNode *k = load_folder(sub, c, depth + 1, cancel, error);
			if (!k) {
				g_dir_close(d);
				d = NULL;
				break;
			}
			g_ptr_array_add(n->children, k);
		}
		if (!d) {
			new_node_free(n);
			return NULL;
		}
		g_dir_close(d);
	}
	return n;
}

/* --- checking the result --- */

static gboolean differs(GError **error, const char *path)
{
	g_autofree char *shown = g_filename_display_name(path);
	if (error && !*error)
		g_set_error(error, OPK_ERROR, OPK_ERROR_PACK,
			"The new package does not match: %s differs. Nothing was changed.", *shown ? shown : "the top folder");
	return FALSE;
}

/* Reads the new package back and compares it with what should be in it. */
static gboolean verify(NewNode *want, Opk *opk, OpkNode *got, GCancellable *cancel, GError **error)
{
	g_autofree char *path = opk_node_path(got);
	if (want->mode != got->mode || g_strcmp0(want->target, got->target) || want->size != got->size ||
	    want->mtime != got->mtime || (want->children ? want->children->len : 0) != (got->children ? got->children->len : 0))
		return differs(error, path);
	if (want->children) {
		/* both are sorted by name */
		for (guint i = 0; i < want->children->len; i++) {
			NewNode *w = want->children->pdata[i];
			OpkNode *g = got->children->pdata[i];
			if (strcmp(w->name, g->name))
				return differs(error, path);
			if (!verify(w, opk, g, cancel, error))
				return FALSE;
		}
	} else if (want->size) {
		const gsize chunk = 128 * 1024;
		g_autofree char *a = g_malloc(chunk), *b = g_malloc(chunk);
		for (guint64 at = 0; at < want->size; at += chunk) {
			gsize len = MIN(chunk, want->size - at);
			if (g_cancellable_set_error_if_cancelled(cancel, error) || !want->read(want, a, len, at, error))
				return FALSE;
			if (opk_pread(opk, got, b, len, at, error) != (gssize)len || memcmp(a, b, len))
				return differs(error, path);
		}
	}
	return TRUE;
}

/* Writes the tree next to dest. Returns the name of the checked file. */
static char *write_checked(NewNode *root, const char *dest, const char *comp, guint block,
	GCancellable *cancel, GError **error)
{
	char *tmp = NULL;
	FILE *f = plat_temp(dest, &tmp, error);
	if (!f)
		return NULL;
	gboolean ok = image_write(root, f, comp, block, cancel, error);
	if (fclose(f) && ok) {
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_PACK, "Cannot write the package: the disk may be full");
		ok = FALSE;
	}
	if (ok) {
		g_autoptr(Opk) check = opk_open(tmp, error);
		ok = check && verify(root, check, opk_root(check), cancel, error);
	}
	if (!ok) {
		plat_remove(tmp);
		g_free(tmp);
		return NULL;
	}
	return tmp;
}

static gboolean finish(char *tmp, const char *dest, GError **error)
{
	gboolean ok = tmp && plat_replace(tmp, dest, error);
	if (tmp && !ok)
		plat_remove(tmp);
	g_free(tmp);
	return ok;
}

gboolean opk_pack(const char *dir, const char *dest, const char *comp, guint block,
	GCancellable *cancel, GError **error)
{
	g_autofree char *full = plat_absolute(dir);
	g_autofree char *out = plat_absolute(dest);
	if (!g_file_test(full, G_FILE_TEST_IS_DIR)) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_ARG, "%s is not a folder", dir);
		return FALSE;
	}
	if (plat_is_inside(out, full)) {
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_ARG,
			"The new package cannot be inside the folder being packed");
		return FALSE;
	}
	NewNode *root = load_folder(full, "", 0, cancel, error);
	if (!root)
		return FALSE;
	char *tmp = write_checked(root, out, comp ? comp : "gzip", block, cancel, error);
	new_node_free(root);
	return finish(tmp, out, error);
}

gboolean opk_repack(const char *src, const char *dest, GPtrArray *edits,
	GCancellable *cancel, GError **error)
{
	Opk *old = opk_open(src, error);
	if (!old)
		return FALSE;
	g_autofree char *out = plat_absolute(dest);
	const char *comp = opk_compression(old);
	NewNode *root = copy_tree(old, opk_root(old), error);
	gboolean ok = root != NULL;
	char *tmp = NULL;
	for (guint i = 0; ok && i < edits->len; i++)
		ok = apply(root, old, edits->pdata[i], error);
	if (ok)
		tmp = write_checked(root, out, image_can_compress(comp) ? comp : "gzip",
			opk_block_size(old), cancel, error);
	new_node_free(root);
	/* close it before it is replaced: Windows insists */
	opk_close(old);
	return finish(tmp, out, error);
}
