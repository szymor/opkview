#include "info.h"

#include <string.h>

#define MAX_DESKTOP (256 * 1024)

typedef struct { Opk *opk; OpkNode *node; } NodeReader;

static gssize read_node(void *ctx, void *buf, gsize len, guint64 offset)
{
	NodeReader *r = ctx;
	return opk_pread(r->opk, r->node, buf, len, offset, NULL);
}

OpkBinary *opk_binary_load(Opk *opk, OpkNode *node)
{
	guint8 head[1024];
	const char *desc = "unreadable file";
	OpkBinary *b = g_new0(OpkBinary, 1);
	b->node = node;
	if (S_ISREG(node->mode)) {
		gssize n = opk_pread(opk, node, head, sizeof head, 0, NULL);
		if (n >= 0)
			b->kind = file_kind(head, n, &desc);
		if (b->kind == KIND_ELF) {
			NodeReader r = { opk, node };
			b->elf = elf_parse(read_node, &r);
		}
		if (b->elf) {
			b->desc = elf_describe(b->elf);
		} else if (b->kind == KIND_SCRIPT) {
			const guint8 *nl = memchr(head, '\n', n);
			g_autofree char *line = text_to_utf8(head + 2, (nl ? nl - head : MIN(n, 100)) - 2);
			b->desc = g_strdup_printf("script for %s", g_strstrip(line));
		}
	} else {
		desc = S_ISDIR(node->mode) ? "folder" : "special file";
	}
	if (!b->desc)
		b->desc = g_strdup(desc);
	return b;
}

void opk_binary_free(OpkBinary *b)
{
	if (!b)
		return;
	g_free(b->desc);
	elf_free(b->elf);
	g_free(b);
}

static void app_free(gpointer p)
{
	OpkApp *a = p;
	char *strings[] = { a->text, a->platform, a->name, a->comment, a->version, a->exec,
		a->icon, a->manual, a->categories, a->mime, a->program };
	for (gsize i = 0; i < G_N_ELEMENTS(strings); i++)
		g_free(strings[i]);
	g_free(a);
}

static char *get(const char *text, const char *key)
{
	char *v = desktop_get(text, key);
	if (v && !*v)
		g_clear_pointer(&v, g_free);
	return v;
}

/* First word of Exec=, with quotes handled. */
static char *first_word(const char *exec)
{
	char **argv = NULL, *word;
	if (g_shell_parse_argv(exec, NULL, &argv, NULL)) {
		word = g_strdup(argv[0]);
		g_strfreev(argv);
	} else {
		word = g_strndup(exec, strcspn(exec, " \t"));
	}
	return word;
}

static OpkNode *find_file(Opk *opk, const char *path)
{
	OpkNode *n = path ? opk_lookup(opk, path) : NULL;
	return n && S_ISREG(n->mode) ? n : NULL;
}

static OpkApp *app_load(Opk *opk, OpkNode *node)
{
	OpkApp *a = g_new0(OpkApp, 1);
	g_autoptr(GBytes) data = opk_read(opk, node, MAX_DESKTOP, NULL);
	gsize len = 0;
	const void *p = data ? g_bytes_get_data(data, &len) : NULL;

	a->node = node;
	a->text = text_to_utf8(p ? p : "", len);
	a->platform = desktop_platform(node->name);
	if (a->platform && !g_utf8_validate(a->platform, -1, NULL)) {
		char *v = g_utf8_make_valid(a->platform, -1);
		g_free(a->platform);
		a->platform = v;
	}
	a->name = get(a->text, "Name");
	a->comment = get(a->text, "Comment");
	a->version = get(a->text, "Version");
	a->exec = get(a->text, "Exec");
	a->icon = get(a->text, "Icon");
	a->manual = get(a->text, "X-OD-Manual");
	a->categories = get(a->text, "Categories");
	a->mime = get(a->text, "MimeType");
	g_autofree char *term = get(a->text, "Terminal");
	a->terminal = term && !g_ascii_strcasecmp(term, "true");

	if (a->exec) {
		a->program = first_word(a->exec);
		a->program_node = find_file(opk, a->program);
	}
	if (a->icon) {
		g_autofree char *png = g_strconcat(a->icon, ".png", NULL);
		a->icon_node = find_file(opk, png);
		if (!a->icon_node)
			a->icon_node = find_file(opk, a->icon);
	}
	a->manual_node = find_file(opk, a->manual);
	return a;
}

