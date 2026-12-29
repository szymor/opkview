#include "plat.h"

#include <string.h>

#include <dir.h>
#include <file.h>
#include <fs.h>

/* Limits against damaged or hostile images, far above any real package. */
#define MAX_DEPTH 64
#define MAX_NODES 500000
#define MAX_LINKS 16

struct Opk {
	sqfs fs;
	sqfs_fd_t fd;
	gboolean is_open;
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
	Opk *opk = g_new0(Opk, 1);
	opk->path = g_strdup(path);
	opk->is_open = plat_open_image(path, &opk->fd, &opk->file_size, error);
	if (!opk->is_open)
		goto fail;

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
	if (opk->is_open)
		plat_close_image(&opk->fd);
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
