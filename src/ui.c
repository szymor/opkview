/* Logic shared by the GTK and the Win32 interface. */
#include "info.h"
#include "plat.h"

#include <string.h>

#define MAX_TEXT (1024 * 1024)
#define MAX_IMAGE (32 * 1024 * 1024)

/* --- previews --- */

static void preview_file(OpkInfo *info, OpkNode *n, Preview *p)
{
	OpkBinary *b = opk_binary_load(info->opk, n);
	g_autoptr(GError) err = NULL;
	GString *s = g_string_new(NULL);
	if (b->kind == KIND_IMAGE && n->size <= MAX_IMAGE) {
		p->image = opk_read(info->opk, n, MAX_IMAGE, &err);
	} else if (b->kind == KIND_TEXT || b->kind == KIND_SCRIPT) {
		g_autoptr(GBytes) data = opk_read(info->opk, n, MAX_TEXT, &err);
		if (data) {
			gsize len;
			const void *d = g_bytes_get_data(data, &len);
			g_autofree char *text = text_to_utf8(d ? d : "", len);
			g_string_append(s, len ? text : "The file is empty.");
			if (n->size > MAX_TEXT)
				g_string_append(s, "\n\n[Only the beginning is shown.]");
		}
	}
	if (err) {
		g_string_append(s, err->message);
	} else if (!s->len) {
		g_autofree char *path = node_display_path(n);
		g_autofree char *size = size_text(n->size);
		g_string_append_printf(s, "%s\n%s, %s\n", path, b->desc, size);
		if (b->elf && b->elf->needed->len) {
			g_string_append(s, "\nLibraries:\n");
			for (guint i = 0; i < b->elf->needed->len; i++)
				g_string_append_printf(s, "  %s\n", (char *)b->elf->needed->pdata[i]);
		}
	}
	opk_binary_free(b);
	p->text = g_string_free(s, FALSE);
}

Preview *preview_load(OpkInfo *info, OpkNode *n)
{
	Preview *p = g_new0(Preview, 1);
	OpkNode *real = n;
	if (n->target) {
		g_autofree char *path = opk_node_path(n);
		real = opk_lookup(info->opk, path);
	}
	if (!real) {
		g_autofree char *t = g_filename_display_name(n->target);
		p->text = g_strdup_printf("Link to %s, which is not in the package.", t);
	} else if (real->children) {
		p->text = g_strdup_printf("Folder with %u items.", real->children->len);
	} else {
		preview_file(info, real, p);
	}
	return p;
}

void preview_free(Preview *p)
{
	if (!p)
		return;
	g_free(p->text);
	if (p->image)
		g_bytes_unref(p->image);
	g_free(p);
}

int preview_zoom(int width, int height, int target)
{
	return MAX(1, target / MAX(1, MAX(width, height)));
}

gboolean image_size_ok(gint64 width, gint64 height)
{
	return width > 0 && height > 0 && width < 32768 && height < 32768 && width * height <= 50 * 1000 * 1000;
}

char *problems_text(OpkInfo *info, guint *count)
{
	GPtrArray *issues = opk_check(info);
	GString *s = g_string_new(NULL);
	issues_text(issues, s);
	*count = issues->len;
	if (!issues->len)
		g_string_append(s, "No problems found.");
	g_ptr_array_unref(issues);
	return g_string_free(s, FALSE);
}

char *compat_text(const Device *d, OpkInfo *info)
{
	GPtrArray *issues = device_check(d, info);
	GString *s = g_string_new(device_verdict(issues));
	g_string_append(s, "\n\n");
	issues_text(issues, s);
	g_ptr_array_unref(issues);
	return g_string_free(s, FALSE);
}

char *library_item_note(const LibraryItem *i)
{
	return i->error ? g_strdup(i->error) :
		i->same_file ? g_strdup_printf("identical file (group %d)", i->same_file) :
		i->same_app ? g_strdup_printf("same application (group %d)", i->same_app) : NULL;
}

