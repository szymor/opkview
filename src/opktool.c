/* opktool: command line access to OPK packages. */
#include "info.h"

#include <errno.h>
#include <locale.h>
#include <stdio.h>
#include <string.h>

/* Exit codes, as in diff(1): 0 fine, 1 problems or differences, 2 failure. */
enum { OK, FOUND, FAILED };

static const char usage[] =
	"Usage: opktool COMMAND [OPTIONS] ...\n"
	"\n"
	"  info [--json] FILE...            describe packages\n"
	"  list FILE                        list the files in a package\n"
	"  cat FILE PATH                    print a file from a package\n"
	"  extract [-f] FILE DIR [PATH...]  extract everything, or only some paths\n"
	"  check FILE...                    find packaging mistakes\n"
	"  compat [--device ID|INI] FILE... check whether packages run on a device\n"
	"  devices                          list the known devices\n"
	"  diff OLD NEW                     compare two packages\n"
	"  set FILE [-o OUT] [--desktop NAME] KEY=VALUE...\n"
	"                                   change the .desktop file; KEY= removes a key\n"
	"  put FILE [-o OUT] PATH=LOCAL...  add or replace files; PATH= deletes one\n"
	"  pack [--comp NAME] DIR OUT       make a package from a folder\n"
	"  scan [--json] [--find WORDS] [--duplicates] DIR\n"
	"                                   list the packages below a folder\n"
	"\n"
	"extract -f replaces existing files.\n"
	"Exit status: 0 fine, 1 problems or differences found, 2 failure.\n";

static int fail(const char *what, GError *err)
{
	if (what)
		g_printerr("opktool: %s: %s\n", what, err->message);
	else
		g_printerr("opktool: %s\n", err->message);
	g_error_free(err);
	return FAILED;
}

static int misuse(void)
{
	g_printerr("%s", usage);
	return FAILED;
}

static int print(GString *s)
{
	/* not g_print: it converts to the locale and loses characters */
	gboolean ok = fwrite(s->str, 1, s->len, stdout) == s->len;
	g_string_free(s, TRUE);
	return ok ? OK : FAILED;
}

/* Removes an option from argv; returns its value, or "" for a flag. */
static const char *option(int *argc, char **argv, const char *name, gboolean has_value)
{
	for (int i = 0; i < *argc; i++) {
		if (!strcmp(argv[i], "--"))
			return NULL;
		if (strcmp(argv[i], name))
			continue;
		int n = has_value ? 2 : 1;
		if (i + n > *argc) {
			g_printerr("opktool: %s needs a value\n", name);
			exit(FAILED);
		}
		const char *v = has_value ? argv[i + 1] : "";
		memmove(argv + i, argv + i + n, (*argc - i - n) * sizeof *argv);
		*argc -= n;
		return v;
	}
	return NULL;
}

static int cmd_info(int argc, char **argv)
{
	gboolean json = option(&argc, argv, "--json", FALSE) != NULL;
	int rc = OK;
	if (argc < 1)
		return misuse();
	for (int i = 0; i < argc; i++) {
		GError *err = NULL;
		g_autoptr(OpkInfo) info = opk_info_load(argv[i], &err);
		if (!info) {
			rc = fail(argv[i], err);
			continue;
		}
		GString *s = g_string_new(i && !json ? "\n" : NULL);
		json ? report_json(info, s) : report_text(info, s);
		print(s);
	}
	return rc;
}

static void list_dir(OpkNode *dir, GString *s)
{
	for (guint i = 0; i < dir->children->len; i++) {
		OpkNode *n = dir->children->pdata[i];
		g_autofree char *path = node_display_path(n);
		char type = n->children ? 'd' : n->target ? 'l' : S_ISREG(n->mode) ? '-' : '?';
		g_string_append_printf(s, "%c%c%c%c%c%c%c%c%c%c %10" G_GUINT64_FORMAT " %s", type,
			n->mode & 0400 ? 'r' : '-', n->mode & 0200 ? 'w' : '-', n->mode & 0100 ? 'x' : '-',
			n->mode & 040 ? 'r' : '-', n->mode & 020 ? 'w' : '-', n->mode & 010 ? 'x' : '-',
			n->mode & 04 ? 'r' : '-', n->mode & 02 ? 'w' : '-', n->mode & 01 ? 'x' : '-',
			n->size, path);
		if (n->target) {
			g_autofree char *t = g_filename_display_name(n->target);
			g_string_append_printf(s, " -> %s", t);
		}
		g_string_append_c(s, '\n');
		if (n->children)
			list_dir(n, s);
	}
}

