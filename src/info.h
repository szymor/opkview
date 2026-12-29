/* What a package contains, and everything derived from it. */
#pragma once
#include "opk.h"
#include "parse.h"

typedef struct {
	OpkNode *node;        /* the .desktop file */
	char *text;           /* its contents as UTF-8 */
	char *platform;       /* NULL when the file name has none */
	char *name, *comment, *version, *exec, *icon, *manual, *categories, *mime;
	gboolean terminal;
	char *program;        /* first word of Exec, or NULL */
	OpkNode *program_node, *icon_node, *manual_node;
} OpkApp;

typedef struct {
	OpkNode *node;
	FileKind kind;
	char *desc;
	ElfInfo *elf;         /* NULL unless ELF */
} OpkBinary;

typedef struct {
	Opk *opk;
	GPtrArray *apps;      /* OpkApp */
	GPtrArray *binaries;  /* OpkBinary: every program named by an app, once */
} OpkInfo;

OpkInfo *opk_info_load(const char *path, GError **error);
void opk_info_free(OpkInfo *info);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(OpkInfo, opk_info_free)

OpkBinary *opk_binary_load(Opk *opk, OpkNode *node);
void opk_binary_free(OpkBinary *b);
/* Comma separated and without duplicates, or NULL. */
char *opk_info_platforms(OpkInfo *info);
/* First icon that exists, or NULL. */
OpkNode *opk_info_icon(OpkInfo *info);
/* Title of the first app, or the file name. */
char *opk_info_title(OpkInfo *info);
char *node_display_path(const OpkNode *node);

/* --- reports --- */

void report_text(OpkInfo *info, GString *out);
void report_json(OpkInfo *info, GString *out);
void json_string(GString *out, const char *s);

/* --- checks --- */

typedef enum { ISSUE_NOTE, ISSUE_WARNING, ISSUE_ERROR } Severity;
typedef struct { Severity severity; char *text; } Issue;

GPtrArray *issues_new(void);
void issue_add(GPtrArray *issues, Severity s, const char *fmt, ...) G_GNUC_PRINTF(3, 4);
Severity issues_worst(GPtrArray *issues);
void issues_text(GPtrArray *issues, GString *out);
const char *severity_name(Severity s);

/* Mistakes a packager would want to know about. */
GPtrArray *opk_check(OpkInfo *info);

/* --- devices --- */

typedef struct {
	char *id, *name;
	char **platforms;     /* desktop file platforms this device accepts */
	char *arch;           /* "mips" or "arm" */
	int bits;
	gboolean big_endian;
	int isa, isa_rev;     /* highest supported, as in ElfInfo */
	FloatAbi fp;
	Libc libc;
	char **libs;          /* library names up to ".so", or NULL when unknown */
} Device;

/* Built-in profiles, then those in ~/.config/opkview/devices/ (*.ini). */
GPtrArray *devices_load(void);
Device *device_from_file(const char *path, GError **error);
void device_free(Device *d);
Device *device_find(GPtrArray *devices, const char *id);
/* The first device that accepts a platform of this package, or NULL. */
Device *device_guess(GPtrArray *devices, OpkInfo *info);
/* Reasons why the package might not run. ISSUE_ERROR means it will not. */
GPtrArray *device_check(const Device *d, OpkInfo *info);
const char *device_verdict(GPtrArray *issues);

/* --- comparison --- */

/* Appends a report; returns TRUE if the packages differ. */
gboolean opk_diff(OpkInfo *a, OpkInfo *b, GString *out, GCancellable *cancel, GError **error);
/* TRUE if both files have the same contents. */
gboolean opk_same_content(Opk *a, OpkNode *na, Opk *b, OpkNode *nb, GCancellable *cancel, GError **error);

/* --- repacking --- */

typedef struct {
	char *path;           /* inside the package */
	GBytes *data;         /* new contents, or NULL to delete */
} OpkEdit;

OpkEdit *opk_edit_new(const char *path, GBytes *data);
void opk_edit_free(OpkEdit *e);
/* Writes a changed copy of src to dest, which may be the same file. The result
 * is compared with the source before it replaces dest. */
gboolean opk_repack(const char *src, const char *dest, GPtrArray *edits,
	GCancellable *cancel, GError **error);
/* Packs a directory. comp may be NULL for gzip, block 0 for the default. */
gboolean opk_pack(const char *dir, const char *dest, const char *comp, guint block,
	GCancellable *cancel, GError **error);

/* --- folders --- */

typedef struct {
	char *path;
	char *title, *platforms, *categories, *version;
	guint64 size;
	GBytes *icon;         /* image file, or NULL */
	char *error;          /* set when the package cannot be read */
	int same_file;        /* number of a group of identical files, or 0 */
	int same_app;         /* number of a group with equal title and platform, or 0 */
} LibraryItem;

/* Finds *.opk below dir. */
GPtrArray *library_scan(const char *dir, GCancellable *cancel, GError **error);
void library_item_free(LibraryItem *i);
gboolean library_item_matches(const LibraryItem *i, const char *query);

/* --- shared by the interfaces --- */

typedef struct {
	char *text;           /* always set, also a fallback for the image */
	GBytes *image;        /* the image file, or NULL */
} Preview;

Preview *preview_load(OpkInfo *info, OpkNode *node);
void preview_free(Preview *p);
/* Factor to enlarge small pixel art by, at least 1. */
int preview_zoom(int width, int height, int target);
/* FALSE for sizes that no icon or screenshot has. */
gboolean image_size_ok(gint64 width, gint64 height);
/* Text for the problems page and the compatibility page. */
char *problems_text(OpkInfo *info, guint *count);
char *compat_text(const Device *d, OpkInfo *info);
char *library_item_note(const LibraryItem *i);
/* TRUE if extracting node (or everything, for the root) would hit existing files. */
gboolean extract_would_replace(OpkNode *node, const char *dest);

/* Changes to a package that are not written yet. */
typedef struct {
	char *path;
	GPtrArray *files, *old, *text;  /* names and contents of the .desktop files */
	guint current;
} Draft;

typedef struct { const char *key, *label, *hint; } DraftField;
#define DRAFT_FIELDS 9
extern const DraftField draft_fields[DRAFT_FIELDS];

Draft *draft_new(OpkInfo *info);
void draft_free(Draft *d);
/* Value in the current .desktop file, never NULL. */
char *draft_get(Draft *d, int field);
/* Leaves the file alone when the value is the same. */
void draft_set(Draft *d, int field, const char *value);
/* The edits to write, or NULL with a reason. image is a PNG file or NULL. */
GPtrArray *draft_finish(Draft *d, const char *image, GError **error);