gboolean extract_would_replace(OpkNode *node, const char *dest)
{
	guint total = node->parent ? 1 : node->children->len;
	for (guint i = 0; i < total; i++) {
		OpkNode *c = node->parent ? node : node->children->pdata[i];
		g_autofree char *path = g_build_filename(dest, c->name, NULL);
		if (g_file_test(path, G_FILE_TEST_EXISTS) || g_file_test(path, G_FILE_TEST_IS_SYMLINK))
			return TRUE;
	}
	return FALSE;
}

/* --- editing --- */

const DraftField draft_fields[DRAFT_FIELDS] = {
	{ "Name", "Name", NULL }, { "Comment", "Comment", NULL }, { "Version", "Version", NULL },
	{ "Exec", "Command", NULL }, { "Icon", "Icon name", NULL }, { "Categories", "Categories", "games;" },
	{ "X-OD-Manual", "Manual", NULL }, { "MimeType", "Opens types", NULL },
	{ "Terminal", "Terminal", "true or false" },
};

Draft *draft_new(OpkInfo *info)
{
	Draft *d = g_new0(Draft, 1);
	d->path = g_strdup(opk_path(info->opk));
	d->files = g_ptr_array_new_with_free_func(g_free);
	d->old = g_ptr_array_new_with_free_func(g_free);
	d->text = g_ptr_array_new_with_free_func(g_free);
	for (guint i = 0; i < info->apps->len; i++) {
		OpkApp *a = info->apps->pdata[i];
		g_ptr_array_add(d->files, g_strdup(a->node->name));
		g_ptr_array_add(d->old, g_strdup(a->text));
		g_ptr_array_add(d->text, g_strdup(a->text));
	}
	return d;
}

void draft_free(Draft *d)
{
	if (!d)
		return;
	g_free(d->path);
	g_ptr_array_unref(d->files);
	g_ptr_array_unref(d->old);
	g_ptr_array_unref(d->text);
	g_free(d);
}

char *draft_get(Draft *d, int field)
{
	char *v = desktop_get(d->text->pdata[d->current], draft_fields[field].key);
	return v ? v : g_strdup("");
}

void draft_set(Draft *d, int field, const char *value)
{
	g_autofree char *old = draft_get(d, field);
	g_autofree char *new = g_strdelimit(g_strdup(value), "\r\n", ' ');
	g_strstrip(new);
	if (!strcmp(old, new))
		return;
	char *t = desktop_set(d->text->pdata[d->current], draft_fields[field].key, new);
	g_free(d->text->pdata[d->current]);
	d->text->pdata[d->current] = t;
}

static GBytes *read_file(const char *path, GError **error)
{
	char *data;
	gsize len;
	return g_file_get_contents(path, &data, &len, error) ? g_bytes_new_take(data, len) : NULL;
}

GPtrArray *draft_finish(Draft *d, const char *image, GError **error)
{
	GPtrArray *edits = g_ptr_array_new_with_free_func((GDestroyNotify)opk_edit_free);
	const char *problem = NULL;
	if (image) {
		const int icon_field = 4;
		g_autofree char *icon = draft_get(d, icon_field);
		if (!*icon) {
			g_free(icon);
			icon = g_strdup("icon");
			draft_set(d, icon_field, icon);
		}
		g_autoptr(GBytes) b = read_file(image, error);
		if (!b) {
			g_ptr_array_unref(edits);
			return NULL;
		}
		if (strpbrk(icon, "/\\"))
			problem = "The icon name cannot contain a slash.";
		else if (g_bytes_get_size(b) < 8 || memcmp(g_bytes_get_data(b, NULL), "\x89PNG\r\n\x1a\n", 8))
			problem = "The new icon must be a PNG image.";
		else {
			g_autofree char *name = g_strconcat(icon, ".png", NULL);
			g_ptr_array_add(edits, opk_edit_new(name, b));
		}
	}
	for (guint i = 0; i < d->files->len; i++) {
		if (!strcmp(d->old->pdata[i], d->text->pdata[i]))
			continue;
		g_autoptr(GBytes) b = g_bytes_new(d->text->pdata[i], strlen(d->text->pdata[i]));
		g_ptr_array_add(edits, opk_edit_new(d->files->pdata[i], b));
	}
	if (!problem && !edits->len)
		problem = "Nothing was changed.";
	if (problem) {
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_ARG, problem);
		g_ptr_array_unref(edits);
		return NULL;
	}
	return edits;
}
