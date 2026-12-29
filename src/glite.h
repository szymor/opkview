/* A small replacement for the GLib functions that the core uses, with the same
 * names and behaviour, for systems without GLib. Only what is needed is here. */
#pragma once
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

typedef int gboolean;
typedef char gchar;
typedef unsigned char guchar;
typedef unsigned int guint;
typedef int8_t gint8;
typedef uint8_t guint8;
typedef uint16_t guint16;
typedef int16_t gint16;
typedef uint32_t guint32;
typedef int64_t gint64;
typedef uint64_t guint64;
typedef size_t gsize;
typedef ptrdiff_t gssize;
typedef void *gpointer;
typedef const void *gconstpointer;
typedef void (*GDestroyNotify)(gpointer);
typedef int (*GCompareFunc)(gconstpointer, gconstpointer);
typedef gboolean (*GEqualFunc)(gconstpointer, gconstpointer);
typedef guint (*GHashFunc)(gconstpointer);

#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#undef MIN
#undef MAX
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(x, lo, hi) ((x) > (hi) ? (hi) : (x) < (lo) ? (lo) : (x))
#define G_N_ELEMENTS(a) (sizeof(a) / sizeof((a)[0]))
#define G_MAXINT64 INT64_MAX
#define G_MAXUINT32 UINT32_MAX
#define G_MAXUINT16 UINT16_MAX
#define G_MAXINT16 INT16_MAX
#define G_MININT16 INT16_MIN
#define G_USEC_PER_SEC 1000000
#ifdef _WIN32
#define G_GUINT64_FORMAT "llu"
#define G_GINT64_FORMAT "lld"
#define G_GNUC_PRINTF(f, a) __attribute__((format(gnu_printf, f, a)))
#else
#define G_GUINT64_FORMAT "lu"
#define G_GINT64_FORMAT "ld"
#define G_GNUC_PRINTF(f, a) __attribute__((format(printf, f, a)))
#endif
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define GUINT64_TO_LE(v) __builtin_bswap64(v)
#else
#define GUINT64_TO_LE(v) (v)
#endif

/* memory; like GLib, running out of it ends the program */
void *g_malloc(gsize n) __attribute__((malloc));
void *g_malloc0(gsize n) __attribute__((malloc));
void *g_realloc(void *p, gsize n);
#define g_free free
#define g_new0(T, n) ((T *)g_malloc0(sizeof(T) * (gsize)(n)))
#define g_clear_pointer(pp, f) do { if (*(pp)) { f(*(pp)); *(pp) = NULL; } } while (0)
#define g_steal_pointer(pp) ({ __typeof__(*(pp)) stolen_ = *(pp); *(pp) = NULL; stolen_; })

/* cleanup at the end of the scope */
static inline void glite_autofree(void *p) { free(*(void **)p); }
#define g_autofree __attribute__((cleanup(glite_autofree)))
#define G_DEFINE_AUTOPTR_CLEANUP_FUNC(T, f) \
	typedef T *T##_autoptr; \
	static inline void glite_auto_##T(T **p) { if (*p) f(*p); }
#define g_autoptr(T) __attribute__((cleanup(glite_auto_##T))) T##_autoptr
#define g_auto(T) __attribute__((cleanup(glite_auto_##T))) T

/* strings */
typedef char **GStrv;
char *g_strdup(const char *s);
char *g_strndup(const char *s, gsize n);
char *g_strdup_printf(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
char *g_strdup_vprintf(const char *fmt, va_list ap) G_GNUC_PRINTF(1, 0);
char *g_strconcat(const char *first, ...) __attribute__((sentinel));
char *g_strjoin(const char *sep, ...) __attribute__((sentinel));
char *g_strjoinv(const char *sep, char **parts);
char **g_strsplit(const char *s, const char *sep, int max); /* max must be -1 */
void g_strfreev(char **v);
static inline void glite_auto_GStrv(GStrv *v) { g_strfreev(*v); }
guint g_strv_length(char **v);
gboolean g_strv_contains(const char *const *v, const char *s);
char *g_strstrip(char *s);
char *g_strdelimit(char *s, const char *chars, char with);
int g_strcmp0(const char *a, const char *b);
gboolean g_str_has_prefix(const char *s, const char *p);
gboolean g_str_has_suffix(const char *s, const char *p);
int g_ascii_strcasecmp(const char *a, const char *b);
#define g_ascii_isalnum(c) (((c) >= '0' && (c) <= '9') || ((c) >= 'a' && (c) <= 'z') || ((c) >= 'A' && (c) <= 'Z'))
const char *g_strerror(int e);

/* UTF-8 */
gboolean g_utf8_validate(const char *s, gssize len, const char **end);
char *g_utf8_make_valid(const char *s, gssize len);
char *g_utf8_casefold(const char *s, gssize len);
int g_utf8_collate(const char *a, const char *b);
char *g_filename_display_name(const char *s);
char *g_filename_display_basename(const char *s);
enum { G_FORMAT_SIZE_DEFAULT = 0, G_FORMAT_SIZE_IEC_UNITS = 2 };
char *g_format_size_full(guint64 size, int flags);
#define g_format_size(size) g_format_size_full(size, 0)

typedef struct { char *str; gsize len, cap; } GString;
GString *g_string_new(const char *s);
char *g_string_free(GString *s, gboolean all);
GString *g_string_append(GString *s, const char *t);
GString *g_string_append_c(GString *s, char c);
GString *g_string_truncate(GString *s, gsize len);
void g_string_append_printf(GString *s, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static inline void glite_string_free(GString *s) { g_string_free(s, TRUE); }
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GString, glite_string_free)

/* containers */
typedef struct { gpointer *pdata; guint len, cap; GDestroyNotify free; } GPtrArray;
GPtrArray *g_ptr_array_new_with_free_func(GDestroyNotify f);
#define g_ptr_array_new() g_ptr_array_new_with_free_func(NULL)
void g_ptr_array_add(GPtrArray *a, gpointer p);
void g_ptr_array_insert(GPtrArray *a, int at, gpointer p);
gpointer g_ptr_array_remove_index(GPtrArray *a, guint i);
gboolean g_ptr_array_remove(GPtrArray *a, gpointer p);
void g_ptr_array_sort(GPtrArray *a, GCompareFunc f);
gboolean g_ptr_array_find_with_equal_func(GPtrArray *a, gconstpointer p, GEqualFunc f, guint *index);
#define g_ptr_array_find(a, p, index) g_ptr_array_find_with_equal_func(a, p, NULL, index)
gpointer *g_ptr_array_free(GPtrArray *a, gboolean all);
void g_ptr_array_unref(GPtrArray *a);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GPtrArray, g_ptr_array_unref)

