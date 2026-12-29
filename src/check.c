#include "info.h"

#include "elf_defs.h"
#include <string.h>

static void issue_free(gpointer p)
{
	Issue *i = p;
	g_free(i->text);
	g_free(i);
}

GPtrArray *issues_new(void)
{
	return g_ptr_array_new_with_free_func(issue_free);
}

void issue_add(GPtrArray *issues, Severity s, const char *fmt, ...)
{
	va_list ap;
	Issue *i = g_new0(Issue, 1);
	va_start(ap, fmt);
	i->severity = s;
	i->text = g_strdup_vprintf(fmt, ap);
	va_end(ap);
	g_ptr_array_add(issues, i);
}

Severity issues_worst(GPtrArray *issues)
{
	Severity worst = ISSUE_NOTE;
	for (guint i = 0; i < issues->len; i++)
		worst = MAX(worst, ((Issue *)issues->pdata[i])->severity);
	return worst;
}

const char *severity_name(Severity s)
{
	return s == ISSUE_ERROR ? "error" : s == ISSUE_WARNING ? "warning" : "note";
}

void issues_text(GPtrArray *issues, GString *out)
{
	for (int s = ISSUE_ERROR; s >= ISSUE_NOTE; s--)
		for (guint i = 0; i < issues->len; i++) {
			Issue *is = issues->pdata[i];
			if ((int)is->severity == s)
				g_string_append_printf(out, "%s: %s\n", severity_name(s), is->text);
		}
}

/* --- packaging mistakes --- */

/* Programs a launcher can start although they are not in the package. */
static gboolean system_program(const char *name)
{
	static const char *const known[] = { "sh", "ash", "bash", "busybox", "env",
		"python", "python2", "python3", "lua", "luajit", "love", NULL };
	return g_strv_contains(known, name);
}

static void check_program(OpkInfo *info, OpkApp *a, const char *file, GPtrArray *out)
{
	if (!a->program) {
		issue_add(out, ISSUE_ERROR, "%s: Exec is missing", file);
		return;
	}
	if (!a->program_node) {
		if (system_program(a->program))
			issue_add(out, ISSUE_NOTE, "%s: %s is not in the package and must come from the device",
				file, a->program);
		else
			issue_add(out, ISSUE_ERROR, "%s: the program %s is not in the package", file, a->program);
		return;
	}
	if (!(a->program_node->mode & 0111))
		issue_add(out, ISSUE_ERROR, "%s: %s is not marked as executable", file, a->program);
	for (guint i = 0; i < info->binaries->len; i++) {
		OpkBinary *b = info->binaries->pdata[i];
		if (b->node != a->program_node)
			continue;
		if (b->kind == KIND_SCRIPT) {
			char head[256];
			gssize n = opk_pread(info->opk, b->node, head, sizeof head, 0, NULL);
			char *nl = n > 0 ? memchr(head, '\n', n) : NULL;
			if (nl && nl > head && nl[-1] == '\r')
				issue_add(out, ISSUE_ERROR, "%s: %s has Windows line endings and will not start",
					file, a->program);
		} else if (!b->elf) {
			issue_add(out, ISSUE_WARNING, "%s: %s is neither a program nor a script (%s)",
				file, a->program, b->desc);
		} else if (b->elf->type != ET_EXEC && !b->elf->interp) {
			issue_add(out, ISSUE_WARNING, "%s: %s is not an executable (%s)",
				file, a->program, b->desc);
		}
	}
}

