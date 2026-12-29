#include "gui.h"

#include <string.h>

static const struct { const char *key, *label; } keys[] = {
	{ "Name", "Name" }, { "Comment", "Comment" }, { "Version", "Version" }, { "Exec", "Command" },
	{ "Icon", "Icon name" }, { "Categories", "Categories" }, { "X-OD-Manual", "Manual" },
	{ "MimeType", "Opens types" }, { "Terminal", "Terminal" },
};
#define N_KEYS G_N_ELEMENTS(keys)

typedef struct {
	GtkWidget *dialog, *grid, *entry[N_KEYS], *image, *status;
	char *path;
	GPtrArray *files, *old, *text;  /* names and contents of the .desktop files */
	int current;
	gboolean closed;
	GCancellable *job;
	char *dest;
	gpointer user;
	void (*done)(gpointer, const char *);
} Edit;

static void edit_free(gpointer p)
{
	Edit *e = p;
	g_free(e->path);
	g_free(e->dest);
	g_ptr_array_unref(e->files);
	g_ptr_array_unref(e->old);
	g_ptr_array_unref(e->text);
	g_clear_object(&e->job);
	g_free(e);
}

/* Entries to text. Only fields that differ are written. */
static void store(Edit *e)
{
	for (gsize i = 0; i < N_KEYS; i++) {
		const char *value = gtk_entry_get_text(GTK_ENTRY(e->entry[i]));
		char **text = (char **)&e->text->pdata[e->current];
		g_autofree char *old = desktop_get(*text, keys[i].key);
		g_autofree char *new = g_strstrip(g_strdup(value));
		if (!strcmp(old ? old : "", new))
			continue;
		char *t = desktop_set(*text, keys[i].key, new);
		g_free(*text);
		*text = t;
	}
}

static void fill(Edit *e)
{
	for (gsize i = 0; i < N_KEYS; i++) {
		g_autofree char *v = desktop_get(e->text->pdata[e->current], keys[i].key);
		gtk_entry_set_text(GTK_ENTRY(e->entry[i]), v ? v : "");
	}
}

static void file_changed(GtkComboBox *c, Edit *e)
{
	store(e);
	e->current = gtk_combo_box_get_active(c);
	fill(e);
}

typedef struct { char *src, *dest; GPtrArray *edits; } Work;

static void work_free(gpointer p)
{
	Work *w = p;
	g_free(w->src);
	g_free(w->dest);
	g_ptr_array_unref(w->edits);
	g_free(w);
}

static void save_work(GTask *t, gpointer source, gpointer data, GCancellable *cancel)
{
	Work *w = data;
	GError *err = NULL;
	if (opk_repack(w->src, w->dest, w->edits, cancel, &err))
		g_task_return_boolean(t, TRUE);
	else
		g_task_return_error(t, err);
}

static void save_done(GObject *source, GAsyncResult *res, gpointer u)
{
	Edit *e = g_object_get_data(source, "edit");
	g_autoptr(GError) err = NULL;
	gboolean ok = g_task_propagate_boolean(G_TASK(res), &err);
	g_clear_object(&e->job);
	if (e->closed) /* together with the main window */
		return;
	if (!ok) {
		gtk_label_set_text(GTK_LABEL(e->status), err->message);
		gtk_widget_set_sensitive(e->grid, TRUE);
		gtk_dialog_set_response_sensitive(GTK_DIALOG(e->dialog), GTK_RESPONSE_OK, TRUE);
		gtk_dialog_set_response_sensitive(GTK_DIALOG(e->dialog), GTK_RESPONSE_APPLY, TRUE);
		return;
	}
	void (*done)(gpointer, const char *) = e->done;
	gpointer user = e->user;
	g_autofree char *dest = g_strdup(e->dest);
	/* hide first: done() replaces the package this dialog came from */
	gtk_widget_destroy(e->dialog);
	done(user, dest);
}

