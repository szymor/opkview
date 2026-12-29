/* Read access to OPK packages (squashfs images). */
#pragma once
#include <gio/gio.h>
#include <sys/stat.h>

typedef struct Opk Opk;
typedef struct OpkNode OpkNode;

struct OpkNode {
	char *name;          /* raw bytes, checked: never "", ".", ".." or with '/' */
	mode_t mode;
	guint64 size;        /* regular files only */
	gint64 mtime;
	char *target;        /* symlinks only */
	guint64 inode;
	OpkNode *parent;     /* NULL for the root */
	GPtrArray *children; /* directories only, sorted by name */
};

#define OPK_ERROR opk_error_quark()
GQuark opk_error_quark(void);
enum { OPK_ERROR_FORMAT, OPK_ERROR_READ, OPK_ERROR_EXTRACT, OPK_ERROR_PACK, OPK_ERROR_ARG };

Opk *opk_open(const char *path, GError **error);
void opk_close(Opk *opk);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(Opk, opk_close)

OpkNode *opk_root(Opk *opk);
const char *opk_path(Opk *opk);
const char *opk_compression(Opk *opk);
guint opk_block_size(Opk *opk);
guint64 opk_file_size(Opk *opk);
guint64 opk_content_size(Opk *opk);

/* Follows symlinks inside the package. A leading "/" or "./" is ignored. */
OpkNode *opk_lookup(Opk *opk, const char *path);
/* Path inside the package, without a leading slash. */
char *opk_node_path(const OpkNode *node);

/* Reads up to len bytes at offset; returns the count or -1. */
gssize opk_pread(Opk *opk, const OpkNode *node, void *buf, gsize len,
	guint64 offset, GError **error);
/* Reads at most max bytes from the start of a file. */
GBytes *opk_read(Opk *opk, const OpkNode *node, gsize max, GError **error);

typedef enum {
	OPK_EXTRACT_OVERWRITE = 1 << 0,
	OPK_EXTRACT_STRICT = 1 << 1,  /* fail on device files instead of skipping */
} OpkExtractFlags;

/* Extracts the contents of a directory, or a single file or symlink, into the
 * existing directory dest. Never writes outside dest. */
gboolean opk_extract(Opk *opk, const OpkNode *node, const char *dest,
	OpkExtractFlags flags, guint *skipped, GCancellable *cancel, GError **error);

/* mkdir -p for a directory chosen by the user. */
gboolean opk_make_dir(const char *path, GError **error);