static void check_icon(OpkInfo *info, OpkApp *a, const char *file, GPtrArray *out)
{
	guint8 h[24];
	if (!a->icon) {
		issue_add(out, ISSUE_WARNING, "%s: Icon is missing", file);
		return;
	}
	g_autofree char *png = g_strconcat(a->icon, ".png", NULL);
	OpkNode *n = opk_lookup(info->opk, png);
	if (!n) {
		if (a->icon_node)
			issue_add(out, ISSUE_WARNING,
				"%s: Icon must be given without .png, launchers add it themselves", file);
		else
			issue_add(out, ISSUE_WARNING, "%s: the icon %s is not in the package", file, png);
		return;
	}
	if (opk_pread(info->opk, n, h, sizeof h, 0, NULL) != sizeof h || memcmp(h, "\x89PNG\r\n\x1a\n", 8)) {
		issue_add(out, ISSUE_WARNING, "%s: the icon %s is not a PNG image", file, png);
		return;
	}
	guint w = h[16] << 24 | h[17] << 16 | h[18] << 8 | h[19];
	guint t = h[20] << 24 | h[21] << 16 | h[22] << 8 | h[23];
	if (w != 32 || t != 32)
		issue_add(out, ISSUE_NOTE, "%s: the icon is %u×%u, 32×32 is usual", file, w, t);
}

static void check_app(OpkInfo *info, OpkApp *a, GPtrArray *out)
{
	g_autofree char *file = g_filename_display_name(a->node->name);
	guint dots = 0;
	for (const char *p = a->node->name; *p; p++)
		dots += *p == '.';

	if (!a->platform)
		issue_add(out, ISSUE_ERROR, "%s: no platform in the file name, expected name.platform.desktop", file);
	else if (dots != 2)
		issue_add(out, ISSUE_WARNING, "%s: extra dots in the file name can hide the platform from launchers", file);
	if (!ini_has_group(a->text, "Desktop Entry"))
		issue_add(out, ISSUE_ERROR, "%s: the [Desktop Entry] line is missing", file);
	if (!a->name)
		issue_add(out, ISSUE_ERROR, "%s: Name is missing", file);

	check_program(info, a, file, out);
	check_icon(info, a, file, out);

	if (a->manual && !a->manual_node)
		issue_add(out, ISSUE_WARNING, "%s: the manual %s is not in the package", file, a->manual);
	else if (a->manual_node && !a->manual_node->size)
		issue_add(out, ISSUE_WARNING, "%s: the manual %s is empty", file, a->manual);
	if (!a->categories)
		issue_add(out, ISSUE_NOTE, "%s: no Categories, launchers will file it under applications", file);
	if (a->mime) {
		if (!g_str_has_suffix(a->mime, ";"))
			issue_add(out, ISSUE_WARNING,
				"%s: MimeType must end with a semicolon, or launchers ignore the last type", file);
		if (a->exec && !strchr(a->exec, '%'))
			issue_add(out, ISSUE_WARNING, "%s: MimeType is set, but Exec has no %%f for the chosen file", file);
	}
}

static void check_tree(OpkInfo *info, OpkNode *dir, GPtrArray *out)
{
	static const char *const junk[] = { ".git", ".svn", ".DS_Store", "Thumbs.db", "__MACOSX", NULL };
	for (guint i = 0; i < dir->children->len; i++) {
		OpkNode *n = dir->children->pdata[i];
		g_autofree char *raw = opk_node_path(n);
		g_autofree char *path = g_filename_display_name(raw);
		if (g_strv_contains(junk, n->name) || g_str_has_suffix(n->name, "~"))
			issue_add(out, ISSUE_NOTE, "%s looks like a leftover", path);
		if (n->target && *n->target == '/')
			issue_add(out, ISSUE_NOTE, "the link %s points outside the package", path);
		else if (n->target && !opk_lookup(info->opk, raw))
			issue_add(out, ISSUE_WARNING, "the link %s is broken", path);
		if (!n->target && !n->children && !S_ISREG(n->mode))
			issue_add(out, ISSUE_WARNING, "%s is a device or another special file", path);
		else if (S_ISREG(n->mode) && n->mode & 06000)
			issue_add(out, ISSUE_WARNING, "%s has the setuid or setgid bit", path);
		if (n->children)
			check_tree(info, n, out);
	}
}

GPtrArray *opk_check(OpkInfo *info)
{
	GPtrArray *out = issues_new();
	if (!info->apps->len)
		issue_add(out, ISSUE_ERROR, "there is no .desktop file in the top folder, launchers will ignore the package");
	for (guint i = 0; i < info->apps->len; i++)
		check_app(info, info->apps->pdata[i], out);
	check_tree(info, opk_root(info->opk), out);
	return out;
}
