/* Damages packages at random and does everything with them that the programs do.
 * fuzz SEED ROUNDS FILE...   Build with sanitizers to make it useful. */
#include "info.h"

#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
	int rounds = argc > 3 ? atoi(argv[2]) : 0;
	guint opened = 0;
	GRand *r = g_rand_new_with_seed(argc > 1 ? atoi(argv[1]) : 0);
	g_autofree char *dir = g_dir_make_tmp("opkfuzz-XXXXXX", NULL);
	g_autofree char *path = g_build_filename(dir, "f.opk", NULL);
	GPtrArray *devices = devices_load();

	for (int f = 3; f < argc; f++) {
		char *data;
		gsize len;
		if (!g_file_get_contents(argv[f], &data, &len, NULL))
			return 1;
		for (int i = 0; i < rounds; i++) {
			g_autofree char *m = g_memdup2(data, len);
			for (int n = g_rand_int_range(r, 1, 6); n; n--) {
				/* mostly the header and the tables at the end */
				gsize at = g_rand_int_range(r, 0, 3) == 0 ? (gsize)g_rand_int_range(r, 0, 96) :
					len - 1 - g_rand_int_range(r, 0, MIN(len, 2048));
				m[at] = g_rand_boolean(r) ? (char)g_rand_int(r) : m[at] ^ (1 << g_rand_int_range(r, 0, 8));
			}
			g_file_set_contents(path, m, len, NULL);
			g_autoptr(OpkInfo) info = opk_info_load(path, NULL);
			if (!info)
				continue;
			opened++;
			GString *s = g_string_new(NULL);
			report_text(info, s);
			report_json(info, s);
			g_ptr_array_unref(opk_check(info));
			for (guint d = 0; d < devices->len; d++)
				g_ptr_array_unref(device_check(devices->pdata[d], info));
			g_string_free(s, TRUE);
			GPtrArray *top = opk_root(info->opk)->children;
			for (guint k = 0; k < top->len; k++) {
				GBytes *b = opk_read(info->opk, top->pdata[k], 4 << 20, NULL);
				if (b)
					g_bytes_unref(b);
			}
		}
		g_free(data);
	}
	g_unlink(path);
	g_rmdir(dir);
	g_ptr_array_unref(devices);
	g_rand_free(r);
	g_print("%u of %d damaged packages could still be opened\n", opened, rounds * (argc - 3));
	return 0;
}