static int cmd_list(int argc, char **argv)
{
	GError *err = NULL;
	if (argc != 1)
		return misuse();
	g_autoptr(Opk) opk = opk_open(argv[0], &err);
	if (!opk)
		return fail(argv[0], err);
	GString *s = g_string_new(NULL);
	list_dir(opk_root(opk), s);
	return print(s);
}

static OpkNode *need(Opk *opk, const char *path)
{
	OpkNode *n = opk_lookup(opk, path);
	if (!n)
		g_printerr("opktool: %s: no such file in the package\n", path);
	return n;
}

static int cmd_cat(int argc, char **argv)
{
	GError *err = NULL;
	if (argc != 2)
		return misuse();
	g_autoptr(Opk) opk = opk_open(argv[0], &err);
	if (!opk)
		return fail(argv[0], err);
	OpkNode *n = need(opk, argv[1]);
	if (!n)
		return FAILED;
	g_autofree char *buf = g_malloc(1 << 17);
	guint64 pos = 0;
	do {
		gssize got = opk_pread(opk, n, buf, 1 << 17, pos, &err);
		if (got < 0)
			return fail(argv[0], err);
		if (fwrite(buf, 1, got, stdout) != (gsize)got)
			return FAILED;
		pos += got;
	} while (pos < n->size);
	return OK;
}

static int cmd_extract(int argc, char **argv)
{
	GError *err = NULL;
	OpkExtractFlags flags = option(&argc, argv, "-f", FALSE) ? OPK_EXTRACT_OVERWRITE : 0;
	guint skipped = 0;
	if (argc < 2)
		return misuse();
	g_autoptr(Opk) opk = opk_open(argv[0], &err);
	if (!opk)
		return fail(argv[0], err);
	if (!opk_make_dir(argv[1], &err))
		return fail(NULL, err);
	for (int i = argc > 2 ? 2 : 1; i < argc; i++) {
		guint s = 0;
		OpkNode *n = i == 1 ? opk_root(opk) : need(opk, argv[i]);
		if (!n)
			return FAILED;
		if (!opk_extract(opk, n, argv[1], flags, &s, NULL, &err))
			return fail(NULL, err);
		skipped += s;
	}
	if (skipped)
		g_printerr("opktool: skipped %u links or special files\n", skipped);
	return OK;
}

static int cmd_check(int argc, char **argv)
{
	int rc = OK;
	if (argc < 1)
		return misuse();
	for (int i = 0; i < argc; i++) {
		GError *err = NULL;
		g_autoptr(OpkInfo) info = opk_info_load(argv[i], &err);
		if (!info) {
			rc = fail(argv[i], err);
			continue;
		}
		GPtrArray *issues = opk_check(info);
		GString *s = g_string_new(NULL);
		if (argc > 1)
			g_string_append_printf(s, "%s%s:\n", i ? "\n" : "", argv[i]);
		issues_text(issues, s);
		if (!issues->len)
			g_string_append(s, "No problems found.\n");
		if (issues_worst(issues) > ISSUE_NOTE)
			rc = MAX(rc, FOUND);
		g_ptr_array_unref(issues);
		print(s);
	}
	return rc;
}

static int cmd_compat(int argc, char **argv)
{
	const char *id = option(&argc, argv, "--device", TRUE);
	int rc = OK;
	Device *own = NULL, *fixed = NULL;
	if (argc < 1)
		return misuse();
	GPtrArray *all = devices_load();
	if (id && !(fixed = device_find(all, id))) {
		GError *err = NULL;
		if (!g_str_has_suffix(id, ".ini")) {
			g_printerr("opktool: unknown device %s, see: opktool devices\n", id);
			g_ptr_array_unref(all);
			return FAILED;
		}
		if (!(fixed = own = device_from_file(id, &err))) {
			g_ptr_array_unref(all);
			return fail(NULL, err);
		}
	}
	for (int i = 0; i < argc; i++) {
		GError *err = NULL;
		g_autoptr(OpkInfo) info = opk_info_load(argv[i], &err);
		if (!info) {
			rc = fail(argv[i], err);
			continue;
		}
		Device *guess = device_guess(all, info);
		for (guint j = 0; j < all->len; j++) {
			Device *d = fixed ? fixed : all->pdata[j];
			/* without --device: the one the package is for, or all */
			if (!fixed && guess && d != guess)
				continue;
			GPtrArray *issues = device_check(d, info);
			GString *s = g_string_new(NULL);
			g_string_append_printf(s, "%s on %s: %s\n", argv[i], d->name, device_verdict(issues));
			issues_text(issues, s);
			if (issues_worst(issues) > ISSUE_NOTE)
				rc = MAX(rc, FOUND);
			g_ptr_array_unref(issues);
			print(s);
			if (fixed)
				break;
		}
	}
	device_free(own);
	g_ptr_array_unref(all);
	return rc;
}

