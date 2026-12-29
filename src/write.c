#include "write.h"

#include <errno.h>
#include <string.h>
#include <time.h>

#include <common.h> /* squashfuse: which compression libraries there are */
#include <squashfs_fs.h>
#include <zlib.h>
#ifdef HAVE_LZO_LZO1X_H
#include <lzo/lzo1x.h>
#endif
#ifdef HAVE_LZMA_H
#include <lzma.h>
#endif
#ifdef HAVE_LZ4_H
#include <lz4.h>
#endif
#ifdef HAVE_ZSTD_H
#include <zstd.h>
#endif

#define META 8192
#define STORED_META 0x8000
#define STORED_DATA (1u << 24)
#define NONE 0xffffffffu

enum { FLAG_NO_FRAGMENTS = 0x10, FLAG_EXPORT = 0x80, FLAG_NO_XATTRS = 0x200, FLAG_COMP_OPTIONS = 0x400 };

/* A table made of compressed 8 KB blocks. */
typedef struct {
	GByteArray *out;
	guint8 buf[META];
	guint used;
	GArray *starts;       /* guint64: position of every block in out */
} Meta;

typedef struct {
	FILE *f;
	guint64 pos;
	int comp;
	guint block, level;
	guint8 *raw, *packed, *frag;
	gsize packed_size;
	void *work;
	guint frag_used;
	GByteArray *frag_table;
	guint fragments, inodes;
	Meta inode, dir;
	GArray *exports;      /* guint64: inode reference by number */
	GCancellable *cancel;
	GError **error;
} Image;

/* --- nodes --- */

NewNode *new_node(const char *name, mode_t mode, gint64 mtime)
{
	NewNode *n = g_new0(NewNode, 1);
	n->name = g_strdup(name);
	n->mode = mode;
	n->mtime = CLAMP(mtime, 0, G_MAXUINT32);
	if (S_ISDIR(mode))
		n->children = g_ptr_array_new_with_free_func((GDestroyNotify)new_node_free);
	return n;
}

void new_node_free(NewNode *n)
{
	if (!n)
		return;
	if (n->free_data)
		n->free_data(n->data);
	if (n->children)
		g_ptr_array_unref(n->children);
	g_free(n->name);
	g_free(n->target);
	g_free(n);
}

/* --- compression --- */

static int comp_id(const char *comp)
{
	if (!strcmp(comp, "gzip"))
		return ZLIB_COMPRESSION;
#ifdef HAVE_LZO_LZO1X_H
	if (!strcmp(comp, "lzo"))
		return LZO_COMPRESSION;
#endif
#ifdef HAVE_LZMA_H
	if (!strcmp(comp, "xz"))
		return XZ_COMPRESSION;
#endif
#ifdef HAVE_LZ4_H
	if (!strcmp(comp, "lz4"))
		return LZ4_COMPRESSION;
#endif
#ifdef HAVE_ZSTD_H
	if (!strcmp(comp, "zstd"))
		return ZSTD_COMPRESSION;
#endif
	return 0;
}

gboolean image_can_compress(const char *comp)
{
	return comp_id(comp) != 0;
}

