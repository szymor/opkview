#include "info.h"

#include "elf_defs.h"
#include <stdlib.h>
#include <string.h>

/* Processor, float ABI, libc and libraries follow the firmware sources:
 *   https://github.com/OpenDingux/buildroot  configs/od_{gcw0,lepus,rs90}_defconfig
 *   https://github.com/retrofw/buildroot     retrofw/configs/RetroFW_defconfig
 * The library lists err on the side of too many, so a warning means something. */

#define LIBS_BASE "libc;libm;libpthread;libdl;librt;libutil;libcrypt;libresolv;libgcc_s;" \
	"libstdc++;libatomic;ld-uClibc;ld;libz;libbz2;libpng;libpng12;libpng14;libpng16;libjpeg;" \
	"libfreetype;libasound;libogg;libvorbis;libvorbisfile;libvorbisidec;libmad;libmodplug;" \
	"libmikmod;libzip;libncurses;libncursesw;libSDL-1.2;libSDL_image-1.2;libSDL_mixer-1.2;" \
	"libSDL_ttf-2.0;libSDL_gfx;libSDL_net-1.2;libSDL_sound-1.0;libini;libopk"
#define LIBS_OD LIBS_BASE ";libdrm;libopus;libxdgmime"
#define LIBS_GCW0 LIBS_OD ";libSDL2-2.0;libSDL2_gfx-1.0;libSDL2_image-2.0;libSDL2_mixer-2.0;" \
	"libSDL2_net-2.0;libSDL2_ttf-2.0;libEGL;libGLESv1_CM;libGLESv2;libGL;libgbm;libFLAC;" \
	"libsndfile;libspeex;libopusfile;libmpg123;libfluidsynth;libphysfs;libshake;libid3tag;" \
	"libtag;libluajit-5.1;libfontconfig;libexpat;libboost_date_time;libboost_filesystem;" \
	"libboost_program_options;libboost_regex;libboost_system;libboost_thread;libts;libevdev;" \
	"libconfuse;libsparrow3d;libsparrowNet;libsparrowSound"
#define LIBS_RETROFW LIBS_BASE ";libid3tag;libsndfile;libao;libsha1;libconfig;libconfig++;" \
	"libphysfs;libsigc-2.0;libpopt;libtiff;libwebp;liblz4;libmpg123;libicuuc;libicudata;libicui18n"

static const struct {
	const char *id, *name, *platforms;
	int rev;
	FloatAbi fp;
	Libc libc;
	const char *libs;
} builtin[] = {
	{ "gcw0", "GCW Zero and compatible (OpenDingux)", "gcw0", 2, FLOAT_HARD, LIBC_UCLIBC, LIBS_GCW0 },
	{ "retrofw", "RetroFW handhelds (RS-97 and similar)", "retrofw", 1, FLOAT_HARD, LIBC_UCLIBC, LIBS_RETROFW },
	{ "lepus", "Dingoo A320 family (OpenDingux Beta, lepus)", "lepus", 1, FLOAT_HARD, LIBC_MUSL, LIBS_OD },
	{ "rs90", "RS-90 (OpenDingux Beta)", "rs90", 1, FLOAT_SOFT, LIBC_MUSL, LIBS_OD },
};

void device_free(Device *d)
{
	if (!d)
		return;
	g_free(d->id);
	g_free(d->name);
	g_free(d->arch);
	g_strfreev(d->platforms);
	g_strfreev(d->libs);
	g_free(d);
}

/* "/usr/lib/libSDL-1.2.so.0" becomes "libSDL-1.2" */
static char *lib_stem(const char *name)
{
	char *base = g_path_get_basename(name);
	char *so = strstr(base, ".so");
	if (so)
		*so = 0;
	return base;
}

static void collect_libs(const char *dir, GPtrArray *out, int depth)
{
	const char *name;
	GDir *d = depth < 8 ? g_dir_open(dir, 0, NULL) : NULL;
	while (d && (name = g_dir_read_name(d))) {
		g_autofree char *path = g_build_filename(dir, name, NULL);
		if (strstr(name, ".so"))
			g_ptr_array_add(out, lib_stem(name));
		else if (g_file_test(path, G_FILE_TEST_IS_DIR) && !g_file_test(path, G_FILE_TEST_IS_SYMLINK))
			collect_libs(path, out, depth + 1);
	}
	if (d)
		g_dir_close(d);
}

