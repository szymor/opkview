#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "plat.h"

#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>

static gboolean fail(GError **error, int code, const char *what, const char *path)
{
	g_autofree char *msg = glite_win_error(GetLastError());
	g_set_error(error, OPK_ERROR, code, "Cannot %s %s: %s", what, path, msg);
	return FALSE;
}

FILE *plat_open(const char *path, const char *mode)
{
	g_autofree wchar_t *w = glite_wide(path), *m = glite_wide(mode);
	return _wfopen(w, m);
}

FILE *plat_temp(const char *dest, char **tmp, GError **error)
{
	for (int i = 0; i < 100; i++) {
		char *name = g_strdup_printf("%s.%lx%x.tmp", dest, GetCurrentProcessId() ^ GetTickCount(), i);
		g_autofree wchar_t *w = glite_wide(name);
		int fd = _wopen(w, _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY, _S_IREAD | _S_IWRITE);
		if (fd >= 0) {
			*tmp = name;
			return _fdopen(fd, "w+b");
		}
		g_free(name);
		if (errno != EEXIST)
			break;
	}
	fail(error, OPK_ERROR_PACK, "write to", dest);
	return NULL;
}

gboolean plat_replace(const char *tmp, const char *dest, GError **error)
{
	g_autofree wchar_t *a = glite_wide(tmp), *b = glite_wide(dest);
	DWORD attr = GetFileAttributesW(b);
	gboolean plain = attr != INVALID_FILE_ATTRIBUTES &&
		!(attr & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY));
	/* virus scanners like to hold new files for a moment */
	for (int i = 0; i < 10; i++) {
		if (MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
			return TRUE;
		DWORD e = GetLastError();
		if (!plain || (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED)) {
			SetLastError(e);
			break;
		}
		/* A package that is open here cannot be replaced, but it can be renamed.
		 * Its windows go on with the old contents, and it goes away with them. */
		g_autofree char *aside = g_strconcat(tmp, ".old", NULL);
		g_autofree wchar_t *c = glite_wide(aside);
		if (MoveFileExW(b, c, 0)) {
			if (MoveFileExW(a, b, MOVEFILE_WRITE_THROUGH)) {
				DeleteFileW(c);
				return TRUE;
			}
			e = GetLastError();
			MoveFileExW(c, b, 0);
		}
		Sleep(50);
		SetLastError(e);
	}
	return fail(error, OPK_ERROR_PACK, "write", dest);
}

void plat_remove(const char *path)
{
	g_autofree wchar_t *w = glite_wide(path);
	DeleteFileW(w);
}

char *plat_absolute(const char *path)
{
	g_autofree wchar_t *w = glite_wide(path);
	DWORD n = GetFullPathNameW(w, 0, NULL, NULL);
	g_autofree wchar_t *full = g_malloc0((n + 1) * sizeof *full);
	if (!n || !GetFullPathNameW(w, n, full, NULL))
		return g_strdup(path);
	return glite_utf8(full);
}

gboolean plat_is_inside(const char *path, const char *dir)
{
	g_autofree char *p = g_utf8_casefold(path, -1), *d = g_utf8_casefold(dir, -1);
	gsize n = strlen(d);
	return !strncmp(p, d, n) && (p[n] == '\\' || (n && d[n - 1] == '\\'));
}

#define EPOCH 116444736000000000ull

static gint64 to_unix(FILETIME t)
{
	return ((gint64)((guint64)t.dwHighDateTime << 32 | t.dwLowDateTime) - (gint64)EPOCH) / 10000000;
}

static FILETIME from_unix(gint64 t)
{
	guint64 v = (guint64)t * 10000000 + EPOCH;
	return (FILETIME){ (DWORD)v, (DWORD)(v >> 32) };
}

