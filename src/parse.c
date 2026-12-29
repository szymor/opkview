#include "parse.h"

#include "elf_defs.h"
#include <string.h>

static void add_char(GString *s, guint32 c)
{
	if (!c)
		c = ' '; /* NUL would cut the text */
	if (c > 0x10ffff || (c >= 0xd800 && c < 0xe000))
		c = 0xfffd;
	if (c < 0x80) {
		g_string_append_c(s, c);
	} else if (c < 0x800) {
		g_string_append_c(s, 0xc0 | c >> 6);
		g_string_append_c(s, 0x80 | (c & 0x3f));
	} else {
		if (c < 0x10000) {
			g_string_append_c(s, 0xe0 | c >> 12);
		} else {
			g_string_append_c(s, 0xf0 | c >> 18);
			g_string_append_c(s, 0x80 | (c >> 12 & 0x3f));
		}
		g_string_append_c(s, 0x80 | (c >> 6 & 0x3f));
		g_string_append_c(s, 0x80 | (c & 0x3f));
	}
}

/* Text in 16 or 32-bit units with a byte order mark. */
static void add_wide(GString *s, const guint8 *p, gsize len, int size, gboolean be)
{
	guint32 high = 0;
	for (gsize i = 0; i + size <= len; i += size) {
		guint32 c = 0;
		for (int k = 0; k < size; k++)
			c |= (guint32)p[i + (be ? size - 1 - k : k)] << (8 * k);
		if (size == 2 && c >= 0xd800 && c < 0xdc00) {
			high = c;
			continue;
		}
		if (high && c >= 0xdc00 && c < 0xe000)
			c = 0x10000 + ((high - 0xd800) << 10) + (c - 0xdc00);
		high = 0;
		if (i || c != 0xfeff)
			add_char(s, c);
	}
}

char *text_to_utf8(const void *data, gsize len)
{
	/* Windows-1252 differs from Latin-1 only here; 0 marks unused codes */
	static const guint16 cp1252[32] = {
		0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017d, 0,
		0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0, 0x017e, 0x0178,
	};
	const guint8 *p = data;
	GString *s = g_string_new(NULL);
	if (len >= 4 && !memcmp(p, "\xff\xfe\0\0", 4)) {
		add_wide(s, p, len, 4, FALSE);
	} else if (len >= 4 && !memcmp(p, "\0\0\xfe\xff", 4)) {
		add_wide(s, p, len, 4, TRUE);
	} else if (len >= 2 && !memcmp(p, "\xff\xfe", 2)) {
		add_wide(s, p, len, 2, FALSE);
	} else if (len >= 2 && !memcmp(p, "\xfe\xff", 2)) {
		add_wide(s, p, len, 2, TRUE);
	} else {
		if (len >= 3 && !memcmp(p, "\xef\xbb\xbf", 3)) {
			p += 3;
			len -= 3;
		}
		for (gsize i = 0; i < len; i++)
			g_string_append_c(s, p[i] ? p[i] : ' ');
		if (!g_utf8_validate(s->str, s->len, NULL)) {
			g_string_truncate(s, 0);
			for (gsize i = 0; i < len; i++)
				add_char(s, p[i] >= 0x80 && p[i] < 0xa0 && cp1252[p[i] - 0x80] ? cp1252[p[i] - 0x80] : p[i]);
		}
	}

	/* CRs show up as boxes */
	char *w = s->str;
	for (char *r = s->str; *r; r++) {
		if (*r != '\r')
			*w++ = *r;
		else if (r[1] != '\n')
			*w++ = '\n';
	}
	*w = 0;
	return g_string_free(s, FALSE);
}

char *size_text(guint64 size)
{
	return g_format_size(size);
}

/* --- .desktop --- */

static gboolean is_group(const char *line, const char *group, gboolean *in)
{
	gsize n = strlen(group);
	while (*line == ' ' || *line == '\t')
		line++;
	if (*line != '[')
		return FALSE;
	*in = !strncmp(line + 1, group, n) && line[1 + n] == ']';
	return TRUE;
}

/* Start of the value when the line sets key, or NULL. */
static const char *line_value(const char *line, const char *key)
{
	gsize n = strlen(key);
	while (*line == ' ' || *line == '\t')
		line++;
	if (strncmp(line, key, n))
		return NULL;
	line += n;
	while (*line == ' ' || *line == '\t')
		line++;
	return *line == '=' ? line + 1 : NULL;
}

char *ini_get(const char *text, const char *group, const char *key)
{
	g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
	gboolean in = FALSE;
	char *found = NULL;
	for (char **l = lines; *l; l++) {
		const char *v;
		if (is_group(*l, group, &in) || !in || !(v = line_value(*l, key)))
			continue;
		g_free(found);
		found = g_strstrip(g_strdup(v));
	}
	return found;
}