static int one_of(const char *value, const char *const *names, int fallback)
{
	for (int i = 0; value && names[i]; i++)
		if (!g_ascii_strcasecmp(value, names[i]))
			return i;
	return fallback;
}

static int ini_int(const char *text, const char *key, int fallback)
{
	g_autofree char *v = ini_get(text, "Device", key);
	return v && *v ? atoi(v) : fallback;
}

/* Items separated by semicolons, or NULL. */
static char **ini_list(const char *text, const char *key)
{
	g_autofree char *v = ini_get(text, "Device", key);
	if (!v || !*v)
		return NULL;
	g_auto(GStrv) parts = g_strsplit(v, ";", -1);
	GPtrArray *out = g_ptr_array_new();
	for (char **p = parts; *p; p++)
		if (*g_strstrip(*p))
			g_ptr_array_add(out, g_strdup(*p));
	g_ptr_array_add(out, NULL);
	return (char **)g_ptr_array_free(out, FALSE);
}

Device *device_from_file(const char *path, GError **error)
{
	static const char *const floats[] = { "any", "soft", "hard", NULL };
	static const char *const libcs[] = { "any", "uclibc", "musl", "glibc", NULL };
	char *raw;
	gsize len;
	if (!g_file_get_contents(path, &raw, &len, error))
		return NULL;
	g_autofree char *text = text_to_utf8(raw, len);
	g_free(raw);
	if (!ini_has_group(text, "Device")) {
		g_set_error(error, OPK_ERROR, OPK_ERROR_ARG, "%s: the [Device] group is missing", path);
		return NULL;
	}
	Device *d = g_new0(Device, 1);
	d->id = g_path_get_basename(path);
	if (g_str_has_suffix(d->id, ".ini"))
		d->id[strlen(d->id) - 4] = 0;
	d->name = ini_get(text, "Device", "Name");
	if (!d->name)
		d->name = g_strdup(d->id);
	d->platforms = ini_list(text, "Platforms");
	if (!d->platforms)
		d->platforms = g_strsplit(d->id, ";", -1);
	d->arch = ini_get(text, "Device", "Arch");
	if (!d->arch)
		d->arch = g_strdup("mips");
	d->bits = ini_int(text, "Bits", 32);
	d->isa = ini_int(text, "ISA", 0);
	d->isa_rev = ini_int(text, "Release", 0);
	g_autofree char *be = ini_get(text, "Device", "BigEndian");
	d->big_endian = be && !g_ascii_strcasecmp(be, "true");
	g_autofree char *fp = ini_get(text, "Device", "Float");
	g_autofree char *libc = ini_get(text, "Device", "Libc");
	d->fp = one_of(fp, floats, FLOAT_UNKNOWN);
	d->libc = one_of(libc, libcs, LIBC_NONE);

	g_autofree char *root = ini_get(text, "Device", "RootFS");
	g_auto(GStrv) libs = ini_list(text, "Libraries");
	GPtrArray *all = g_ptr_array_new();
	for (char **l = libs; l && *l; l++)
		g_ptr_array_add(all, lib_stem(*l));
	if (root)
		collect_libs(root, all, 0);
	g_ptr_array_add(all, NULL);
	d->libs = (char **)g_ptr_array_free(all, FALSE);
	if (!d->libs[0])
		g_clear_pointer(&d->libs, g_strfreev);
	return d;
}

