/* Parsers that work on plain memory: text, .desktop files, ELF, file types. */
#pragma once
#include "base.h"

/* Converts text of unknown encoding to valid UTF-8 and removes CRs. */
char *text_to_utf8(const void *data, gsize len);
/* Such as "1.5 MB". */
char *size_text(guint64 size);

/* --- .desktop and .ini --- */

/* Value of key in [group]; the last one wins. NULL when absent. */
char *ini_get(const char *text, const char *group, const char *key);
gboolean ini_has_group(const char *text, const char *group);
/* First word of a command line, with quotes and backslashes handled. */
char *first_word(const char *command);

/* The same for [Desktop Entry]. */
char *desktop_get(const char *text, const char *key);
/* Returns new text with key changed, added, or removed (value NULL or "").
 * All other lines stay as they are. */
char *desktop_set(const char *text, const char *key, const char *value);
/* Platform from "name.platform.desktop", or NULL. */
char *desktop_platform(const char *filename);
gboolean desktop_is_name(const char *filename);

/* --- ELF --- */

typedef enum { FLOAT_UNKNOWN, FLOAT_SOFT, FLOAT_HARD } FloatAbi;
typedef enum { LIBC_NONE, LIBC_UCLIBC, LIBC_MUSL, LIBC_GLIBC, LIBC_OTHER } Libc;

typedef struct {
	guint8 bits;          /* 32 or 64 */
	gboolean big_endian;
	guint16 type, machine;
	guint32 flags;
	int isa;              /* MIPS: 1 to 5, 32, 64; ARM: architecture version; else 0 */
	int isa_rev;          /* MIPS32/64 release */
	FloatAbi fp;
	gboolean dynamic;     /* has a dynamic section */
	char *interp;
	Libc libc;
	GPtrArray *needed;    /* library names */
} ElfInfo;

typedef gssize (*ReadFn)(void *ctx, void *buf, gsize len, guint64 offset);

/* NULL if this is not a readable ELF file. */
ElfInfo *elf_parse(ReadFn read, void *ctx);
void elf_free(ElfInfo *e);
char *elf_describe(const ElfInfo *e);
char *elf_machine_name(guint16 machine);
const char *float_name(FloatAbi fp);
const char *libc_name(Libc libc);

/* --- file types --- */

typedef enum { KIND_OTHER, KIND_ELF, KIND_SCRIPT, KIND_TEXT, KIND_IMAGE } FileKind;

/* Looks at the first bytes of a file. *desc gets a short static description. */
FileKind file_kind(const guint8 *p, gsize len, const char **desc);