/* Result size in im->packed, or 0 if it is no smaller than the input. */
static gsize pack(Image *im, const guint8 *in, gsize len)
{
	gsize n = 0;
	switch (im->comp) {
	case ZLIB_COMPRESSION: {
		uLongf z = im->packed_size;
		if (compress2(im->packed, &z, in, len, 9) == Z_OK)
			n = z;
		break;
	}
#ifdef HAVE_LZO_LZO1X_H
	case LZO_COMPRESSION: {
		lzo_uint z = im->packed_size;
		if (lzo1x_999_compress(in, len, im->packed, &z, im->work) == LZO_E_OK)
			n = z;
		break;
	}
#endif
#ifdef HAVE_LZMA_H
	case XZ_COMPRESSION: {
		lzma_options_lzma opt;
		size_t z = 0;
		lzma_lzma_preset(&opt, LZMA_PRESET_DEFAULT);
		opt.dict_size = MAX(im->block, META); /* the most a kernel reserves */
		lzma_filter f[] = { { LZMA_FILTER_LZMA2, &opt }, { LZMA_VLI_UNKNOWN, NULL } };
		if (lzma_stream_buffer_encode(f, LZMA_CHECK_CRC32, NULL, in, len, im->packed, &z,
				im->packed_size) == LZMA_OK)
			n = z;
		break;
	}
#endif
#ifdef HAVE_LZ4_H
	case LZ4_COMPRESSION:
		n = LZ4_compress_default((const char *)in, (char *)im->packed, len, im->packed_size);
		break;
#endif
#ifdef HAVE_ZSTD_H
	case ZSTD_COMPRESSION:
		n = ZSTD_compress(im->packed, im->packed_size, in, len, 15);
		if (ZSTD_isError(n))
			n = 0;
		break;
#endif
	}
	return n < len ? n : 0;
}

/* --- output --- */

static void le(guint8 *p, guint64 v, int size)
{
	for (int i = 0; i < size; i++)
		p[i] = v >> (8 * i);
}

static gboolean put(Image *im, const void *p, gsize len)
{
	if (g_cancellable_set_error_if_cancelled(im->cancel, im->error))
		return FALSE;
	if (len && fwrite(p, 1, len, im->f) != len) {
		g_set_error(im->error, OPK_ERROR, OPK_ERROR_PACK, "Cannot write the package: %s", g_strerror(errno));
		return FALSE;
	}
	im->pos += len;
	return TRUE;
}

/* Writes a data block; *word gets its size as stored in the image. */
static gboolean put_block(Image *im, const guint8 *p, gsize len, guint32 *word)
{
	gsize n = pack(im, p, len);
	*word = n ? n : len | STORED_DATA;
	return put(im, n ? im->packed : p, n ? n : len);
}

static void meta_init(Meta *m)
{
	m->out = g_byte_array_new();
	m->starts = g_array_new(FALSE, FALSE, sizeof(guint64));
	m->used = 0;
}

static void meta_free(Meta *m)
{
	g_byte_array_unref(m->out);
	g_array_unref(m->starts);
}

static void meta_flush(Image *im, Meta *m)
{
	guint8 h[2];
	if (!m->used)
		return;
	guint64 at = m->out->len;
	gsize n = pack(im, m->buf, m->used);
	le(h, n ? n : m->used | STORED_META, 2);
	g_array_append_val(m->starts, at);
	g_byte_array_append(m->out, h, 2);
	g_byte_array_append(m->out, n ? im->packed : m->buf, n ? n : m->used);
	m->used = 0;
}

static void meta_add(Image *im, Meta *m, const void *data, gsize len)
{
	const guint8 *p = data;
	while (len) {
		gsize n = MIN(len, META - m->used);
		memcpy(m->buf + m->used, p, n);
		m->used += n;
		p += n;
		len -= n;
		if (m->used == META)
			meta_flush(im, m);
	}
}

static void meta_int(Image *im, Meta *m, guint64 v, int size)
{
	guint8 b[8];
	le(b, v, size);
	meta_add(im, m, b, size);
}

/* Writes a table followed by the list of its blocks; *start is where the list is. */
static gboolean put_table(Image *im, const guint8 *data, gsize len, guint64 *start)
{
	Meta m;
	meta_init(&m);
	meta_add(im, &m, data, len);
	meta_flush(im, &m);
	guint64 base = im->pos;
	gboolean ok = put(im, m.out->data, m.out->len);
	*start = im->pos;
	for (guint i = 0; ok && i < m.starts->len; i++) {
		guint8 b[8];
		le(b, base + g_array_index(m.starts, guint64, i), 8);
		ok = put(im, b, 8);
	}
	meta_free(&m);
	return ok;
}