static int cmd_devices(void)
{
	GPtrArray *all = devices_load();
	GString *s = g_string_new(NULL);
	for (guint i = 0; i < all->len; i++) {
		Device *d = all->pdata[i];
		g_string_append_printf(s, "%-10s %s\n", d->id, d->name);
	}
	g_ptr_array_unref(all);
	return print(s);
}

static int cmd_diff(int argc, char **argv)
{
	GError *err = NULL;
	if (argc != 2)
		return misuse();
	g_autoptr(OpkInfo) a = opk_info_load(argv[0], &err);
	if (!a)
		return fail(argv[0], err);
	g_autoptr(OpkInfo) b = opk_info_load(argv[1], &err);
	if (!b)
		return fail(argv[1], err);
	GString *s = g_string_new(NULL);
	gboolean differ = opk_diff(a, b, s, NULL, &err);
	print(s);
	return err ? fail(NULL, err) : differ ? FOUND : OK;
}

static int repack(const char *src, const char *dest, GPtrArray *edits)
{
	GError *err = NULL;
	return opk_repack(src, dest ? dest : src, edits, NULL, &err) ? OK : fail(NULL, err);
}

static int cmd_set(int argc, char **argv)
{
	GError *err = NULL;
	const char *out = option(&argc, argv, "-o", TRUE);
	const char *desktop = option(&argc, argv, "--desktop", TRUE);
	OpkApp *app = NULL;
	if (argc < 2)
		return misuse();
	g_autoptr(OpkInfo) info = opk_info_load(argv[0], &err);
	if (!info)
		return fail(argv[0], err);
	for (guint i = 0; i < info->apps->len; i++) {
		OpkApp *a = info->apps->pdata[i];
		if (!desktop || !strcmp(a->node->name, desktop))
			app = app ? app : a;
	}
	if (!app) {
		g_printerr("opktool: %s: no such .desktop file\n", desktop ? desktop : argv[0]);
		return FAILED;
	}
	if (!desktop && info->apps->len > 1) {
		g_printerr("opktool: the package has several .desktop files, choose one with --desktop:\n");
		for (guint i = 0; i < info->apps->len; i++)
			g_printerr("  %s\n", ((OpkApp *)info->apps->pdata[i])->node->name);
		return FAILED;
	}
	g_autofree char *text = g_strdup(app->text);
	for (int i = 1; i < argc; i++) {
		char *eq = strchr(argv[i], '=');
		if (!eq || eq == argv[i] || strpbrk(argv[i], "\r\n")) {
			g_printerr("opktool: expected KEY=VALUE on one line: %s\n", argv[i]);
			return FAILED;
		}
		g_autofree char *key = g_strndup(argv[i], eq - argv[i]);
		char *next = desktop_set(text, key, eq + 1);
		g_free(text);
		text = next;
	}
	g_autoptr(GPtrArray) edits = g_ptr_array_new_with_free_func((GDestroyNotify)opk_edit_free);
	g_autoptr(GBytes) data = g_bytes_new(text, strlen(text));
	g_ptr_array_add(edits, opk_edit_new(app->node->name, data));
	/* Windows does not replace open files */
	g_clear_pointer(&info, opk_info_free);
	return repack(argv[0], out, edits);
}

static int cmd_put(int argc, char **argv)
{
	const char *out = option(&argc, argv, "-o", TRUE);
	if (argc < 2)
		return misuse();
	g_autoptr(GPtrArray) edits = g_ptr_array_new_with_free_func((GDestroyNotify)opk_edit_free);
	for (int i = 1; i < argc; i++) {
		char *eq = strchr(argv[i], '=');
		if (!eq || eq == argv[i]) {
			g_printerr("opktool: expected PATH=LOCAL: %s\n", argv[i]);
			return FAILED;
		}
		g_autofree char *path = g_strndup(argv[i], eq - argv[i]);
		g_autoptr(GBytes) data = NULL;
		if (eq[1]) {
			GError *err = NULL;
			char *p;
			gsize len;
			if (!g_file_get_contents(eq + 1, &p, &len, &err))
				return fail(NULL, err);
			data = g_bytes_new_take(p, len);
		}
		g_ptr_array_add(edits, opk_edit_new(path, data));
	}
	return repack(argv[0], out, edits);
}

