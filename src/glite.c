#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <wctype.h>
#endif
#include "glite.h"

#include <errno.h>

#ifdef _WIN32
#define IS_SEP(c) ((c) == '/' || (c) == '\\')
#define SEP "\\"
#else
#define IS_SEP(c) ((c) == '/')
#define SEP "/"
#endif

static void *check(void *p)
{
	if (!p) {
		fputs("opkview: out of memory\n", stderr);
		abort();
	}
	return p;
}

void *g_malloc(gsize n) { return check(malloc(n ? n : 1)); }
void *g_malloc0(gsize n) { return check(calloc(1, n ? n : 1)); }
void *g_realloc(void *p, gsize n) { return check(realloc(p, n ? n : 1)); }

/* Grows a buffer of elements to hold at least need. */
static void *grow(void *p, guint *cap, gsize need, gsize size)
{
	gsize c = *cap ? *cap : 16;
	if (need <= *cap)
		return p;
	while (c < need)
		c *= 2;
	if (c > UINT_MAX || c > SIZE_MAX / size)
		check(NULL);
	*cap = c;
	return g_realloc(p, c * size);
}

/* --- strings --- */

char *g_strdup(const char *s)
{
	return s ? memcpy(g_malloc(strlen(s) + 1), s, strlen(s) + 1) : NULL;
}

char *g_strndup(const char *s, gsize n)
{
	if (!s)
		return NULL;
	const char *end = memchr(s, 0, n);
	gsize len = end ? (gsize)(end - s) : n;
	char *r = g_malloc(len + 1);
	memcpy(r, s, len);
	r[len] = 0;
	return r;
}

char *g_strdup_vprintf(const char *fmt, va_list ap)
{
	va_list again;
	va_copy(again, ap);
	int n = vsnprintf(NULL, 0, fmt, ap);
	char *s = g_malloc(MAX(n, 0) + 1);
	*s = 0;
	if (n > 0)
		vsnprintf(s, n + 1, fmt, again);
	va_end(again);
	return s;
}

char *g_strdup_printf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	char *s = g_strdup_vprintf(fmt, ap);
	va_end(ap);
	return s;
}

static char *join(const char *sep, const char *first, va_list ap)
{
	GString *s = g_string_new(first);
	const char *p;
	while (first && (p = va_arg(ap, const char *))) {
		g_string_append(s, sep);
		g_string_append(s, p);
	}
	return g_string_free(s, FALSE);
}

char *g_strconcat(const char *first, ...)
{
	va_list ap;
	va_start(ap, first);
	char *s = join("", first, ap);
	va_end(ap);
	return s;
}

char *g_strjoin(const char *sep, ...)
{
	va_list ap;
	va_start(ap, sep);
	const char *first = va_arg(ap, const char *);
	char *s = join(sep, first, ap);
	va_end(ap);
	return s;
}

char *g_strjoinv(const char *sep, char **v)
{
	GString *s = g_string_new(NULL);
	for (char **p = v; *p; p++) {
		if (p != v)
			g_string_append(s, sep);
		g_string_append(s, *p);
	}
	return g_string_free(s, FALSE);
}

char **g_strsplit(const char *s, const char *sep, int max)
{
	GPtrArray *a = g_ptr_array_new();
	const char *p;
	if (*s) {
		while ((p = strstr(s, sep))) {
			g_ptr_array_add(a, g_strndup(s, p - s));
			s = p + strlen(sep);
		}
		g_ptr_array_add(a, g_strdup(s));
	}
	g_ptr_array_add(a, NULL);
	return (char **)g_ptr_array_free(a, FALSE);
}

void g_strfreev(char **v)
{
	for (char **p = v; p && *p; p++)
		free(*p);
	free(v);
}

guint g_strv_length(char **v)
{
	guint n = 0;
	while (v[n])
		n++;
	return n;
}

gboolean g_strv_contains(const char *const *v, const char *s)
{
	for (; *v; v++)
		if (!strcmp(*v, s))
			return TRUE;
	return FALSE;
}

static gboolean space(char c) { return c && strchr(" \t\n\v\f\r", c); }