OpkInfo *opk_info_load(const char *path, GError **error)
{
	Opk *opk = opk_open(path, error);
	if (!opk)
		return NULL;
	OpkInfo *info = g_new0(OpkInfo, 1);
	info->opk = opk;
	info->apps = g_ptr_array_new_with_free_func(app_free);
	info->binaries = g_ptr_array_new_with_free_func((GDestroyNotify)opk_binary_free);

	GPtrArray *files = opk_root(opk)->children;
	for (guint i = 0; i < files->len; i++) {
		OpkNode *n = files->pdata[i];
		if (!desktop_is_name(n->name))
			continue;
		OpkNode *real = n->target ? opk_lookup(opk, n->name) : n;
		if (!real || !S_ISREG(real->mode))
			continue;
		OpkApp *a = app_load(opk, real);
		if (real != n) { /* the platform is in the name of the link */
			a->node = n;
			g_free(a->platform);
			a->platform = desktop_platform(n->name);
		}
		g_ptr_array_add(info->apps, a);

		gboolean known = !a->program_node;
		for (guint j = 0; j < info->binaries->len; j++)
			known |= ((OpkBinary *)info->binaries->pdata[j])->node == a->program_node;
		if (!known)
			g_ptr_array_add(info->binaries, opk_binary_load(opk, a->program_node));
	}
	return info;
}

void opk_info_free(OpkInfo *info)
{
	if (!info)
		return;
	g_ptr_array_unref(info->apps);
	g_ptr_array_unref(info->binaries);
	opk_close(info->opk);
	g_free(info);
}

char *opk_info_platforms(OpkInfo *info)
{
	GPtrArray *p = g_ptr_array_new();
	for (guint i = 0; i < info->apps->len; i++) {
		OpkApp *a = info->apps->pdata[i];
		if (a->platform && !g_ptr_array_find_with_equal_func(p, a->platform, g_str_equal, NULL))
			g_ptr_array_add(p, a->platform);
	}
	char *s = NULL;
	if (p->len) {
		g_ptr_array_add(p, NULL);
		s = g_strjoinv(", ", (char **)p->pdata);
	}
	g_ptr_array_unref(p);
	return s;
}

OpkNode *opk_info_icon(OpkInfo *info)
{
	for (guint i = 0; i < info->apps->len; i++) {
		OpkApp *a = info->apps->pdata[i];
		if (a->icon_node)
			return a->icon_node;
	}
	return NULL;
}

char *opk_info_title(OpkInfo *info)
{
	for (guint i = 0; i < info->apps->len; i++) {
		OpkApp *a = info->apps->pdata[i];
		if (a->name)
			return g_strdup(a->name);
	}
	return g_filename_display_basename(opk_path(info->opk));
}

char *node_display_path(const OpkNode *node)
{
	g_autofree char *raw = opk_node_path(node);
	return g_filename_display_name(raw);
}

/* --- reports --- */

static void line(GString *out, const char *label, const char *value)
{
	if (value)
		g_string_append_printf(out, "  %-12s %s\n", label, value);
}

void report_text(OpkInfo *info, GString *out)
{
	Opk *opk = info->opk;
	g_autofree char *path = g_filename_display_name(opk_path(opk));
	g_autofree char *size = size_text(opk_file_size(opk));
	g_autofree char *content = size_text(opk_content_size(opk));
	g_autofree char *platforms = opk_info_platforms(info);
	g_autofree char *block = g_format_size_full(opk_block_size(opk), G_FORMAT_SIZE_IEC_UNITS);

	g_string_append_printf(out, "Package\n");
	line(out, "File", path);
	line(out, "Platforms", platforms ? platforms : "none");
	g_string_append_printf(out, "  %-12s %s, %s unpacked\n", "Size", size, content);
	g_string_append_printf(out, "  %-12s %s, %s blocks\n", "Compression", opk_compression(opk), block);

	for (guint i = 0; i < info->apps->len; i++) {
		OpkApp *a = info->apps->pdata[i];
		g_autofree char *file = g_filename_display_name(a->node->name);
		g_string_append_printf(out, "\n%s\n", file);
		line(out, "Name", a->name ? a->name : "none");
		line(out, "Comment", a->comment);
		line(out, "Version", a->version);
		line(out, "Exec", a->exec ? a->exec : "none");
		line(out, "Icon", a->icon);
		line(out, "Manual", a->manual);
		line(out, "Categories", a->categories);
		line(out, "Opens", a->mime);
		if (a->terminal)
			line(out, "Terminal", "yes");
	}
	for (guint i = 0; i < info->binaries->len; i++) {
		OpkBinary *b = info->binaries->pdata[i];
		g_autofree char *file = node_display_path(b->node);
		g_string_append_printf(out, "\nProgram %s\n", file);
		line(out, "Type", b->desc);
		if (!b->elf)
			continue;
		line(out, "Linking", b->elf->dynamic ? "dynamic" : "static");
		for (guint j = 0; j < b->elf->needed->len; j++)
			line(out, j ? "" : "Libraries", b->elf->needed->pdata[j]);
	}
}

