/* Damages packages at random and does everything with them that the programs do.
 * fuzz SEED ROUNDS FILE...   Build with sanitizers to make it useful. */
#include "info.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static guint32 state = 1;

static guint rnd(guint below)
{
	state ^= state << 13;
	state ^= state >> 17;
	state ^= state << 5;
	return state % below;
}

int main(int argc, char **argv)
{
	int rounds = argc > 3 ? atoi(argv[2]) : 0;
	guint opened = 0;
	state = argc > 1 ? atoi(argv[1]) * 2654435761u | 1 : 1;
	char path[] = "/tmp/opkfuzz-XXXXXX", out[64];
	close(mkstemp(path));
	snprintf(out, sizeof out, "%s.new", path);
	g_autoptr(GPtrArray) none = g_ptr_array_new();
	GPtrArray *devices = devices_load();

	for (int f = 3; f < argc; f++) {
		char *data;
		gsize len;
		if (!g_file_get_contents(argv[f], &data, &len, NULL))
			return 1;
		for (int i = 0; i < rounds; i++) {
			g_autofree char *m = g_malloc(len);
			memcpy(m, data, len);
			for (int n = 1 + rnd(5); n; n--) {
				/* mostly the header and the tables at the end */
				gsize at = rnd(3) == 0 ? rnd(96) : len - 1 - rnd(MIN(len, 2048));
				m[at] = rnd(2) ? (char)rnd(256) : m[at] ^ (1 << rnd(8));
			}
			FILE *o = fopen(path, "wb");
			if (!o || fwrite(m, 1, len, o) != len || fclose(o))
				return 1;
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
			if (opk_content_size(info->opk) < 1 << 24 && rnd(4) == 0)
				opk_repack(path, out, none, NULL, NULL);
			GPtrArray *top = opk_root(info->opk)->children;
			for (guint k = 0; k < top->len; k++) {
				GBytes *b = opk_read(info->opk, top->pdata[k], 4 << 20, NULL);
				if (b)
					g_bytes_unref(b);
			}
		}
		g_free(data);
	}
	unlink(path);
	unlink(out);
	g_ptr_array_unref(devices);
	printf("%u of %d damaged packages could still be opened\n", opened, rounds * (argc - 3));
	return 0;
}