char *g_strstrip(char *s)
{
	char *p = s;
	while (space(*p))
		p++;
	gsize n = strlen(p);
	while (n && space(p[n - 1]))
		n--;
	memmove(s, p, n);
	s[n] = 0;
	return s;
}

char *g_strdelimit(char *s, const char *chars, char with)
{
	for (char *p = s; *p; p++)
		if (strchr(chars, *p))
			*p = with;
	return s;
}

int g_strcmp0(const char *a, const char *b)
{
	return a && b ? strcmp(a, b) : (a != NULL) - (b != NULL);
}

gboolean g_str_has_prefix(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }

gboolean g_str_has_suffix(const char *s, const char *p)
{
	gsize a = strlen(s), b = strlen(p);
	return a >= b && !strcmp(s + a - b, p);
}

int g_ascii_strcasecmp(const char *a, const char *b)
{
	for (;; a++, b++) {
		int x = (guchar)*a, y = (guchar)*b;
		x += x >= 'A' && x <= 'Z' ? 32 : 0;
		y += y >= 'A' && y <= 'Z' ? 32 : 0;
		if (x != y || !x)
			return x - y;
	}
}

const char *g_strerror(int e) { return strerror(e); }

/* --- UTF-8 --- */

/* Length of the valid character at p, or 0. */
static int utf8_char(const guchar *p, gsize len, guint32 *out)
{
	if (!len)
		return 0;
	int n = p[0] < 0x80 ? 1 : p[0] >= 0xc2 && p[0] < 0xe0 ? 2 :
		(p[0] & 0xf0) == 0xe0 ? 3 : p[0] >= 0xf0 && p[0] < 0xf5 ? 4 : 0;
	if (!n || (gsize)n > len)
		return 0;
	guint32 c = n == 1 ? p[0] : p[0] & (0x7f >> n);
	for (int i = 1; i < n; i++) {
		if ((p[i] & 0xc0) != 0x80)
			return 0;
		c = c << 6 | (p[i] & 0x3f);
	}
	if ((n == 3 && c < 0x800) || (n == 4 && (c < 0x10000 || c > 0x10ffff)) || (c >= 0xd800 && c < 0xe000))
		return 0;
	if (out)
		*out = c;
	return n;
}

gboolean g_utf8_validate(const char *s, gssize len, const char **end)
{
	gsize left = len < 0 ? strlen(s) : (gsize)len;
	while (left) {
		int n = *s ? utf8_char((const guchar *)s, left, NULL) : 0;
		if (!n)
			break;
		s += n;
		left -= n;
	}
	if (end)
		*end = s;
	return !left;
}

char *g_utf8_make_valid(const char *s, gssize len)
{
	gsize left = len < 0 ? strlen(s) : (gsize)len;
	GString *r = g_string_new(NULL);
	while (left) {
		const char *end;
		g_utf8_validate(s, left, &end);
		for (; s < end; s++, left--)
			g_string_append_c(r, *s);
		if (left) {
			g_string_append(r, "\xef\xbf\xbd");
			s++;
			left--;
		}
	}
	return g_string_free(r, FALSE);
}

#ifdef _WIN32
wchar_t *glite_wide(const char *s)
{
	int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
	wchar_t *w = g_malloc0((MAX(n, 0) + 1) * sizeof *w);
	MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
	return w;
}

char *glite_utf8(const wchar_t *w)
{
	int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
	char *s = g_malloc0(MAX(n, 0) + 1);
	WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
	return s;
}

char *glite_win_error(unsigned long code)
{
	wchar_t buf[512] = L"";
	if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0, buf, 512, NULL))
		return g_strdup_printf("error %lu", code);
	return g_strstrip(glite_utf8(buf));
}

char *g_utf8_casefold(const char *s, gssize len)
{
	g_autofree wchar_t *w = glite_wide(s);
	CharLowerW(w);
	return glite_utf8(w);
}

