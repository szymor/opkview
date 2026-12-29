/* opkview-thumbnailer SIZE PACKAGE OUTPUT.png */
#include "info.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
	g_autoptr(GError) err = NULL;
	int size = argc == 4 ? atoi(argv[1]) : 0;
	if (size < 1 || size > 2048) {
		g_printerr("Usage: opkview-thumbnailer SIZE PACKAGE OUTPUT.png\n");
		return 2;
	}
	g_autoptr(OpkInfo) info = opk_info_load(argv[2], &err);
	OpkNode *icon = info ? opk_info_icon(info) : NULL;
	if (!icon || icon->size > 4 << 20)
		return 1;
	g_autoptr(GBytes) data = opk_read(info->opk, icon, 4 << 20, NULL);
	guint8 head[24] = { 0 };
	/* only PNG, and no absurd dimensions */
	if (!data || opk_pread(info->opk, icon, head, sizeof head, 0, NULL) != sizeof head ||
	    file_kind(head, sizeof head, NULL) != KIND_IMAGE || head[1] != 'P' ||
	    head[16] || head[17] || head[18] > 16 || head[20] || head[21] || head[22] > 16)
		return 1;
	g_autoptr(GInputStream) in = g_memory_input_stream_new_from_bytes(data);
	g_autoptr(GdkPixbuf) p = gdk_pixbuf_new_from_stream(in, NULL, &err);
	if (!p)
		return 1;
	int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p), m = MAX(w, h);
	g_autoptr(GdkPixbuf) out = m > size ?
		gdk_pixbuf_scale_simple(p, MAX(1, w * size / m), MAX(1, h * size / m), GDK_INTERP_BILINEAR) :
		gdk_pixbuf_scale_simple(p, w * (size / m), h * (size / m), GDK_INTERP_NEAREST);
	return out && gdk_pixbuf_save(out, argv[3], "png", NULL, NULL) ? 0 : 1;
}