char *desktop_get(const char *text, const char *key)
{
	return ini_get(text, "Desktop Entry", key);
}

char *desktop_set(const char *text, const char *key, const char *value)
{
	g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
	GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
	gboolean in = FALSE, seen = FALSE, done = !value || !*value;
	char *add = done ? NULL : g_strconcat(key, "=", value, NULL);
	guint insert = 0; /* after the last non-empty line of the group */

	for (char **l = lines; *l; l++) {
		if (is_group(*l, "Desktop Entry", &in)) {
			seen |= in;
		} else if (in && line_value(*l, key)) {
			if (!done) {
				g_ptr_array_add(out, g_strdup(add));
				insert = out->len;
				done = TRUE;
			}
			continue; /* also drops duplicates */
		}
		g_ptr_array_add(out, g_strdup(*l));
		if (in && **l)
			insert = out->len;
	}
	if (!done) {
		if (!seen) {
			g_ptr_array_insert(out, 0, g_strdup("[Desktop Entry]"));
			insert = 1;
		}
		g_ptr_array_insert(out, insert, g_strdup(add));
		if (insert + 1 == out->len)
			g_ptr_array_add(out, g_strdup(""));
	}
	g_free(add);
	g_ptr_array_add(out, NULL);
	char *s = g_strjoinv("\n", (char **)out->pdata);
	g_ptr_array_unref(out);
	return s;
}

gboolean ini_has_group(const char *text, const char *group)
{
	g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
	gboolean in = FALSE;
	for (char **l = lines; *l; l++)
		if (is_group(*l, group, &in) && in)
			return TRUE;
	return FALSE;
}

char *first_word(const char *s)
{
	GString *w = g_string_new(NULL);
	char quote = 0;
	while (*s == ' ' || *s == '\t')
		s++;
	for (; *s && (quote || (*s != ' ' && *s != '\t')); s++) {
		if (*s == '\\' && s[1] && quote != '\'')
			g_string_append_c(w, *++s);
		else if (quote ? *s == quote : *s == '"' || *s == '\'')
			quote = quote ? 0 : *s;
		else
			g_string_append_c(w, *s);
	}
	return g_string_free(w, FALSE);
}

gboolean desktop_is_name(const char *filename)
{
	return g_str_has_suffix(filename, ".desktop");
}

char *desktop_platform(const char *filename)
{
	g_autofree char *base = g_strndup(filename, strlen(filename) - strlen(".desktop"));
	const char *dot = strrchr(base, '.');
	return dot && dot[1] ? g_strdup(dot + 1) : NULL;
}

/* --- ELF --- */


static guint64 num(const guint8 *p, int size, gboolean be)
{
	guint64 v = 0;
	for (int i = 0; i < size; i++)
		v |= (guint64)p[be ? size - 1 - i : i] << (8 * i);
	return v;
}

typedef struct { guint64 vaddr, offset, size; } Seg;

static gboolean to_offset(GArray *segs, guint64 addr, guint64 *off)
{
	for (guint i = 0; i < segs->len; i++) {
		Seg *s = &g_array_index(segs, Seg, i);
		if (addr >= s->vaddr && addr - s->vaddr < s->size) {
			*off = s->offset + (addr - s->vaddr);
			return TRUE;
		}
	}
	return FALSE;
}

static char *read_string(ReadFn read, void *ctx, guint64 off)
{
	char buf[256];
	gssize n = read(ctx, buf, sizeof buf - 1, off);
	if (n <= 0)
		return NULL;
	buf[n] = 0;
	return *buf ? g_utf8_make_valid(buf, -1) : NULL;
}

static void mips_details(ElfInfo *e, ReadFn read, void *ctx, guint64 abiflags)
{
	static const struct { gint8 isa, rev; } arch[] = {
		{ 1, 0 }, { 2, 0 }, { 3, 0 }, { 4, 0 }, { 5, 0 },
		{ 32, 1 }, { 64, 1 }, { 32, 2 }, { 64, 2 }, { 32, 6 }, { 64, 6 },
	};
	guint a = e->flags >> 28;
	if (a < G_N_ELEMENTS(arch)) {
		e->isa = arch[a].isa;
		e->isa_rev = arch[a].rev;
	}
	guint8 f[24];
	if (abiflags && read(ctx, f, sizeof f, abiflags) == sizeof f) {
		/* 0: any, 1: double, 2: single, 3: soft, 4 and up: 64-bit FPU variants */
		e->fp = f[7] == 0 ? FLOAT_UNKNOWN : f[7] == 3 ? FLOAT_SOFT : FLOAT_HARD;
	}
}