GPtrArray *devices_load(void)
{
	GPtrArray *all = g_ptr_array_new_with_free_func((GDestroyNotify)device_free);
	for (gsize i = 0; i < G_N_ELEMENTS(builtin); i++) {
		Device *d = g_new0(Device, 1);
		d->id = g_strdup(builtin[i].id);
		d->name = g_strdup(builtin[i].name);
		d->platforms = g_strsplit(builtin[i].platforms, ";", -1);
		d->arch = g_strdup("mips");
		d->bits = 32;
		d->isa = 32;
		d->isa_rev = builtin[i].rev;
		d->fp = builtin[i].fp;
		d->libc = builtin[i].libc;
		d->libs = g_strsplit(builtin[i].libs, ";", -1);
		g_ptr_array_add(all, d);
	}
	g_autofree char *dir = g_build_filename(g_get_user_config_dir(), "opkview", "devices", NULL);
	GDir *gd = g_dir_open(dir, 0, NULL);
	const char *name;
	while (gd && (name = g_dir_read_name(gd))) {
		if (!g_str_has_suffix(name, ".ini"))
			continue;
		g_autofree char *path = g_build_filename(dir, name, NULL);
		g_autoptr(GError) err = NULL;
		Device *d = device_from_file(path, &err);
		if (!d) {
			g_printerr("opkview: %s\n", err->message);
			continue;
		}
		Device *old = device_find(all, d->id);
		if (old)
			g_ptr_array_remove(all, old);
		g_ptr_array_add(all, d);
	}
	if (gd)
		g_dir_close(gd);
	return all;
}

Device *device_find(GPtrArray *devices, const char *id)
{
	for (guint i = 0; i < devices->len; i++) {
		Device *d = devices->pdata[i];
		if (!g_ascii_strcasecmp(d->id, id))
			return d;
	}
	return NULL;
}

static gboolean accepts(const Device *d, const OpkApp *a)
{
	return a->platform && (!strcmp(a->platform, "all") ||
		g_strv_contains((const char *const *)d->platforms, a->platform));
}

Device *device_guess(GPtrArray *devices, OpkInfo *info)
{
	for (guint i = 0; i < info->apps->len; i++) {
		OpkApp *a = info->apps->pdata[i];
		for (guint j = 0; a->platform && strcmp(a->platform, "all") && j < devices->len; j++)
			if (accepts(devices->pdata[j], a))
				return devices->pdata[j];
	}
	return NULL;
}

static OpkNode *find_named(OpkNode *dir, const char *name)
{
	for (guint i = 0; i < dir->children->len; i++) {
		OpkNode *n = dir->children->pdata[i];
		OpkNode *hit = n->children ? find_named(n, name) : !strcmp(n->name, name) ? n : NULL;
		if (hit)
			return hit;
	}
	return NULL;
}

static void queue(GPtrArray *q, OpkNode *n)
{
	if (n && S_ISREG(n->mode) && !g_ptr_array_find(q, n, NULL))
		g_ptr_array_add(q, n);
}

/* Queues the files of the package that a script mentions. */
static void queue_mentioned(OpkNode *dir, const char *script, GPtrArray *q)
{
	for (guint i = 0; i < dir->children->len; i++) {
		OpkNode *n = dir->children->pdata[i];
		if (n->children) {
			queue_mentioned(n, script, q);
			continue;
		}
		gsize len = strlen(n->name);
		for (const char *p = script; (p = strstr(p, n->name)); p += len) {
			gboolean start = p == script || !(g_ascii_isalnum(p[-1]) || strchr("_-.", p[-1]));
			gboolean end = !(g_ascii_isalnum(p[len]) || (p[len] && strchr("_-.", p[len])));
			if (start && end) {
				queue(q, n);
				break;
			}
		}
	}
}