int g_utf8_collate(const char *a, const char *b)
{
	g_autofree wchar_t *x = glite_wide(a), *y = glite_wide(b);
	return CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, x, -1, y, -1) - CSTR_EQUAL;
}
#else
char *g_utf8_casefold(const char *s, gssize len)
{
	GString *r = g_string_new(NULL);
	guint32 c;
	int n;
	for (; (n = utf8_char((const guchar *)s, strlen(s), &c)); s += n) {
		c = towlower(c);
		if (c < 0x80) {
			g_string_append_c(r, c);
		} else if (c < 0x800) {
			g_string_append_c(r, 0xc0 | c >> 6);
			g_string_append_c(r, 0x80 | (c & 0x3f));
		} else if (c < 0x10000) {
			g_string_append_c(r, 0xe0 | c >> 12);
			g_string_append_c(r, 0x80 | (c >> 6 & 0x3f));
			g_string_append_c(r, 0x80 | (c & 0x3f));
		} else {
			for (int i = 0; i < n; i++)
				g_string_append_c(r, s[i]);
		}
	}
	return g_string_free(r, FALSE);
}

int g_utf8_collate(const char *a, const char *b)
{
	return strcoll(a, b);
}
#endif

char *g_filename_display_name(const char *s) { return g_utf8_make_valid(s, -1); }

char *g_filename_display_basename(const char *s)
{
	g_autofree char *base = g_path_get_basename(s);
	return g_utf8_make_valid(base, -1);
}

char *g_format_size_full(guint64 size, int flags)
{
	const gboolean iec = flags & G_FORMAT_SIZE_IEC_UNITS;
	const double step = iec ? 1024 : 1000;
	double v = size;
	int unit = -1;
	if (size < step)
		return g_strdup_printf(size == 1 ? "%u byte" : "%u bytes", (guint)size);
	while (v >= step && unit < 5) {
		v /= step;
		unit++;
	}
	return g_strdup_printf("%.1f\xc2\xa0%c%s", v, (iec ? "KMGTPE" : "kMGTPE")[unit], iec ? "iB" : "B");
}

GString *g_string_new(const char *s)
{
	GString *r = g_new0(GString, 1);
	r->cap = 32;
	r->str = g_malloc0(r->cap);
	return s ? g_string_append(r, s) : r;
}

char *g_string_free(GString *s, gboolean all)
{
	char *r = s->str;
	free(s);
	if (all) {
		free(r);
		r = NULL;
	}
	return r;
}

static void reserve(GString *s, gsize more)
{
	if (more > SIZE_MAX / 2 - s->len)
		check(NULL);
	if (s->len + more + 1 > s->cap) {
		while (s->len + more + 1 > s->cap)
			s->cap *= 2;
		s->str = g_realloc(s->str, s->cap);
	}
}

GString *g_string_append(GString *s, const char *t)
{
	gsize n = strlen(t);
	reserve(s, n);
	memcpy(s->str + s->len, t, n + 1);
	s->len += n;
	return s;
}

GString *g_string_append_c(GString *s, char c)
{
	reserve(s, 1);
	s->str[s->len++] = c;
	s->str[s->len] = 0;
	return s;
}

GString *g_string_truncate(GString *s, gsize len)
{
	s->len = MIN(s->len, len);
	s->str[s->len] = 0;
	return s;
}

void g_string_append_printf(GString *s, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	g_autofree char *t = g_strdup_vprintf(fmt, ap);
	va_end(ap);
	g_string_append(s, t);
}

/* --- containers --- */

GPtrArray *g_ptr_array_new_with_free_func(GDestroyNotify f)
{
	GPtrArray *a = g_new0(GPtrArray, 1);
	a->free = f;
	return a;
}

void g_ptr_array_insert(GPtrArray *a, int at, gpointer p)
{
	guint i = at < 0 ? a->len : (guint)at;
	a->pdata = grow(a->pdata, &a->cap, (gsize)a->len + 1, sizeof(gpointer));
	memmove(a->pdata + i + 1, a->pdata + i, (a->len - i) * sizeof(gpointer));
	a->pdata[i] = p;
	a->len++;
}

void g_ptr_array_add(GPtrArray *a, gpointer p) { g_ptr_array_insert(a, -1, p); }