ElfInfo *elf_parse(ReadFn read, void *ctx)
{
	guint8 h[64];
	gssize got = read(ctx, h, sizeof h, 0);
	if (got < 52 || memcmp(h, "\x7f" "ELF", 4) || (h[4] != 1 && h[4] != 2) ||
	    (h[5] != 1 && h[5] != 2))
		return NULL;
	gboolean w = h[4] == 2, be = h[5] == 2;
	if (w && got < 64)
		return NULL;

	ElfInfo *e = g_new0(ElfInfo, 1);
	e->bits = w ? 64 : 32;
	e->big_endian = be;
	e->type = num(h + 16, 2, be);
	e->machine = num(h + 18, 2, be);
	e->flags = num(h + (w ? 48 : 36), 4, be);
	e->needed = g_ptr_array_new_with_free_func(g_free);

	guint64 phoff = num(h + (w ? 32 : 28), w ? 8 : 4, be);
	guint phsize = num(h + (w ? 54 : 42), 2, be), phnum = num(h + (w ? 56 : 44), 2, be);
	guint64 dyn = 0, dynsize = 0, abiflags = 0;
	g_autoptr(GArray) segs = g_array_new(FALSE, FALSE, sizeof(Seg));

	/* Program headers, not sections: sections may be stripped. */
	for (guint i = 0; phsize >= (w ? 56u : 32u) && i < phnum; i++) {
		guint8 p[56];
		if (read(ctx, p, w ? 56 : 32, phoff + (guint64)i * phsize) != (w ? 56 : 32))
			break;
		guint32 type = num(p, 4, be);
		Seg s = {
			.offset = num(p + (w ? 8 : 4), w ? 8 : 4, be),
			.vaddr = num(p + (w ? 16 : 8), w ? 8 : 4, be),
			.size = num(p + (w ? 32 : 16), w ? 8 : 4, be),
		};
		if (type == PT_LOAD) {
			g_array_append_val(segs, s);
		} else if (type == PT_DYNAMIC) {
			dyn = s.offset;
			dynsize = s.size;
			e->dynamic = TRUE;
		} else if (type == PT_INTERP && !e->interp) {
			e->interp = read_string(read, ctx, s.offset);
		} else if (type == PT_MIPS_ABIFLAGS && e->machine == EM_MIPS) {
			abiflags = s.offset;
		}
	}

	if (e->dynamic) {
		int word = w ? 8 : 4;
		guint64 strtab = 0, off;
		g_autoptr(GArray) names = g_array_new(FALSE, FALSE, sizeof(guint64));
		for (guint i = 0; i < 4096 && (i + 1) * 2 * word <= dynsize; i++) {
			guint8 d[16];
			if (read(ctx, d, 2 * word, dyn + (guint64)i * 2 * word) != 2 * word)
				break;
			guint64 tag = num(d, word, be), val = num(d + word, word, be);
			if (tag == DT_NULL)
				break;
			if (tag == DT_NEEDED)
				g_array_append_val(names, val);
			else if (tag == DT_STRTAB)
				strtab = val;
		}
		if (to_offset(segs, strtab, &off)) {
			for (guint i = 0; i < names->len; i++) {
				char *s = read_string(read, ctx, off + g_array_index(names, guint64, i));
				if (s && g_ptr_array_find_with_equal_func(e->needed, s, g_str_equal, NULL))
					g_free(s);
				else if (s)
					g_ptr_array_add(e->needed, s);
			}
		}
	}

	if (e->machine == EM_MIPS) {
		mips_details(e, read, ctx, abiflags);
	} else if (e->machine == EM_ARM) {
		if (e->flags & 0x400)
			e->fp = FLOAT_HARD;
		else if (e->flags & 0x200)
			e->fp = FLOAT_SOFT;
	}

	if (e->interp) {
		e->libc = strstr(e->interp, "uClibc") ? LIBC_UCLIBC :
			strstr(e->interp, "ld-musl") ? LIBC_MUSL :
			strstr(e->interp, "ld-linux") || strstr(e->interp, "/ld.so.1") ? LIBC_GLIBC :
			LIBC_OTHER;
	}
	return e;
}

void elf_free(ElfInfo *e)
{
	if (!e)
		return;
	g_free(e->interp);
	g_ptr_array_unref(e->needed);
	g_free(e);
}

char *elf_machine_name(guint16 machine)
{
	switch (machine) {
	case EM_MIPS: return g_strdup("MIPS");
	case EM_ARM: return g_strdup("ARM");
	case EM_AARCH64: return g_strdup("ARM64");
	case EM_386: return g_strdup("x86");
	case EM_X86_64: return g_strdup("x86-64");
	case EM_PPC: return g_strdup("PowerPC");
	case EM_RISCV: return g_strdup("RISC-V");
	default: return g_strdup_printf("machine %u", machine);
	}
}