typedef struct { char *data; guint len, cap, size; } GArray;
GArray *g_array_new(gboolean zero_end, gboolean clear, guint size);
void g_array_append_vals(GArray *a, const void *p, guint n);
void g_array_set_size(GArray *a, guint n); /* new elements are zero */
void g_array_unref(GArray *a);
#define g_array_append_val(a, v) g_array_append_vals(a, &(v), 1)
#define g_array_index(a, T, i) (((T *)(void *)(a)->data)[i])
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GArray, g_array_unref)

typedef struct { guint8 *data; guint len, cap; } GByteArray;
typedef struct { guint8 *data; gsize len; int refs; } GBytes;
GByteArray *g_byte_array_new(void);
void g_byte_array_append(GByteArray *a, const void *p, guint n);
void g_byte_array_set_size(GByteArray *a, guint n);
void g_byte_array_unref(GByteArray *a);
GBytes *g_byte_array_free_to_bytes(GByteArray *a);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GByteArray, g_byte_array_unref)
GBytes *g_bytes_new(const void *p, gsize n);
GBytes *g_bytes_new_take(void *p, gsize n);
GBytes *g_bytes_ref(GBytes *b); /* not from two threads at once */
void g_bytes_unref(GBytes *b);
const void *g_bytes_get_data(GBytes *b, gsize *n);
gsize g_bytes_get_size(GBytes *b);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GBytes, g_bytes_unref)

/* keys are strings owned by the table; values are not freed */
typedef struct GHashTable GHashTable;
typedef struct { GHashTable *t; guint bucket; void *next; } GHashTableIter;
guint g_str_hash(gconstpointer s);
gboolean g_str_equal(gconstpointer a, gconstpointer b);
GHashTable *g_hash_table_new_full(GHashFunc h, GEqualFunc e, GDestroyNotify k, GDestroyNotify v);
void g_hash_table_insert(GHashTable *t, gpointer key, gpointer value);
gpointer g_hash_table_lookup(GHashTable *t, gconstpointer key);
gboolean g_hash_table_contains(GHashTable *t, gconstpointer key);
void g_hash_table_iter_init(GHashTableIter *it, GHashTable *t);
gboolean g_hash_table_iter_next(GHashTableIter *it, gpointer *key, gpointer *value);
void g_hash_table_unref(GHashTable *t);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GHashTable, g_hash_table_unref)

/* errors */
typedef guint GQuark;
typedef struct { GQuark domain; int code; char *message; } GError;
#define G_DEFINE_QUARK(name, func) GQuark func##_quark(void) { return 1; }
#define G_FILE_ERROR 2
#define G_IO_ERROR 3
enum { G_IO_ERROR_CANCELLED = 19 };
#define g_file_error_from_errno(e) (e)
void g_set_error(GError **error, GQuark domain, int code, const char *fmt, ...) G_GNUC_PRINTF(4, 5);
void g_set_error_literal(GError **error, GQuark domain, int code, const char *msg);
void g_propagate_error(GError **dest, GError *src);
gboolean g_error_matches(const GError *e, GQuark domain, int code);
void g_error_free(GError *e);
void g_clear_error(GError **e);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GError, g_error_free)

typedef struct { volatile int cancelled; } GCancellable;
GCancellable *g_cancellable_new(void);
void g_cancellable_cancel(GCancellable *c);
gboolean g_cancellable_is_cancelled(GCancellable *c);
gboolean g_cancellable_set_error_if_cancelled(GCancellable *c, GError **error);

/* files; names are UTF-8 on Windows */
typedef struct GDir GDir;
GDir *g_dir_open(const char *path, guint flags, GError **error);
const char *g_dir_read_name(GDir *d);
void g_dir_close(GDir *d);
enum { G_FILE_TEST_IS_SYMLINK = 2, G_FILE_TEST_IS_DIR = 4, G_FILE_TEST_EXISTS = 16 };
gboolean g_file_test(const char *path, int test);
gboolean g_file_get_contents(const char *path, char **data, gsize *len, GError **error);
int g_mkdir_with_parents(const char *path, int mode);
char *g_build_filename(const char *first, ...) __attribute__((sentinel));
char *g_path_get_basename(const char *path);
const char *g_get_user_config_dir(void);
gint64 g_get_real_time(void);
void g_printerr(const char *fmt, ...) G_GNUC_PRINTF(1, 2);

#ifdef _WIN32
#include <wchar.h>
wchar_t *glite_wide(const char *utf8);
char *glite_utf8(const wchar_t *wide);
/* Message for a GetLastError() code. */
char *glite_win_error(unsigned long code);
#endif
