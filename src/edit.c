#include "gui.h"

typedef struct {
	GtkWidget *dialog, *grid, *entry[DRAFT_FIELDS], *image, *status;
	Draft *draft;
	gboolean closed;
	GCancellable *job;
	char *dest;
	gpointer user;
	void (*done)(gpointer, const char *);
} Edit;

static void edit_free(gpointer p)
{
	Edit *e = p;
	draft_free(e->draft);
	g_free(e->dest);
	g_clear_object(&e->job);
	g_free(e);
}

static void store(Edit *e)
{
	for (int i = 0; i < DRAFT_FIELDS; i++)
		draft_set(e->draft, i, gtk_entry_get_text(GTK_ENTRY(e->entry[i])));
}

static void fill(Edit *e)
{
	for (int i = 0; i < DRAFT_FIELDS; i++) {
		g_autofree char *v = draft_get(e->draft, i);
		gtk_entry_set_text(GTK_ENTRY(e->entry[i]), v);
	}
}

static void file_changed(GtkComboBox *c, Edit *e)
{
	store(e);
	e->draft->current = gtk_combo_box_get_active(c);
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
	g_autofree char *image = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(e->image));
	g_autoptr(GError) err = NULL;
	store(e);
	GPtrArray *edits = draft_finish(e->draft, image, &err);
	fill(e); /* an icon name may have been added */
	if (!edits) {
		gtk_label_set_text(GTK_LABEL(e->status), err->message);
		return;
	}

	g_free(e->dest);
	e->dest = as ? choose_path(GTK_WINDOW(e->dialog), "Save the Package As",
		GTK_FILE_CHOOSER_ACTION_SAVE, "_Save", e->draft->path, TRUE) : g_strdup(e->draft->path);
	if (!e->dest) {
		g_ptr_array_unref(edits);
		return;
	}
	Work *w = g_new0(Work, 1);
	w->src = g_strdup(e->draft->path);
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
	e->draft = draft_new(info);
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
	for (guint i = 0; i < e->draft->files->len; i++) {
		g_autofree char *shown = g_filename_display_name(e->draft->files->pdata[i]);
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(files), shown);
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(files), 0);
	int row = 0;
	gtk_grid_attach(g, gtk_label_new("File"), 0, row, 1, 1);
	gtk_grid_attach(g, files, 1, row++, 1, 1);
	for (int i = 0; i < DRAFT_FIELDS; i++) {
		e->entry[i] = gtk_entry_new();
		gtk_widget_set_hexpand(e->entry[i], TRUE);
		if (draft_fields[i].hint)
			gtk_entry_set_placeholder_text(GTK_ENTRY(e->entry[i]), draft_fields[i].hint);
		gtk_grid_attach(g, gtk_label_new(draft_fields[i].label), 0, row, 1, 1);
		gtk_grid_attach(g, e->entry[i], 1, row++, 1, 1);
	}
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
