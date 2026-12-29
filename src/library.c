#include "info.h"

#include <string.h>

#define MAX_ICON (1024 * 1024)

void library_item_free(LibraryItem *i)
{
	if (!i)
		return;
	char *strings[] = { i->path, i->title, i->platforms, i->categories, i->version, i->error, i->hash };
	for (gsize n = 0; n < G_N_ELEMENTS(strings); n++)
		g_free(strings[n]);
	if (i->icon)
		g_bytes_unref(i->icon);
	g_free(i);
}

static gboolean find(const char *dir, GPtrArray *paths, int depth, GCancellable *cancel, GError **error)
{
	GDir *d = g_dir_open(dir, 0, error);
	const char *name;
	if (!d)
		return FALSE;
	while ((name = g_dir_read_name(d)) && !g_cancellable_is_cancelled(cancel)) {
		char *path = g_build_filename(dir, name, NULL);
		gsize len = strlen(name);
		gboolean is_dir = g_file_test(path, G_FILE_TEST_IS_DIR);
		if (!is_dir && len > 4 && !g_ascii_strcasecmp(name + len - 4, ".opk")) {
			g_ptr_array_add(paths, path);
			continue;
		}
		/* unreadable subfolders and link loops are not worth stopping for */
		if (is_dir && depth < 16 && !g_file_test(path, G_FILE_TEST_IS_SYMLINK))
			find(path, paths, depth + 1, cancel, NULL);
		g_free(path);
	}
	g_dir_close(d);
	return TRUE;
}

static LibraryItem *load(char *path)
{
	g_autoptr(GError) err = NULL;
	LibraryItem *it = g_new0(LibraryItem, 1);
	it->path = path;
	g_autoptr(OpkInfo) info = opk_info_load(path, &err);
	if (!info) {
		it->title = g_filename_display_basename(path);
		it->error = g_strdup(err->message);
		return it;
	}
	it->title = opk_info_title(info);
	it->platforms = opk_info_platforms(info);
	it->size = opk_file_size(info->opk);
	if (info->apps->len) {
		OpkApp *a = info->apps->pdata[0];
		it->categories = g_strdup(a->categories);
		it->version = g_strdup(a->version);
	}
	OpkNode *icon = opk_info_icon(info);
	if (icon && icon->size <= MAX_ICON)
		it->icon = opk_read(info->opk, icon, MAX_ICON, NULL);
	return it;
}

static char *hash_file(const char *path, GCancellable *cancel)
{
	g_autoptr(GFile) f = g_file_new_for_path(path);
	g_autoptr(GFileInputStream) in = g_file_read(f, cancel, NULL);
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autofree char *buf = g_malloc(65536);
	gssize n = -1;
	while (in && (n = g_input_stream_read(G_INPUT_STREAM(in), buf, 65536, cancel, NULL)) > 0)
		g_checksum_update(sum, (guchar *)buf, n);
	return n == 0 ? g_strdup(g_checksum_get_string(sum)) : NULL;
}

static int by_title(gconstpointer a, gconstpointer b)
{
	const LibraryItem *x = *(LibraryItem *const *)a, *y = *(LibraryItem *const *)b;
	int c = g_utf8_collate(x->title, y->title);
	return c ? c : strcmp(x->path, y->path);
}

/* Gives items with the same key a common number; items without a key get 0. */
static void group(GPtrArray *items, char *(*key)(LibraryItem *), gsize field)
{
	g_autoptr(GHashTable) first = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	int next = 0;
	for (guint i = 0; i < items->len; i++) {
		LibraryItem *it = items->pdata[i], *other;
		char *k = key(it);
		if (!k)
			continue;
		if ((other = g_hash_table_lookup(first, k))) {
			int *g = &G_STRUCT_MEMBER(int, other, field);
			if (!*g)
				*g = ++next;
			G_STRUCT_MEMBER(int, it, field) = *g;
			g_free(k);
		} else {
			g_hash_table_insert(first, k, it);
		}
	}
}

static char *hash_key(LibraryItem *it) { return g_strdup(it->hash); }

static char *app_key(LibraryItem *it)
{
	if (it->error || !it->platforms)
		return NULL;
	g_autofree char *t = g_utf8_casefold(it->title, -1);
	return g_strconcat(t, "\n", it->platforms, NULL);
}

GPtrArray *library_scan(const char *dir, GCancellable *cancel, GError **error)
{
	g_autoptr(GPtrArray) paths = g_ptr_array_new();
	if (!find(dir, paths, 0, cancel, error))
		return NULL;
	GPtrArray *items = g_ptr_array_new_with_free_func((GDestroyNotify)library_item_free);
	g_autoptr(GHashTable) sizes = g_hash_table_new(g_direct_hash, g_direct_equal);
	for (guint i = 0; i < paths->len; i++) {
		if (g_cancellable_is_cancelled(cancel)) {
			g_free(paths->pdata[i]);
			continue;
		}
		LibraryItem *it = load(paths->pdata[i]);
		g_ptr_array_add(items, it);
		if (it->error)
			continue;
		/* hash only files that share their size with another one */
		gpointer k = GSIZE_TO_POINTER((gsize)it->size);
		LibraryItem *other = g_hash_table_lookup(sizes, k);
		if (!other) {
			g_hash_table_insert(sizes, k, it);
		} else {
			if (!other->hash)
				other->hash = hash_file(other->path, cancel);
			it->hash = hash_file(it->path, cancel);
		}
	}
	if (g_cancellable_set_error_if_cancelled(cancel, error)) {
		g_ptr_array_unref(items);
		return NULL;
	}
	g_ptr_array_sort(items, by_title);
	group(items, hash_key, G_STRUCT_OFFSET(LibraryItem, same_file));
	group(items, app_key, G_STRUCT_OFFSET(LibraryItem, same_app));
	return items;
}

gboolean library_item_matches(const LibraryItem *i, const char *query)
{
	if (!query || !*query)
		return TRUE;
	g_autofree char *shown = g_filename_display_basename(i->path);
	g_autofree char *all = g_strjoin("\n", i->title, shown, i->platforms ? i->platforms : "",
		i->categories ? i->categories : "", NULL);
	g_autofree char *hay = g_utf8_casefold(all, -1);
	g_autofree char *q = g_utf8_casefold(query, -1);
	g_auto(GStrv) words = g_strsplit(q, " ", -1);
	for (char **w = words; *w; w++)
		if (!strstr(hay, *w))
			return FALSE;
	return TRUE;
}