gpointer g_ptr_array_remove_index(GPtrArray *a, guint i)
{
	gpointer p = a->pdata[i];
	memmove(a->pdata + i, a->pdata + i + 1, (a->len - i - 1) * sizeof(gpointer));
	a->len--;
	if (a->free && p)
		a->free(p);
	return p;
}

gboolean g_ptr_array_remove(GPtrArray *a, gpointer p)
{
	guint i;
	if (!g_ptr_array_find(a, p, &i))
		return FALSE;
	g_ptr_array_remove_index(a, i);
	return TRUE;
}

/* Merge sort: qsort is slow for sorted input on some systems, and not stable. */
static void sort(gpointer *a, gpointer *tmp, guint n, GCompareFunc f)
{
	if (n < 2)
		return;
	guint m = n / 2, i = 0, j = m, k = 0;
	sort(a, tmp, m, f);
	sort(a + m, tmp, n - m, f);
	while (i < m && j < n)
		tmp[k++] = f(&a[j], &a[i]) < 0 ? a[j++] : a[i++];
	while (i < m)
		tmp[k++] = a[i++];
	while (j < n)
		tmp[k++] = a[j++];
	memcpy(a, tmp, n * sizeof *a);
}

void g_ptr_array_sort(GPtrArray *a, GCompareFunc f)
{
	g_autofree gpointer *tmp = g_malloc(a->len * sizeof(gpointer));
	sort(a->pdata, tmp, a->len, f);
}

gboolean g_ptr_array_find_with_equal_func(GPtrArray *a, gconstpointer p, GEqualFunc f, guint *index)
{
	for (guint i = 0; i < a->len; i++) {
		if (f ? f(a->pdata[i], p) : a->pdata[i] == p) {
			if (index)
				*index = i;
			return TRUE;
		}
	}
	return FALSE;
}

gpointer *g_ptr_array_free(GPtrArray *a, gboolean all)
{
	gpointer *p = a->pdata;
	if (all) {
		for (guint i = 0; a->free && i < a->len; i++)
			if (p[i])
				a->free(p[i]);
		free(p);
		p = NULL;
	}
	free(a);
	return p;
}

void g_ptr_array_unref(GPtrArray *a) { g_ptr_array_free(a, TRUE); }

GArray *g_array_new(gboolean zero_end, gboolean clear, guint size)
{
	GArray *a = g_new0(GArray, 1);
	a->size = size;
	return a;
}

void g_array_append_vals(GArray *a, const void *p, guint n)
{
	a->data = grow(a->data, &a->cap, (gsize)a->len + n, a->size);
	memcpy(a->data + (gsize)a->len * a->size, p, (gsize)n * a->size);
	a->len += n;
}

void g_array_set_size(GArray *a, guint n)
{
	a->data = grow(a->data, &a->cap, n, a->size);
	if (n > a->len)
		memset(a->data + (gsize)a->len * a->size, 0, (gsize)(n - a->len) * a->size);
	a->len = n;
}

void g_array_unref(GArray *a)
{
	free(a->data);
	free(a);
}

GByteArray *g_byte_array_new(void) { return g_new0(GByteArray, 1); }

void g_byte_array_set_size(GByteArray *a, guint n)
{
	a->data = grow(a->data, &a->cap, n, 1);
	a->len = n;
}

void g_byte_array_append(GByteArray *a, const void *p, guint n)
{
	guint at = a->len;
	if (n > UINT_MAX - at)
		check(NULL);
	if (!n)
		return;
	g_byte_array_set_size(a, at + n);
	memcpy(a->data + at, p, n);
}

void g_byte_array_unref(GByteArray *a)
{
	free(a->data);
	free(a);
}

GBytes *g_byte_array_free_to_bytes(GByteArray *a)
{
	GBytes *b = g_bytes_new_take(a->data, a->len);
	free(a);
	return b;
}

GBytes *g_bytes_new_take(void *p, gsize n)
{
	GBytes *b = g_new0(GBytes, 1);
	b->data = p;
	b->len = n;
	b->refs = 1;
	return b;
}

GBytes *g_bytes_new(const void *p, gsize n)
{
	void *d = g_malloc(n);
	if (n)
		memcpy(d, p, n);
	return g_bytes_new_take(d, n);
}

