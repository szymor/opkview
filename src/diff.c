#include "info.h"

#include <string.h>

#define CHUNK (128 * 1024)

gboolean opk_same_content(Opk *a, OpkNode *na, Opk *b, OpkNode *nb,
	GCancellable *cancel, GError **error)
{
	if (na->size != nb->size)
		return FALSE;
	g_autofree char *ba = g_malloc(CHUNK), *bb = g_malloc(CHUNK);
	for (guint64 pos = 0; pos < na->size; pos += CHUNK) {
		if (g_cancellable_set_error_if_cancelled(cancel, error))
			return FALSE;
		gssize n = opk_pread(a, na, ba, CHUNK, pos, error);
		if (n < 0 || opk_pread(b, nb, bb, CHUNK, pos, error) != n || memcmp(ba, bb, n))
			return FALSE;
	}
	return TRUE;
}

static void collect(OpkNode *dir, GHashTable *t)
{
	for (guint i = 0; i < dir->children->len; i++) {
		OpkNode *n = dir->children->pdata[i];
		g_hash_table_insert(t, opk_node_path(n), n);
		if (n->children)
			collect(n, t);
	}
}

static const char *type_name(const OpkNode *n)
{
	return n->children ? "folder" : n->target ? "link" : S_ISREG(n->mode) ? "file" : "special file";
}

static void fields(OpkApp *a, OpkApp *b, GString *out)
{
	const struct { const char *name, *a, *b; } f[] = {
		{ "Name", a->name, b->name }, { "Comment", a->comment, b->comment },
		{ "Version", a->version, b->version }, { "Exec", a->exec, b->exec },
		{ "Icon", a->icon, b->icon }, { "Manual", a->manual, b->manual },
		{ "Categories", a->categories, b->categories }, { "MimeType", a->mime, b->mime },
	};
	for (gsize i = 0; i < G_N_ELEMENTS(f); i++)
		if (g_strcmp0(f[i].a, f[i].b))
			g_string_append_printf(out, "    %s: %s -> %s\n", f[i].name,
				f[i].a ? f[i].a : "none", f[i].b ? f[i].b : "none");
}

static OpkApp *app_for(OpkInfo *info, OpkNode *n)
{
	for (guint i = 0; i < info->apps->len; i++)
		if (((OpkApp *)info->apps->pdata[i])->node == n)
			return info->apps->pdata[i];
	return NULL;
}

static void binary_changes(Opk *a, OpkNode *na, Opk *b, OpkNode *nb, GString *out)
{
	OpkBinary *x = opk_binary_load(a, na), *y = opk_binary_load(b, nb);
	if (strcmp(x->desc, y->desc))
		g_string_append_printf(out, "    type: %s -> %s\n", x->desc, y->desc);
	if (x->elf && y->elf) {
		for (int pass = 0; pass < 2; pass++) {
			GPtrArray *have = pass ? x->elf->needed : y->elf->needed;
			GPtrArray *list = pass ? y->elf->needed : x->elf->needed;
			for (guint i = 0; i < list->len; i++)
				if (!g_ptr_array_find_with_equal_func(have, list->pdata[i], g_str_equal, NULL))
					g_string_append_printf(out, "    %s library: %s\n",
						pass ? "new" : "dropped", (char *)list->pdata[i]);
		}
	}
	opk_binary_free(x);
	opk_binary_free(y);
}

static int by_string(gconstpointer a, gconstpointer b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

gboolean opk_diff(OpkInfo *a, OpkInfo *b, GString *out, GCancellable *cancel, GError **error)
{
	g_autoptr(GHashTable) ta = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GHashTable) tb = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	GError *err = NULL;
	guint added = 0, removed = 0, changed = 0;
	collect(opk_root(a->opk), ta);
	collect(opk_root(b->opk), tb);

	g_autoptr(GPtrArray) keys = g_ptr_array_new();
	GHashTableIter it;
	gpointer key;
	g_hash_table_iter_init(&it, ta);
	while (g_hash_table_iter_next(&it, &key, NULL))
		g_ptr_array_add(keys, key);
	g_hash_table_iter_init(&it, tb);
	while (g_hash_table_iter_next(&it, &key, NULL))
		if (!g_hash_table_contains(ta, key))
			g_ptr_array_add(keys, key);
	g_ptr_array_sort(keys, by_string);

	for (guint i = 0; i < keys->len && !err; i++) {
		const char *name = keys->pdata[i];
		OpkNode *x = g_hash_table_lookup(ta, name), *y = g_hash_table_lookup(tb, name);
		g_autofree char *path = g_filename_display_name(name);
		if (!x || !y) {
			OpkNode *n = x ? x : y;
			g_autofree char *size = size_text(n->size);
			g_string_append_printf(out, "%s %s (%s)\n", x ? "removed" : "added  ", path,
				S_ISREG(n->mode) ? size : type_name(n));
			x ? removed++ : added++;
			continue;
		}
		g_autoptr(GString) d = g_string_new(NULL);
		if ((x->mode & S_IFMT) != (y->mode & S_IFMT)) {
			g_string_append_printf(d, "    %s -> %s\n", type_name(x), type_name(y));
		} else {
			if ((x->mode & 07777) != (y->mode & 07777))
				g_string_append_printf(d, "    permissions: %04o -> %04o\n",
					(guint)(x->mode & 07777), (guint)(y->mode & 07777));
			if (g_strcmp0(x->target, y->target))
				g_string_append_printf(d, "    target: %s -> %s\n", x->target, y->target);
			if (S_ISREG(x->mode) && !opk_same_content(a->opk, x, b->opk, y, cancel, &err) && !err) {
				g_autofree char *sx = size_text(x->size), *sy = size_text(y->size);
				if (x->size != y->size)
					g_string_append_printf(d, "    size: %s -> %s\n", sx, sy);
				OpkApp *ax = app_for(a, x), *ay = app_for(b, y);
				if (ax && ay)
					fields(ax, ay, d);
				else
					binary_changes(a->opk, x, b->opk, y, d);
				if (!d->len)
					g_string_append(d, "    contents differ\n");
			}
		}
		if (d->len) {
			g_string_append_printf(out, "changed %s\n%s", path, d->str);
			changed++;
		}
	}
	if (err) {
		g_propagate_error(error, err);
		return FALSE;
	}
	if (!added && !removed && !changed) {
		g_string_append(out, "The contents are identical.\n");
		return FALSE;
	}
	g_string_append_printf(out, "\n%u added, %u removed, %u changed\n", added, removed, changed);
	return TRUE;
}