const char *float_name(FloatAbi fp)
{
	return fp == FLOAT_SOFT ? "soft" : fp == FLOAT_HARD ? "hard" : "unknown";
}

const char *libc_name(Libc libc)
{
	static const char *const names[] = { "none", "uClibc", "musl", "glibc", "unknown" };
	return names[libc];
}

char *elf_describe(const ElfInfo *e)
{
	g_autofree char *m = elf_machine_name(e->machine);
	GString *s = g_string_new(NULL);
	g_string_append_printf(s, "ELF %u-bit %s-endian %s, %s", e->bits,
		e->big_endian ? "big" : "little",
		e->type == ET_EXEC ? "executable" :
		e->type == ET_DYN ? (e->interp ? "executable (PIE)" : "shared library") : "object", m);
	if (e->machine == EM_MIPS && e->isa >= 32)
		g_string_append_printf(s, "%d release %d", e->isa, e->isa_rev);
	else if (e->machine == EM_MIPS && e->isa)
		g_string_append_printf(s, " %d", e->isa);
	if (e->fp != FLOAT_UNKNOWN)
		g_string_append_printf(s, ", %s-float", float_name(e->fp));
	if (e->libc != LIBC_NONE)
		g_string_append_printf(s, ", %s libc", libc_name(e->libc));
	return g_string_free(s, FALSE);
}

/* --- file types --- */

FileKind file_kind(const guint8 *p, gsize len, const char **desc)
{
	static const struct { const char *magic; guint8 off, len; FileKind kind; const char *desc; } t[] = {
		{ "\x7f" "ELF", 0, 4, KIND_ELF, "ELF binary" },
		{ "\x89PNG\r\n\x1a\n", 0, 8, KIND_IMAGE, "PNG image" },
		{ "\xff\xd8\xff", 0, 3, KIND_IMAGE, "JPEG image" },
		{ "GIF8", 0, 4, KIND_IMAGE, "GIF image" },
		{ "WEBP", 8, 4, KIND_IMAGE, "WebP image" },
		{ "WAVE", 8, 4, KIND_OTHER, "WAV audio" },
		{ "OggS", 0, 4, KIND_OTHER, "Ogg media" },
		{ "ID3", 0, 3, KIND_OTHER, "MP3 audio" },
		{ "fLaC", 0, 4, KIND_OTHER, "FLAC audio" },
		{ "MThd", 0, 4, KIND_OTHER, "MIDI music" },
		{ "PK\3\4", 0, 4, KIND_OTHER, "ZIP archive" },
		{ "\x1f\x8b", 0, 2, KIND_OTHER, "gzip archive" },
		{ "7z\xbc\xaf\x27\x1c", 0, 6, KIND_OTHER, "7z archive" },
		{ "hsqs", 0, 4, KIND_OTHER, "squashfs image" },
		{ "IWAD", 0, 4, KIND_OTHER, "Doom IWAD" },
		{ "PWAD", 0, 4, KIND_OTHER, "Doom PWAD" },
		{ "PACK", 0, 4, KIND_OTHER, "Quake PAK" },
		{ "SQLite format 3", 0, 15, KIND_OTHER, "SQLite database" },
		{ "\0\1\0\0\0", 0, 5, KIND_OTHER, "TrueType font" },
		{ "OTTO", 0, 4, KIND_OTHER, "OpenType font" },
	};
	const char *dummy;
	if (!desc)
		desc = &dummy;
	for (gsize i = 0; i < G_N_ELEMENTS(t); i++) {
		if (len >= (gsize)t[i].off + t[i].len && !memcmp(p + t[i].off, t[i].magic, t[i].len)) {
			*desc = t[i].desc;
			return t[i].kind;
		}
	}
	/* "BM" alone is too short a mark: the reserved bytes must be zero too */
	if (len >= 10 && !memcmp(p, "BM", 2) && !memcmp(p + 6, "\0\0\0\0", 4)) {
		*desc = "BMP image";
		return KIND_IMAGE;
	}
	if (len >= 2 && p[0] == '#' && p[1] == '!') {
		*desc = "script";
		return KIND_SCRIPT;
	}
	if (len >= 2 && ((p[0] == 0xff && p[1] == 0xfe) || (p[0] == 0xfe && p[1] == 0xff))) {
		*desc = "text";
		return KIND_TEXT;
	}
	for (gsize i = 0; i < len; i++) {
		if ((p[i] < 32 && !strchr("\t\n\r\f\x1b\x1a", p[i])) || !p[i]) {
			*desc = "binary data";
			return KIND_OTHER;
		}
	}
	*desc = len ? "text" : "empty file";
	return KIND_TEXT;
}