GBytes *g_bytes_ref(GBytes *b)
{
	__atomic_add_fetch(&b->refs, 1, __ATOMIC_RELAXED);
	return b;
}

void g_bytes_unref(GBytes *b)
{
	if (__atomic_sub_fetch(&b->refs, 1, __ATOMIC_ACQ_REL))
		return;
	free(b->data);
	free(b);
}

const void *g_bytes_get_data(GBytes *b, gsize *n)
{
	if (n)
		*n = b->len;
	return b->len ? b->data : NULL;
}

gsize g_bytes_get_size(GBytes *b) { return b->len; }

typedef struct Entry { struct Entry *next; char *key; gpointer value; } Entry;
struct GHashTable { Entry **bucket; guint buckets, count; };

guint g_str_hash(gconstpointer s)
{
	guint h = 5381;
	for (const guchar *p = s; *p; p++)
		h = h * 33 + *p;
	return h;
}

gboolean g_str_equal(gconstpointer a, gconstpointer b) { return !strcmp(a, b); }

GHashTable *g_hash_table_new_full(GHashFunc h, GEqualFunc e, GDestroyNotify k, GDestroyNotify v)
{
	GHashTable *t = g_new0(GHashTable, 1);
	t->buckets = 64;
	t->bucket = g_new0(Entry *, t->buckets);
	return t;
}

static Entry *entry(GHashTable *t, const char *key)
{
	Entry *e = t->bucket[g_str_hash(key) & (t->buckets - 1)];
	while (e && strcmp(e->key, key))
		e = e->next;
	return e;
}

void g_hash_table_insert(GHashTable *t, gpointer key, gpointer value)
{
	Entry *e = entry(t, key);
	if (e) {
		free(key);
		e->value = value;
		return;
	}
	if (t->count >= t->buckets) {
		guint n = t->buckets * 2;
		Entry **b = g_new0(Entry *, n), *next;
		for (guint i = 0; i < t->buckets; i++)
			for (e = t->bucket[i]; e; e = next) {
				guint h = g_str_hash(e->key) & (n - 1);
				next = e->next;
				e->next = b[h];
				b[h] = e;
			}
		free(t->bucket);
		t->bucket = b;
		t->buckets = n;
	}
	guint h = g_str_hash(key) & (t->buckets - 1);
	e = g_new0(Entry, 1);
	*e = (Entry){ t->bucket[h], key, value };
	t->bucket[h] = e;
	t->count++;
}

gpointer g_hash_table_lookup(GHashTable *t, gconstpointer key)
{
	Entry *e = entry(t, key);
	return e ? e->value : NULL;
}

gboolean g_hash_table_contains(GHashTable *t, gconstpointer key) { return entry(t, key) != NULL; }

void g_hash_table_iter_init(GHashTableIter *it, GHashTable *t)
{
	*it = (GHashTableIter){ t, 0, NULL };
}

gboolean g_hash_table_iter_next(GHashTableIter *it, gpointer *key, gpointer *value)
{
	Entry *e = it->next;
	while (!e && it->bucket < it->t->buckets)
		e = it->t->bucket[it->bucket++];
	if (!e)
		return FALSE;
	if (key)
		*key = e->key;
	if (value)
		*value = e->value;
	it->next = e->next;
	return TRUE;
}

void g_hash_table_unref(GHashTable *t)
{
	for (guint i = 0; i < t->buckets; i++)
		for (Entry *e = t->bucket[i], *next; e; e = next) {
			next = e->next;
			free(e->key);
			free(e);
		}
	free(t->bucket);
	free(t);
}

/* --- errors --- */

void g_set_error_literal(GError **error, GQuark domain, int code, const char *msg)
{
	if (!error)
		return;
	*error = g_new0(GError, 1);
	**error = (GError){ domain, code, g_strdup(msg) };
}

void g_set_error(GError **error, GQuark domain, int code, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	g_autofree char *msg = g_strdup_vprintf(fmt, ap);
	va_end(ap);
	g_set_error_literal(error, domain, code, msg);
}