static void check_elf(const Device *d, OpkInfo *info, OpkNode *node, const ElfInfo *e,
	GPtrArray *q, GPtrArray *out)
{
	g_autofree char *file = node_display_path(node);
	g_autofree char *m = elf_machine_name(e->machine);
	const char *want = !g_ascii_strcasecmp(d->arch, "mips") ? "MIPS" :
		!g_ascii_strcasecmp(d->arch, "arm") ? "ARM" : d->arch;

	if (g_ascii_strcasecmp(m, want) || e->bits != d->bits || !e->big_endian != !d->big_endian) {
		issue_add(out, ISSUE_ERROR, "%s is built for %u-bit %s-endian %s, the device needs %d-bit %s-endian %s",
			file, e->bits, e->big_endian ? "big" : "little", m,
			d->bits, d->big_endian ? "big" : "little", want);
		return;
	}
	if (e->machine == EM_MIPS && e->isa >= 32 && d->isa) {
		if (e->isa > d->isa || e->isa_rev > d->isa_rev)
			issue_add(out, ISSUE_ERROR, "%s needs MIPS%d release %d, the device has MIPS%d release %d",
				file, e->isa, e->isa_rev, d->isa, d->isa_rev);
	}
	if (e->fp != FLOAT_UNKNOWN && d->fp != FLOAT_UNKNOWN && e->fp != d->fp) {
		if (e->dynamic)
			issue_add(out, ISSUE_ERROR, "%s uses %s-float, the libraries on the device use %s-float",
				file, float_name(e->fp), float_name(d->fp));
		else if (e->fp == FLOAT_HARD)
			issue_add(out, ISSUE_WARNING, "%s uses hard-float, which the device can only emulate slowly", file);
	}
	if (e->libc != LIBC_NONE && d->libc != LIBC_NONE && e->libc != d->libc)
		issue_add(out, ISSUE_ERROR, "%s is built for %s (%s), the device has %s",
			file, libc_name(e->libc), e->interp, libc_name(d->libc));

	for (guint i = 0; i < e->needed->len; i++) {
		const char *lib = e->needed->pdata[i];
		OpkNode *own = find_named(opk_root(info->opk), lib);
		g_autofree char *stem = lib_stem(lib);
		if (own) {
			g_autofree char *path = opk_node_path(own);
			queue(q, own->target ? opk_lookup(info->opk, path) : own);
		} else if (d->libs && !g_strv_contains((const char *const *)d->libs, stem)) {
			issue_add(out, ISSUE_WARNING,
				"%s needs %s, which is neither in the package nor known to be on the device", file, lib);
		}
	}
}

GPtrArray *device_check(const Device *d, OpkInfo *info)
{
	GPtrArray *out = issues_new();
	g_autoptr(GPtrArray) q = g_ptr_array_new();
	gboolean match = FALSE;
	guint programs = 0;

	for (guint i = 0; i < info->apps->len; i++)
		match |= accepts(d, info->apps->pdata[i]);
	if (!match)
		issue_add(out, ISSUE_WARNING, "no .desktop file for the platform %s, the launcher will not list the package",
			d->platforms[0] ? d->platforms[0] : d->id);
	for (guint i = 0; i < info->apps->len; i++) {
		OpkApp *a = info->apps->pdata[i];
		if (match && !accepts(d, a))
			continue;
		if (a->program && !a->program_node)
			issue_add(out, ISSUE_WARNING, "%s is not in the package", a->program);
		queue(q, a->program_node);
	}

	/* the queue grows while scripts and bundled libraries are followed */
	for (guint i = 0; i < q->len; i++) {
		OpkNode *n = q->pdata[i];
		OpkBinary *b = opk_binary_load(info->opk, n);
		if (b->elf) {
			programs++;
			check_elf(d, info, n, b->elf, q, out);
		} else if (b->kind == KIND_SCRIPT || (b->kind == KIND_TEXT && g_str_has_suffix(n->name, ".sh"))) {
			g_autoptr(GBytes) data = opk_read(info->opk, n, 256 * 1024, NULL);
			if (data) {
				gsize len;
				const void *p = g_bytes_get_data(data, &len);
				g_autofree char *text = text_to_utf8(p, len);
				queue_mentioned(opk_root(info->opk), text, q);
			}
		}
		opk_binary_free(b);
	}
	if (!programs)
		issue_add(out, ISSUE_WARNING, "no binary program was found, so the processor and libraries were not checked");
	return out;
}

const char *device_verdict(GPtrArray *issues)
{
	if (!issues->len)
		return "Should run: no problems found.";
	switch (issues_worst(issues)) {
	case ISSUE_ERROR: return "Will not run.";
	case ISSUE_WARNING: return "Might not run.";
	default: return "Should run.";
	}
}