gboolean plat_stat(const char *path, PlatStat *st)
{
	g_autofree wchar_t *w = glite_wide(path);
	WIN32_FILE_ATTRIBUTE_DATA a;
	*st = (PlatStat){ 0 };
	/* links and junctions are refused: following them could leave the folder */
	if (!GetFileAttributesExW(w, GetFileExInfoStandard, &a) || a.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
		return FALSE;
	st->mtime = to_unix(a.ftLastWriteTime);
	if (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
		st->mode = S_IFDIR | 0755;
		return TRUE;
	}
	st->size = (guint64)a.nFileSizeHigh << 32 | a.nFileSizeLow;
	st->mode = S_IFREG | 0644;
	/* there is no executable bit, but programs and scripts will need it */
	FILE *f = plat_open(path, "rb");
	char head[4] = { 0 };
	if (f) {
		if (fread(head, 1, 4, f) >= 2 && (!memcmp(head, "\x7f" "ELF", 4) || !memcmp(head, "#!", 2)))
			st->mode |= 0111;
		fclose(f);
	}
	return TRUE;
}

gboolean plat_open_image(const char *path, void *out, guint64 *size, GError **error)
{
	g_autofree wchar_t *w = glite_wide(path);
	LARGE_INTEGER n;
	HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
		FILE_ATTRIBUTE_NORMAL, NULL);
	if (h != INVALID_HANDLE_VALUE && GetFileType(h) == FILE_TYPE_DISK && GetFileSizeEx(h, &n)) {
		*(HANDLE *)out = h;
		*size = n.QuadPart;
		return TRUE;
	}
	if (h != INVALID_HANDLE_VALUE) {
		CloseHandle(h);
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_FORMAT, "Not a regular file");
	} else if (GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(w) & FILE_ATTRIBUTE_DIRECTORY) {
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_FORMAT, "Not a regular file");
	} else {
		SetLastError(ERROR_FILE_NOT_FOUND);
		h = CreateFileW(w, 0, 7, NULL, OPEN_EXISTING, 0, NULL); /* for the reason */
		g_autofree char *msg = glite_win_error(GetLastError());
		if (h != INVALID_HANDLE_VALUE)
			CloseHandle(h);
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_READ, msg);
	}
	return FALSE;
}