void json_string(GString *out, const char *s)
{
	if (!s) {
		g_string_append(out, "null");
		return;
	}
	g_autofree char *v = g_utf8_make_valid(s, -1);
	g_string_append_c(out, '"');
	for (const char *p = v; *p; p++) {
		guchar c = *p;
		if (c == '"' || c == '\\')
			g_string_append_printf(out, "\\%c", c);
		else if (c == '\n')
			g_string_append(out, "\\n");
		else if (c < 32)
			g_string_append_printf(out, "\\u%04x", c);
		else
			g_string_append_c(out, c);
	}
	g_string_append_c(out, '"');
}

static void member(GString *out, const char *key, const char *value)
{
	json_string(out, key);
	g_string_append_c(out, ':');
	json_string(out, value);
	g_string_append_c(out, ',');
}

static void list(GString *out, const char *key, const char *value)
{
	g_auto(GStrv) parts = g_strsplit(value ? value : "", ";", -1);
	gboolean first = TRUE;
	json_string(out, key);
	g_string_append(out, ":[");
	for (char **p = parts; *p; p++) {
		if (!*g_strstrip(*p))
			continue;
		if (!first)
			g_string_append_c(out, ',');
		first = FALSE;
		json_string(out, *p);
	}
	g_string_append(out, "],");
}

static void node_member(GString *out, const char *key, OpkNode *n)
{
	g_autofree char *path = n ? opk_node_path(n) : NULL;
	member(out, key, path);
}

static void end(GString *out, char close)
{
	if (out->str[out->len - 1] == ',')
		g_string_truncate(out, out->len - 1);
	g_string_append_c(out, close);
}

static void json_files(GString *out, OpkNode *dir)
{
	for (guint i = 0; i < dir->children->len; i++) {
		OpkNode *n = dir->children->pdata[i];
		g_string_append_c(out, '{');
		node_member(out, "path", n);
		member(out, "type", n->children ? "directory" : n->target ? "symlink" :
			S_ISREG(n->mode) ? "file" : "special");
		g_string_append_printf(out, "\"mode\":\"%04o\",\"mtime\":%" G_GINT64_FORMAT ",",
			(guint)(n->mode & 07777), n->mtime);
		if (n->target)
			member(out, "target", n->target);
		if (S_ISREG(n->mode))
			g_string_append_printf(out, "\"size\":%" G_GUINT64_FORMAT ",", n->size);
		end(out, '}');
		g_string_append_c(out, ',');
		if (n->children)
			json_files(out, n);
	}
}

void report_json(OpkInfo *info, GString *out)
{
	Opk *opk = info->opk;
	g_string_append_c(out, '{');
	member(out, "file", opk_path(opk));
	g_string_append_printf(out, "\"size\":%" G_GUINT64_FORMAT ",\"content_size\":%"
		G_GUINT64_FORMAT ",\"block_size\":%u,",
		opk_file_size(opk), opk_content_size(opk), opk_block_size(opk));
	member(out, "compression", opk_compression(opk));

	g_string_append(out, "\"apps\":[");
	for (guint i = 0; i < info->apps->len; i++) {
		OpkApp *a = info->apps->pdata[i];
		g_string_append_c(out, '{');
		member(out, "desktop_file", a->node->name);
		member(out, "platform", a->platform);
		member(out, "name", a->name);
		member(out, "comment", a->comment);
		member(out, "version", a->version);
		member(out, "exec", a->exec);
		node_member(out, "program", a->program_node);
		node_member(out, "icon", a->icon_node);
		node_member(out, "manual", a->manual_node);
		list(out, "categories", a->categories);
		list(out, "mime_types", a->mime);
		g_string_append_printf(out, "\"terminal\":%s},", a->terminal ? "true" : "false");
	}
	end(out, ']');

	g_string_append(out, ",\"programs\":[");
	for (guint i = 0; i < info->binaries->len; i++) {
		OpkBinary *b = info->binaries->pdata[i];
		g_string_append_c(out, '{');
		node_member(out, "path", b->node);
		member(out, "type", b->desc);
		if (b->elf) {
			g_autofree char *m = elf_machine_name(b->elf->machine);
			member(out, "machine", m);
			g_string_append_printf(out, "\"bits\":%u,\"big_endian\":%s,\"dynamic\":%s,",
				b->elf->bits, b->elf->big_endian ? "true" : "false",
				b->elf->dynamic ? "true" : "false");
			member(out, "float", float_name(b->elf->fp));
			member(out, "libc", libc_name(b->elf->libc));
			g_string_append(out, "\"libraries\":[");
			for (guint j = 0; j < b->elf->needed->len; j++) {
				json_string(out, b->elf->needed->pdata[j]);
				g_string_append_c(out, ',');
			}
			end(out, ']');
		}
		end(out, '}');
		g_string_append_c(out, ',');
	}
	end(out, ']');

	g_string_append(out, ",\"files\":[");
	json_files(out, opk_root(opk));
	end(out, ']');
	g_string_append(out, "}\n");
}