/* --- inodes --- */

static gboolean flush_fragment(Image *im)
{
	guint8 e[16] = { 0 };
	guint32 word;
	guint64 at = im->pos;
	if (!im->frag_used)
		return TRUE;
	if (!put_block(im, im->frag, im->frag_used, &word))
		return FALSE;
	le(e, at, 8);
	le(e + 8, word, 4);
	g_byte_array_append(im->frag_table, e, 16);
	im->fragments++;
	im->frag_used = 0;
	return TRUE;
}

static void begin_inode(Image *im, NewNode *n, int type)
{
	n->ref = (guint64)im->inode.out->len << 16 | im->inode.used;
	g_array_index(im->exports, guint64, n->number - 1) = GUINT64_TO_LE(n->ref);
	meta_int(im, &im->inode, type, 2);
	meta_int(im, &im->inode, n->mode & 07777, 2);
	meta_int(im, &im->inode, 0, 2); /* everything belongs to root */
	meta_int(im, &im->inode, 0, 2);
	meta_int(im, &im->inode, n->mtime, 4);
	meta_int(im, &im->inode, n->number, 4);
}

static gboolean all_zero(const guint8 *p, gsize len)
{
	return !*p && !memcmp(p, p + 1, len - 1);
}

static gboolean write_file(Image *im, NewNode *n)
{
	Meta *m = &im->inode;
	guint64 start = im->pos, sparse = 0;
	guint32 fragment = NONE, offset = 0;
	g_autoptr(GByteArray) sizes = g_byte_array_new();

	if (n->size && n->size < im->block) {
		/* small files share a block */
		if (im->frag_used + n->size > im->block && !flush_fragment(im))
			return FALSE;
		if (!n->read(n, im->frag + im->frag_used, n->size, 0, im->error))
			return FALSE;
		fragment = im->fragments;
		offset = im->frag_used;
		im->frag_used += n->size;
		start = 0;
	} else {
		for (guint64 at = 0; at < n->size; at += im->block) {
			gsize len = MIN(im->block, n->size - at);
			guint8 w[4];
			guint32 word = 0; /* a block of zeros takes no space */
			if (!n->read(n, im->raw, len, at, im->error))
				return FALSE;
			if (all_zero(im->raw, len))
				sparse += len;
			else if (!put_block(im, im->raw, len, &word))
				return FALSE;
			le(w, word, 4);
			g_byte_array_append(sizes, w, 4);
		}
	}
	if (start <= G_MAXUINT32 && n->size <= G_MAXUINT32) {
		begin_inode(im, n, SQUASHFS_REG_TYPE);
		meta_int(im, m, start, 4);
		meta_int(im, m, fragment, 4);
		meta_int(im, m, offset, 4);
		meta_int(im, m, n->size, 4);
	} else {
		begin_inode(im, n, SQUASHFS_LREG_TYPE);
		meta_int(im, m, start, 8);
		meta_int(im, m, n->size, 8);
		meta_int(im, m, sparse == n->size && sparse ? sparse - 1 : sparse, 8);
		meta_int(im, m, 1, 4);
		meta_int(im, m, fragment, 4);
		meta_int(im, m, offset, 4);
		meta_int(im, m, NONE, 4);
	}
	meta_add(im, m, sizes->data, sizes->len);
	return TRUE;
}

static int by_name(gconstpointer a, gconstpointer b)
{
	return strcmp((*(NewNode *const *)a)->name, (*(NewNode *const *)b)->name);
}