void g_propagate_error(GError **dest, GError *src)
{
	if (dest)
		*dest = src;
	else
		g_error_free(src);
}

gboolean g_error_matches(const GError *e, GQuark domain, int code)
{
	return e && e->domain == domain && e->code == code;
}

void g_error_free(GError *e)
{
	free(e->message);
	free(e);
}

void g_clear_error(GError **e)
{
	if (e && *e) {
		g_error_free(*e);
		*e = NULL;
	}
}

GCancellable *g_cancellable_new(void) { return g_new0(GCancellable, 1); }
void g_cancellable_cancel(GCancellable *c) { __atomic_store_n(&c->cancelled, 1, __ATOMIC_RELAXED); }
gboolean g_cancellable_is_cancelled(GCancellable *c) { return c && __atomic_load_n(&c->cancelled, __ATOMIC_RELAXED); }

gboolean g_cancellable_set_error_if_cancelled(GCancellable *c, GError **error)
{
	if (!g_cancellable_is_cancelled(c))
		return FALSE;
	g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Operation was cancelled");
	return TRUE;
}

/* --- files --- */

char *g_build_filename(const char *first, ...)
{
	GString *s = g_string_new(first);
	va_list ap;
	const char *p;
	va_start(ap, first);
	while ((p = va_arg(ap, const char *))) {
		while (s->len > 1 && IS_SEP(s->str[s->len - 1]))
			g_string_truncate(s, s->len - 1);
		while (IS_SEP(*p))
			p++;
		if (s->len && !IS_SEP(s->str[s->len - 1]))
			g_string_append(s, SEP);
		g_string_append(s, p);
	}
	va_end(ap);
	return g_string_free(s, FALSE);
}

char *g_path_get_basename(const char *path)
{
	gsize end = strlen(path);
	while (end && IS_SEP(path[end - 1]))
		end--;
	gsize start = end;
	while (start && !IS_SEP(path[start - 1]))
		start--;
	return end ? g_strndup(path + start, end - start) : g_strdup(*path ? SEP : ".");
}

static FILE *open_file(const char *path)
{
#ifdef _WIN32
	g_autofree wchar_t *w = glite_wide(path);
	return _wfopen(w, L"rb");
#else
	return fopen(path, "rb");
#endif
}

gboolean g_file_get_contents(const char *path, char **data, gsize *len, GError **error)
{
	FILE *f = open_file(path);
	GString *s = g_string_new(NULL);
	gsize n = 1;
	while (f && n) {
		reserve(s, 65536);
		n = fread(s->str + s->len, 1, 65536, f);
		s->len += n;
	}
	if (!f || ferror(f)) {
		g_set_error(error, G_FILE_ERROR, errno, "Cannot read %s: %s", path, strerror(errno));
		g_string_free(s, TRUE);
		if (f)
			fclose(f);
		return FALSE;
	}
	fclose(f);
	s->str[s->len] = 0;
	if (len)
		*len = s->len;
	*data = g_string_free(s, FALSE);
	return TRUE;
}

void g_printerr(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	g_autofree char *s = g_strdup_vprintf(fmt, ap);
	va_end(ap);
	fputs(s, stderr);
}

#ifdef _WIN32

struct GDir { HANDLE h; WIN32_FIND_DATAW data; gboolean more; char *name; };

GDir *g_dir_open(const char *path, guint flags, GError **error)
{
	g_autofree char *pattern = g_build_filename(path, "*", NULL);
	g_autofree wchar_t *w = glite_wide(pattern);
	GDir *d = g_new0(GDir, 1);
	d->h = FindFirstFileW(w, &d->data);
	if (d->h == INVALID_HANDLE_VALUE) {
		g_autofree char *msg = glite_win_error(GetLastError());
		g_set_error(error, G_FILE_ERROR, 0, "Cannot open the folder %s: %s", path, msg);
		free(d);
		return NULL;
	}
	d->more = TRUE;
	return d;
}

const char *g_dir_read_name(GDir *d)
{
	while (d->more) {
		free(d->name);
		d->name = glite_utf8(d->data.cFileName);
		d->more = FindNextFileW(d->h, &d->data);
		if (strcmp(d->name, ".") && strcmp(d->name, ".."))
			return d->name;
	}
	return NULL;
}