static int cmd_pack(int argc, char **argv)
{
	GError *err = NULL;
	const char *comp = option(&argc, argv, "--comp", TRUE);
	if (argc != 2)
		return misuse();
	return opk_pack(argv[0], argv[1], comp, 0, NULL, &err) ? OK : fail(NULL, err);
}

static void scan_json(LibraryItem *it, GString *s)
{
	const struct { const char *k, *v; } f[] = { { "path", it->path }, { "title", it->title },
		{ "platforms", it->platforms }, { "categories", it->categories },
		{ "version", it->version }, { "error", it->error } };
	g_string_append_c(s, '{');
	for (gsize i = 0; i < G_N_ELEMENTS(f); i++) {
		json_string(s, f[i].k);
		g_string_append_c(s, ':');
		json_string(s, f[i].v);
		g_string_append_c(s, ',');
	}
	g_string_append_printf(s, "\"size\":%" G_GUINT64_FORMAT ",\"same_file\":%d,\"same_app\":%d}",
		it->size, it->same_file, it->same_app);
}

static int cmd_scan(int argc, char **argv)
{
	GError *err = NULL;
	gboolean json = option(&argc, argv, "--json", FALSE) != NULL;
	gboolean dups = option(&argc, argv, "--duplicates", FALSE) != NULL;
	const char *query = option(&argc, argv, "--find", TRUE);
	if (argc != 1)
		return misuse();
	g_autoptr(GPtrArray) items = library_scan(argv[0], NULL, &err);
	if (!items)
		return fail(NULL, err);
	GString *s = g_string_new(json ? "[" : NULL);
	gboolean first = TRUE;
	for (guint i = 0; i < items->len; i++) {
		LibraryItem *it = items->pdata[i];
		if (!library_item_matches(it, query) || (dups && !it->same_file && !it->same_app))
			continue;
		if (json) {
			if (!first)
				g_string_append_c(s, ',');
			scan_json(it, s);
		} else {
			g_autofree char *path = g_filename_display_name(it->path);
			g_autofree char *size = size_text(it->size);
			g_string_append_printf(s, "%s [%s] %s\n    %s\n", it->title,
				it->platforms ? it->platforms : "no platform", it->error ? it->error : size, path);
			if (it->same_file)
				g_string_append_printf(s, "    identical file, group %d\n", it->same_file);
			else if (it->same_app)
				g_string_append_printf(s, "    same application, group %d\n", it->same_app);
		}
		first = FALSE;
	}
	if (json)
		g_string_append(s, "]\n");
	return print(s);
}

static int run(int argc, char **argv)
{
	if (argc < 2)
		return misuse();
	const char *c = argv[1];
	argc -= 2;
	argv += 2;
	if (!strcmp(c, "info")) return cmd_info(argc, argv);
	if (!strcmp(c, "list")) return cmd_list(argc, argv);
	if (!strcmp(c, "cat")) return cmd_cat(argc, argv);
	if (!strcmp(c, "extract")) return cmd_extract(argc, argv);
	if (!strcmp(c, "check")) return cmd_check(argc, argv);
	if (!strcmp(c, "compat")) return cmd_compat(argc, argv);
	if (!strcmp(c, "devices")) return cmd_devices();
	if (!strcmp(c, "diff")) return cmd_diff(argc, argv);
	if (!strcmp(c, "set")) return cmd_set(argc, argv);
	if (!strcmp(c, "put")) return cmd_put(argc, argv);
	if (!strcmp(c, "pack")) return cmd_pack(argc, argv);
	if (!strcmp(c, "scan")) return cmd_scan(argc, argv);
	if (!strcmp(c, "--version")) {
		puts("opktool " OPKVIEW_VERSION);
		return OK;
	}
	if (!strcmp(c, "--help") || !strcmp(c, "-h")) {
		fputs(usage, stdout);
		return OK;
	}
	return misuse();
}

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>

int wmain(int argc, wchar_t **wide)
{
	char **argv = g_new0(char *, argc + 1);
	for (int i = 0; i < argc; i++)
		argv[i] = glite_utf8(wide[i]);
	_setmode(_fileno(stdout), _O_BINARY); /* cat must not change files */
	UINT old = GetConsoleOutputCP();
	SetConsoleOutputCP(CP_UTF8);
	int rc = run(argc, argv);
	fflush(stdout);
	SetConsoleOutputCP(old);
	return rc;
}
#else
int main(int argc, char **argv)
{
	setlocale(LC_ALL, "");
	return run(argc, argv);
}
#endif