/* Appends the listing of a folder; returns its length. */
static guint64 write_listing(Image *im, NewNode *dir)
{
	Meta *m = &im->dir;
	guint64 total = 0;
	guint count = dir->children->len;
	for (guint i = 0; i < count;) {
		/* entries under one header share an inode block and have close numbers */
		NewNode *first = dir->children->pdata[i];
		guint end = i;
		while (end < count && end - i < 256) {
			NewNode *c = dir->children->pdata[end];
			gint64 d = (gint64)c->number - first->number;
			if (c->ref >> 16 != first->ref >> 16 || d > G_MAXINT16 || d < G_MININT16)
				break;
			end++;
		}
		meta_int(im, m, end - i - 1, 4);
		meta_int(im, m, first->ref >> 16, 4);
		meta_int(im, m, first->number, 4);
		total += 12;
		for (; i < end; i++) {
			NewNode *c = dir->children->pdata[i];
			gsize len = strlen(c->name);
			meta_int(im, m, c->ref & 0xffff, 2);
			meta_int(im, m, (guint16)(c->number - first->number), 2);
			meta_int(im, m, c->children ? SQUASHFS_DIR_TYPE :
				c->target ? SQUASHFS_SYMLINK_TYPE : SQUASHFS_REG_TYPE, 2);
			meta_int(im, m, len - 1, 2);
			meta_add(im, m, c->name, len);
			total += 8 + len;
		}
	}
	return total;
}

static gboolean write_node(Image *im, NewNode *n, guint32 parent)
{
	Meta *m = &im->inode;
	if (n->target) {
		gsize len = strlen(n->target);
		begin_inode(im, n, SQUASHFS_SYMLINK_TYPE);
		meta_int(im, m, 1, 4);
		meta_int(im, m, len, 4);
		meta_add(im, m, n->target, len);
		return TRUE;
	}
	if (!n->children)
		return write_file(im, n);

	guint links = 2;
	for (guint i = 0; i < n->children->len; i++) {
		NewNode *c = n->children->pdata[i];
		if (!write_node(im, c, n->number))
			return FALSE;
		links += c->children != NULL;
	}
	guint64 block = im->dir.out->len;
	guint offset = im->dir.used;
	guint64 size = write_listing(im, n) + 3; /* 3 for "." and "..", by convention */
	if (size > G_MAXUINT32) {
		g_set_error_literal(im->error, OPK_ERROR, OPK_ERROR_PACK, "Too many files in one folder");
		return FALSE;
	}
	if (size <= G_MAXUINT16) {
		begin_inode(im, n, SQUASHFS_DIR_TYPE);
		meta_int(im, m, block, 4);
		meta_int(im, m, links, 4);
		meta_int(im, m, size, 2);
		meta_int(im, m, offset, 2);
		meta_int(im, m, parent, 4);
	} else {
		begin_inode(im, n, SQUASHFS_LDIR_TYPE);
		meta_int(im, m, links, 4);
		meta_int(im, m, size, 4);
		meta_int(im, m, block, 4);
		meta_int(im, m, parent, 4);
		meta_int(im, m, 0, 2);
		meta_int(im, m, offset, 2);
		meta_int(im, m, NONE, 4);
	}
	return TRUE;
}

static gboolean prepare(Image *im, NewNode *n)
{
	gsize len = strlen(n->name);
	n->number = ++im->inodes;
	if (len > SQUASHFS_NAME_LEN || (n->target && (!*n->target || strlen(n->target) > 65535))) {
		g_set_error(im->error, OPK_ERROR, OPK_ERROR_PACK, "The name or link %s is too long or empty", n->name);
		return FALSE;
	}
	if (n->children)
		g_ptr_array_sort(n->children, by_name);
	for (guint i = 0; n->children && i < n->children->len; i++) {
		NewNode *c = n->children->pdata[i];
		if (i && !strcmp(c->name, ((NewNode *)n->children->pdata[i - 1])->name)) {
			g_set_error(im->error, OPK_ERROR, OPK_ERROR_PACK, "There are two files named %s", c->name);
			return FALSE;
		}
		if (!prepare(im, c))
			return FALSE;
	}
	return TRUE;
}