void g_dir_close(GDir *d)
{
	FindClose(d->h);
	free(d->name);
	free(d);
}

gboolean g_file_test(const char *path, int test)
{
	g_autofree wchar_t *w = glite_wide(path);
	DWORD a = GetFileAttributesW(w);
	if (a == INVALID_FILE_ATTRIBUTES)
		return FALSE;
	return (test & G_FILE_TEST_EXISTS) || ((test & G_FILE_TEST_IS_DIR) && a & FILE_ATTRIBUTE_DIRECTORY) ||
		((test & G_FILE_TEST_IS_SYMLINK) && a & FILE_ATTRIBUTE_REPARSE_POINT);
}

int g_mkdir_with_parents(const char *path, int mode)
{
	g_autofree wchar_t *w = glite_wide(path);
	for (wchar_t *p = w; *p; p++) {
		if (p == w || !IS_SEP(*p) || p[-1] == ':' || IS_SEP(p[-1]))
			continue;
		wchar_t c = *p;
		*p = 0;
		CreateDirectoryW(w, NULL); /* fails for \\server, which is fine */
		*p = c;
	}
	if (CreateDirectoryW(w, NULL) || g_file_test(path, G_FILE_TEST_IS_DIR))
		return 0;
	errno = GetLastError() == ERROR_ACCESS_DENIED ? EACCES : GetLastError() == ERROR_ALREADY_EXISTS ? EEXIST : ENOENT;
	return -1;
}

const char *g_get_user_config_dir(void)
{
	static char *dir;
	wchar_t w[MAX_PATH];
	if (!dir)
		dir = SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, w) == S_OK ? glite_utf8(w) : g_strdup(".");
	return dir;
}

gint64 g_get_real_time(void)
{
	FILETIME t;
	GetSystemTimeAsFileTime(&t);
	return (gint64)(((guint64)t.dwHighDateTime << 32 | t.dwLowDateTime) / 10 - 11644473600000000ull);
}

#else

struct GDir { DIR *d; };

GDir *g_dir_open(const char *path, guint flags, GError **error)
{
	DIR *d = opendir(path);
	if (!d) {
		g_set_error(error, G_FILE_ERROR, errno, "Cannot open the folder %s: %s", path, strerror(errno));
		return NULL;
	}
	GDir *g = g_new0(GDir, 1);
	g->d = d;
	return g;
}

const char *g_dir_read_name(GDir *d)
{
	struct dirent *e;
	while ((e = readdir(d->d)))
		if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
			return e->d_name;
	return NULL;
}

void g_dir_close(GDir *d)
{
	closedir(d->d);
	free(d);
}

gboolean g_file_test(const char *path, int test)
{
	struct stat st;
	if (test & G_FILE_TEST_IS_SYMLINK && lstat(path, &st) == 0 && S_ISLNK(st.st_mode))
		return TRUE;
	if (stat(path, &st) < 0)
		return FALSE;
	return (test & G_FILE_TEST_EXISTS) || ((test & G_FILE_TEST_IS_DIR) && S_ISDIR(st.st_mode));
}

int g_mkdir_with_parents(const char *path, int mode)
{
	g_autofree char *p = g_strdup(path);
	for (char *s = p + 1; *p && *s; s++) {
		if (*s != '/')
			continue;
		*s = 0;
		mkdir(p, mode);
		*s = '/';
	}
	if (mkdir(p, mode) == 0 || (errno == EEXIST && g_file_test(p, G_FILE_TEST_IS_DIR)))
		return 0;
	return -1;
}

const char *g_get_user_config_dir(void)
{
	static char *dir;
	const char *x = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (!dir)
		dir = x && *x == '/' ? g_strdup(x) : g_build_filename(home ? home : ".", ".config", NULL);
	return dir;
}

gint64 g_get_real_time(void)
{
	struct timeval t;
	gettimeofday(&t, NULL);
	return (gint64)t.tv_sec * G_USEC_PER_SEC + t.tv_usec;
}

#endif
