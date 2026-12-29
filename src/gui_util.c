#include "gui.h"

void show_error(GtkWindow *parent, const char *title, const char *detail)
{
	GtkWidget *d = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
		GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", title);
	gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", detail);
	g_signal_connect(d, "response", G_CALLBACK(gtk_widget_destroy), NULL);
	gtk_widget_show(d);
}

gboolean ask(GtkWindow *parent, const char *question, const char *detail, const char *yes)
{
	GtkWidget *d = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL,
		GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", question);
	gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", detail);
	gtk_dialog_add_buttons(GTK_DIALOG(d), "_Cancel", GTK_RESPONSE_CANCEL, yes, GTK_RESPONSE_ACCEPT, NULL);
	gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
	int r = gtk_dialog_run(GTK_DIALOG(d));
	gtk_widget_destroy(d);
	return r == GTK_RESPONSE_ACCEPT;
}

char *choose_path(GtkWindow *parent, const char *title, GtkFileChooserAction action,
	const char *button, const char *suggest, gboolean opk_only)
{
	GtkFileChooserNative *n = gtk_file_chooser_native_new(title, parent, action, button, "_Cancel");
	GtkFileChooser *c = GTK_FILE_CHOOSER(n);
	char *path = NULL;
	if (suggest && action == GTK_FILE_CHOOSER_ACTION_SAVE) {
		g_autofree char *dir = g_path_get_dirname(suggest);
		g_autofree char *base = g_filename_display_basename(suggest);
		gtk_file_chooser_set_current_folder(c, dir);
		gtk_file_chooser_set_current_name(c, base);
		gtk_file_chooser_set_do_overwrite_confirmation(c, TRUE);
	}
	if (opk_only) {
		GtkFileFilter *f = gtk_file_filter_new(), *all = gtk_file_filter_new();
		gtk_file_filter_set_name(f, "OPK packages");
		gtk_file_filter_add_pattern(f, "*.opk");
		gtk_file_filter_add_pattern(f, "*.OPK");
		gtk_file_filter_set_name(all, "All files");
		gtk_file_filter_add_pattern(all, "*");
		gtk_file_chooser_add_filter(c, f);
		gtk_file_chooser_add_filter(c, all);
	}
	if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT)
		path = gtk_file_chooser_get_filename(c);
	g_object_unref(n);
	return path;
}

static void size_prepared(GdkPixbufLoader *l, int w, int h, gpointer max)
{
	int m = GPOINTER_TO_INT(max);
	if ((gint64)w * h > 50 * 1000 * 1000)
		gdk_pixbuf_loader_set_size(l, 0, 0); /* makes the loader give up */
	else if (m && MAX(w, h) > m)
		gdk_pixbuf_loader_set_size(l, MAX(1, (gint64)w * m / MAX(w, h)), MAX(1, (gint64)h * m / MAX(w, h)));
}

GdkPixbuf *load_pixbuf(GBytes *data, int max)
{
	g_autoptr(GdkPixbufLoader) l = gdk_pixbuf_loader_new();
	GdkPixbuf *p = NULL;
	g_signal_connect(l, "size-prepared", G_CALLBACK(size_prepared), GINT_TO_POINTER(max));
	gboolean ok = gdk_pixbuf_loader_write_bytes(l, data, NULL);
	if (gdk_pixbuf_loader_close(l, NULL) && ok && (p = gdk_pixbuf_loader_get_pixbuf(l)))
		g_object_ref(p);
	return p;
}

GtkWidget *text_view(GtkWidget **scrolled)
{
	GtkWidget *t = gtk_text_view_new();
	GtkTextView *v = GTK_TEXT_VIEW(t);
	gtk_text_view_set_editable(v, FALSE);
	gtk_text_view_set_cursor_visible(v, FALSE);
	gtk_text_view_set_monospace(v, TRUE);
	gtk_text_view_set_wrap_mode(v, GTK_WRAP_WORD_CHAR);
	gtk_text_view_set_left_margin(v, 8);
	gtk_text_view_set_right_margin(v, 8);
	gtk_text_view_set_top_margin(v, 8);
	gtk_text_view_set_bottom_margin(v, 8);
	*scrolled = gtk_scrolled_window_new(NULL, NULL);
	gtk_container_add(GTK_CONTAINER(*scrolled), t);
	return t;
}

void set_text(GtkWidget *view, const char *text)
{
	GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
	GtkTextIter start;
	gtk_text_buffer_set_text(b, text, -1);
	gtk_text_buffer_get_start_iter(b, &start);
	gtk_text_buffer_place_cursor(b, &start);
	gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(view), &start, 0, FALSE, 0, 0);
}