gboolean image_write(NewNode *root, FILE *out, const char *comp, guint block,
	GCancellable *cancel, GError **error)
{
	Image im = { .f = out, .comp = comp_id(comp), .block = block ? block : 131072,
		.cancel = cancel, .error = error };
	guint8 sb[96] = { 0 };
	guint log = 0;
	guint64 fragments, exports, ids;
	gboolean ok = FALSE;

	while (1u << log < im.block)
		log++;
	if (!im.comp || im.block != 1u << log || log < 12 || log > 20) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_ARG, "Cannot write packages with %s compression and %u byte blocks",
			comp, im.block);
		return FALSE;
	}
	im.packed_size = MAX(im.block, META) * 2 + 1024;
	im.raw = g_malloc(im.block);
	im.frag = g_malloc(im.block);
	im.packed = g_malloc(im.packed_size);
#ifdef HAVE_LZO_LZO1X_H
	if (im.comp == LZO_COMPRESSION) {
		lzo_init();
		im.work = g_malloc0(LZO1X_999_MEM_COMPRESS);
	}
#endif
	im.frag_table = g_byte_array_new();
	im.exports = g_array_new(FALSE, TRUE, sizeof(guint64));
	meta_init(&im.inode);
	meta_init(&im.dir);

	if (!put(&im, sb, sizeof sb) || !prepare(&im, root))
		goto end;
	g_array_set_size(im.exports, im.inodes);
	if (im.comp == LZ4_COMPRESSION) {
		static const guint8 options[] = { 8, 0x80, 1, 0, 0, 0, 0, 0, 0, 0 };
		if (!put(&im, options, sizeof options))
			goto end;
	}
	if (!write_node(&im, root, im.inodes + 1) || !flush_fragment(&im))
		goto end;
	meta_flush(&im, &im.inode);
	meta_flush(&im, &im.dir);
	guint64 inodes = im.pos;
	if (!put(&im, im.inode.out->data, im.inode.out->len))
		goto end;
	guint64 dirs = im.pos;
	guint8 id[4] = { 0 };
	if (!put(&im, im.dir.out->data, im.dir.out->len) ||
	    !put_table(&im, im.frag_table->data, im.frag_table->len, &fragments) ||
	    !put_table(&im, (guint8 *)im.exports->data, im.exports->len * 8, &exports) ||
	    !put_table(&im, id, sizeof id, &ids))
		goto end;

	le(sb, SQUASHFS_MAGIC, 4);
	le(sb + 4, im.inodes, 4);
	le(sb + 8, time(NULL), 4);
	le(sb + 12, im.block, 4);
	le(sb + 16, im.fragments, 4);
	le(sb + 20, im.comp, 2);
	le(sb + 22, log, 2);
	le(sb + 24, FLAG_EXPORT | FLAG_NO_XATTRS | (im.fragments ? 0 : FLAG_NO_FRAGMENTS) |
		(im.comp == LZ4_COMPRESSION ? FLAG_COMP_OPTIONS : 0), 2);
	le(sb + 26, 1, 2);
	le(sb + 28, 4, 2);
	le(sb + 32, root->ref, 8);
	le(sb + 40, im.pos, 8);
	le(sb + 48, ids, 8);
	memset(sb + 56, 0xff, 8);
	le(sb + 64, inodes, 8);
	le(sb + 72, dirs, 8);
	le(sb + 80, fragments, 8);
	le(sb + 88, exports, 8);

	/* devices are read in whole blocks */
	static const guint8 zeros[4096];
	if (!put(&im, zeros, -im.pos & 4095))
		goto end;
	if (fseek(out, 0, SEEK_SET) || !put(&im, sb, sizeof sb))
		goto end;
	if (fflush(out)) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_PACK, "Cannot write the package: %s", g_strerror(errno));
		goto end;
	}
	ok = TRUE;
end:
	meta_free(&im.inode);
	meta_free(&im.dir);
	g_array_unref(im.exports);
	g_byte_array_unref(im.frag_table);
	g_free(im.raw);
	g_free(im.frag);
	g_free(im.packed);
	g_free(im.work);
	return ok;
}