void plat_close_image(void *fd)
{
	CloseHandle(*(HANDLE *)fd);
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

/* Names that Windows would refuse or, worse, give another meaning: "..\x" is a
 * path, "a:b" a hidden stream, "NUL" a device and "a." the same file as "a". */
static gboolean name_ok(const char *s)
{
	static const char *const devices[] = { "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$" };
	gsize len = strlen(s), stem = strcspn(s, ".");
	if (!len || !g_utf8_validate(s, len, NULL) || s[len - 1] == '.' || s[len - 1] == ' ')
		return FALSE;
	for (const char *p = s; *p; p++)
		if ((guchar)*p < 32 || strchr("<>:\"/\\|?*", *p))
			return FALSE;
	while (stem && s[stem - 1] == ' ')
		stem--;
	g_autofree char *base = g_strndup(s, stem);
	for (gsize i = 0; i < G_N_ELEMENTS(devices); i++)
		if (!g_ascii_strcasecmp(base, devices[i]))
			return FALSE;
	if (stem >= 4 && base[3]) {
		char dev[4] = { base[0], base[1], base[2], 0 };
		const char *digit = base + 3;
		if ((!g_ascii_strcasecmp(dev, "COM") || !g_ascii_strcasecmp(dev, "LPT")) &&
		    ((*digit >= '0' && *digit <= '9' && !digit[1]) || !strcmp(digit, "\xc2\xb9") ||
		     !strcmp(digit, "\xc2\xb2") || !strcmp(digit, "\xc2\xb3")))
			return FALSE;
	}
	return TRUE;
}

/* Long paths work only with this prefix; it also turns off name guessing. */
static wchar_t *long_path(const char *path)
{
	g_autofree char *full = plat_absolute(path);
	g_autofree char *p = g_str_has_prefix(full, "\\\\?\\") ? g_strdup(full) :
		g_str_has_prefix(full, "\\\\") ? g_strconcat("\\\\?\\UNC", full + 1, NULL) :
		g_strconcat("\\\\?\\", full, NULL);
	return glite_wide(p);
}

static gboolean extract_file(Extract *x, const OpkNode *n, const char *path, GError **error)
{
	g_autofree wchar_t *w = long_path(path);
	DWORD a = GetFileAttributesW(w);
	if (a != INVALID_FILE_ATTRIBUTES && x->flags & OPK_EXTRACT_OVERWRITE) {
		SetFileAttributesW(w, FILE_ATTRIBUTE_NORMAL);
		if (!DeleteFileW(w))
			return fail(error, OPK_ERROR_EXTRACT, "replace", path);
	}
	HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	if (h == INVALID_HANDLE_VALUE)
		return fail(error, OPK_ERROR_EXTRACT, "create", path);
	gboolean ok = TRUE;
	for (guint64 pos = 0; ok && pos < n->size;) {
		DWORD done;
		gssize got = opk_pread(x->opk, n, x->buf, COPY_BUF, pos, error);
		ok = got > 0 && !g_cancellable_set_error_if_cancelled(x->cancel, error);
		if (ok && (!WriteFile(h, x->buf, got, &done, NULL) || done != (DWORD)got))
			ok = fail(error, OPK_ERROR_EXTRACT, "write", path);
		pos += MAX(got, 0);
	}
	FILETIME t = from_unix(n->mtime);
	SetFileTime(h, NULL, NULL, &t);
	CloseHandle(h);
	if (!ok)
		DeleteFileW(w);
	return ok;
}

static gboolean extract_node(Extract *x, const OpkNode *n, const char *dir, GError **error);

static gboolean extract_children(Extract *x, const OpkNode *n, const char *path, GError **error)
{
	/* "A" and "a" are one file here: do not let one silently replace the other */
	g_autoptr(GHashTable) names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (guint i = 0; i < n->children->len; i++) {
		OpkNode *c = n->children->pdata[i];
		char *key = g_utf8_casefold(c->name, -1);
		if (g_hash_table_contains(names, key)) {
			g_free(key);
			g_set_error(error, OPK_ERROR, OPK_ERROR_EXTRACT,
				"%s differs from another file only in case, which Windows does not allow", c->name);
			return FALSE;
		}
		g_hash_table_insert(names, key, NULL);
	}
	for (guint i = 0; i < n->children->len; i++)
		if (!extract_node(x, n->children->pdata[i], path, error))
			return FALSE;
	return TRUE;
}

static gboolean extract_node(Extract *x, const OpkNode *n, const char *dir, GError **error)
{
	if (g_cancellable_set_error_if_cancelled(x->cancel, error))
		return FALSE;
	if (!name_ok(n->name)) {
		g_autofree char *shown = g_filename_display_name(n->name);
		g_set_error(error, OPK_ERROR, OPK_ERROR_EXTRACT, "Windows does not allow the file name %s", shown);
		return FALSE;
	}
	g_autofree char *path = g_build_filename(dir, n->name, NULL);

	if (n->children) {
		g_autofree wchar_t *w = long_path(path);
		if (!CreateDirectoryW(w, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
			return fail(error, OPK_ERROR_EXTRACT, "create", path);
		DWORD a = GetFileAttributesW(w);
		if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY) || a & FILE_ATTRIBUTE_REPARSE_POINT) {
			g_set_error(error, OPK_ERROR, OPK_ERROR_EXTRACT, "Cannot create the folder %s: something else has that name", path);
			return FALSE;
		}
		return extract_children(x, n, path, error);
	}
	if (n->target) {
		/* creating links needs special rights, so copy what they point to */
		g_autofree char *inside = opk_node_path(n);
		OpkNode *real = opk_lookup(x->opk, inside);
		if (real && S_ISREG(real->mode))
			return extract_file(x, real, path, error);
	}
	if (!S_ISREG(n->mode)) {
		x->skipped++;
		if (!(x->flags & OPK_EXTRACT_STRICT))
			return TRUE;
		g_set_error(error, OPK_ERROR, OPK_ERROR_EXTRACT, "%s is a link or a special file", n->name);
		return FALSE;
	}
	return extract_file(x, n, path, error);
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
	return g_mkdir_with_parents(path, 0777) == 0 || fail(error, OPK_ERROR_EXTRACT, "create", path);
}

gboolean opk_extract(Opk *opk, const OpkNode *node, const char *dest,
	OpkExtractFlags flags, guint *skipped, GCancellable *cancel, GError **error)
{
	Extract x = { opk, flags, 0, cancel, NULL };
	g_autofree wchar_t *w = glite_wide(dest);
	ULARGE_INTEGER room;
	if (!g_file_test(dest, G_FILE_TEST_IS_DIR)) {
		SetLastError(ERROR_PATH_NOT_FOUND);
		return fail(error, OPK_ERROR_EXTRACT, "open", dest);
	}
	if (GetDiskFreeSpaceExW(w, &room, NULL, NULL) && tree_size(node) > room.QuadPart) {
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_EXTRACT, "Not enough free space in the destination folder");
		return FALSE;
	}
	x.buf = g_malloc(COPY_BUF);
	gboolean ok = node->parent ? extract_node(&x, node, dest, error) : extract_children(&x, node, dest, error);
	g_free(x.buf);
	if (skipped)
		*skipped = x.skipped;
	return ok;
}