static void save(Edit *e, gboolean as)
{
	GPtrArray *edits = g_ptr_array_new_with_free_func((GDestroyNotify)opk_edit_free);
	g_autofree char *image = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(e->image));
	const char *problem = NULL;
	g_autoptr(GError) err = NULL;
	store(e);

	if (image) {
		char *data;
		gsize len;
		g_autofree char *icon = desktop_get(e->text->pdata[e->current], "Icon");
		if (!icon || !*icon) {
			g_free(icon);
			icon = g_strdup("icon");
			char *t = desktop_set(e->text->pdata[e->current], "Icon", icon);
			g_free(e->text->pdata[e->current]);
			e->text->pdata[e->current] = t;
			fill(e);
		}
		if (strchr(icon, '/')) {
			problem = "The icon name cannot contain a slash.";
		} else if (!g_file_get_contents(image, &data, &len, &err)) {
			problem = err->message;
		} else {
			g_autoptr(GBytes) b = g_bytes_new_take(data, len);
			g_autofree char *name = g_strconcat(icon, ".png", NULL);
			if (len < 8 || memcmp(data, "\x89PNG\r\n\x1a\n", 8))
				problem = "The new icon must be a PNG image.";
			else
				g_ptr_array_add(edits, opk_edit_new(name, b));
		}
	}
	for (guint i = 0; i < e->files->len; i++) {
		if (!strcmp(e->old->pdata[i], e->text->pdata[i]))
			continue;
		g_autoptr(GBytes) b = g_bytes_new(e->text->pdata[i], strlen(e->text->pdata[i]));
		g_ptr_array_add(edits, opk_edit_new(e->files->pdata[i], b));
	}
	if (!problem && !edits->len)
		problem = "Nothing was changed.";
	if (problem) {
		gtk_label_set_text(GTK_LABEL(e->status), problem);
		g_ptr_array_unref(edits);
		return;
	}

	g_free(e->dest);
	e->dest = as ? choose_path(GTK_WINDOW(e->dialog), "Save the Package As",
		GTK_FILE_CHOOSER_ACTION_SAVE, "_Save", e->path, TRUE) : g_strdup(e->path);
	if (!e->dest) {
		g_ptr_array_unref(edits);
		return;
	}
	Work *w = g_new0(Work, 1);
	w->src = g_strdup(e->path);
	w->dest = g_strdup(e->dest);
	w->edits = edits;
	e->job = g_cancellable_new();
	gtk_label_set_text(GTK_LABEL(e->status), "Writing the package…");
	gtk_widget_set_sensitive(e->grid, FALSE);
	gtk_dialog_set_response_sensitive(GTK_DIALOG(e->dialog), GTK_RESPONSE_OK, FALSE);
	gtk_dialog_set_response_sensitive(GTK_DIALOG(e->dialog), GTK_RESPONSE_APPLY, FALSE);
	GTask *t = g_task_new(e->dialog, e->job, save_done, NULL);
	g_task_set_check_cancellable(t, FALSE);
	g_task_set_task_data(t, w, work_free);
	g_task_run_in_thread(t, save_work);
	g_object_unref(t);
}

static void response(GtkDialog *d, int id, Edit *e)
{
	if (id == GTK_RESPONSE_OK)
		save(e, FALSE);
	else if (id == GTK_RESPONSE_APPLY)
		save(e, TRUE);
	else if (e->job)
		g_cancellable_cancel(e->job); /* save_done reports it; a second try closes */
	else
		gtk_widget_destroy(GTK_WIDGET(d));
}

static void destroyed(GtkWidget *w, Edit *e)
{
	e->closed = TRUE;
	if (e->job)
		g_cancellable_cancel(e->job);
}

static gboolean keep_open(GtkWidget *w, GdkEvent *ev, gpointer u)
{
	return TRUE; /* GtkDialog has already sent the response */
}

