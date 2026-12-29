/* Writes squashfs 4.0 images. */
#pragma once
#include "opk.h"

#include <stdio.h>

typedef struct NewNode NewNode;
/* Fills buf with exactly len bytes from offset. */
typedef gboolean (*NewRead)(NewNode *n, void *buf, gsize len, guint64 offset, GError **error);

struct NewNode {
	char *name;
	mode_t mode;          /* type and permissions; folders, files and links only */
	guint32 mtime;
	guint64 size;         /* files */
	char *target;         /* links */
	GPtrArray *children;  /* folders */
	NewRead read;         /* files */
	gpointer data, owner; /* for read */
	GDestroyNotify free_data;
	/* used while writing */
	guint32 number;
	guint64 ref;
};

NewNode *new_node(const char *name, mode_t mode, gint64 mtime);
void new_node_free(NewNode *n);

/* Whether images with this compression can be written. */
gboolean image_can_compress(const char *comp);
gboolean image_write(NewNode *root, FILE *out, const char *comp, guint block,
	GCancellable *cancel, GError **error);