void edit_dialog(GtkWindow *parent, OpkInfo *info,
	void (*done)(gpointer, const char *), gpointer user)
{
	Edit *e = g_new0(Edit, 1);
	e->path = g_strdup(opk_path(info->opk));
	e->files = g_ptr_array_new_with_free_func(g_free);
	e->old = g_ptr_array_new_with_free_func(g_free);
	e->text = g_ptr_array_new_with_free_func(g_free);
	e->done = done;
	e->user = user;
	e->dialog = gtk_dialog_new_with_buttons("Edit Package", parent,
		GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
		"_Cancel", GTK_RESPONSE_CANCEL, "Save _As…", GTK_RESPONSE_APPLY, "_Save", GTK_RESPONSE_OK, NULL);
	g_object_set_data_full(G_OBJECT(e->dialog), "edit", e, edit_free);
	gtk_window_set_default_size(GTK_WINDOW(e->dialog), 480, -1);

	e->grid = gtk_grid_new();
	GtkGrid *g = GTK_GRID(e->grid);
	gtk_grid_set_row_spacing(g, 6);
	gtk_grid_set_column_spacing(g, 12);
	gtk_container_set_border_width(GTK_CONTAINER(e->grid), 12);
	GtkWidget *files = gtk_combo_box_text_new();
	for (guint i = 0; i < info->apps->len; i++) {
		OpkApp *a = info->apps->pdata[i];
		g_autofree char *shown = g_filename_display_name(a->node->name);
		g_ptr_array_add(e->files, g_strdup(a->node->name));
		g_ptr_array_add(e->old, g_strdup(a->text));
		g_ptr_array_add(e->text, g_strdup(a->text));
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(files), shown);
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(files), 0);
	int row = 0;
	gtk_grid_attach(g, gtk_label_new("File"), 0, row, 1, 1);
	gtk_grid_attach(g, files, 1, row++, 1, 1);
	for (gsize i = 0; i < N_KEYS; i++) {
		e->entry[i] = gtk_entry_new();
		gtk_widget_set_hexpand(e->entry[i], TRUE);
		gtk_grid_attach(g, gtk_label_new(keys[i].label), 0, row, 1, 1);
		gtk_grid_attach(g, e->entry[i], 1, row++, 1, 1);
	}
	gtk_entry_set_placeholder_text(GTK_ENTRY(e->entry[5]), "games;");
	gtk_entry_set_placeholder_text(GTK_ENTRY(e->entry[8]), "true or false");
	e->image = gtk_file_chooser_button_new("Choose a PNG Image", GTK_FILE_CHOOSER_ACTION_OPEN);
	GtkFileFilter *f = gtk_file_filter_new();
	gtk_file_filter_set_name(f, "PNG images");
	gtk_file_filter_add_mime_type(f, "image/png");
	gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(e->image), f);
	gtk_grid_attach(g, gtk_label_new("New icon"), 0, row, 1, 1);
	gtk_grid_attach(g, e->image, 1, row++, 1, 1);
	for (int i = 0; i < row; i++)
		gtk_label_set_xalign(GTK_LABEL(gtk_grid_get_child_at(g, 0, i)), 1);

	e->status = gtk_label_new(NULL);
	gtk_label_set_line_wrap(GTK_LABEL(e->status), TRUE);
	gtk_label_set_max_width_chars(GTK_LABEL(e->status), 50);
	GtkContainer *area = GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(e->dialog)));
	gtk_container_add(area, e->grid);
	gtk_container_add(area, e->status);

	fill(e);
	g_signal_connect(files, "changed", G_CALLBACK(file_changed), e);
	g_signal_connect(e->dialog, "response", G_CALLBACK(response), e);
	g_signal_connect(e->dialog, "delete-event", G_CALLBACK(keep_open), NULL);
	g_signal_connect(e->dialog, "destroy", G_CALLBACK(destroyed), e);
	gtk_widget_show_all(e->dialog);
}
