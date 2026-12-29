#include "gui.h"

#include <string.h>

enum { COL_ICON, COL_TITLE, COL_PLATFORMS, COL_CATEGORIES, COL_SIZE, COL_STATUS, COL_FILE, COL_BYTES, COL_ITEM, N_COLS };

typedef struct {
	GtkWidget *window, *search, *dups, *status, *view;
	GtkListStore *store;
	GtkTreeModel *filter;
	GPtrArray *items;
	GCancellable *job;
	char *dir;
} Library;

static void library_free(gpointer p)
{
	Library *l = p;
	g_clear_object(&l->job);
	g_clear_object(&l->store);
	g_clear_object(&l->filter);
	if (l->items)
		g_ptr_array_unref(l->items);
	g_free(l->dir);
	g_free(l);
}

static gboolean visible(GtkTreeModel *m, GtkTreeIter *it, gpointer p)
{
	Library *l = p;
	LibraryItem *item;
	gtk_tree_model_get(m, it, COL_ITEM, &item, -1);
	if (!item)
		return FALSE;
	if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(l->dups)) && !item->same_file && !item->same_app)
		return FALSE;
	return library_item_matches(item, gtk_entry_get_text(GTK_ENTRY(l->search)));
}

static void refilter(Library *l)
{
	if (!l->items)
		return;
	gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(l->filter));
	int shown = gtk_tree_model_iter_n_children(l->filter, NULL);
	g_autofree char *s = g_strdup_printf("%d of %u packages", shown, l->items->len);
	gtk_label_set_text(GTK_LABEL(l->status), s);
}

static void scan_work(GTask *t, gpointer source, gpointer data, GCancellable *cancel)
{
	GError *err = NULL;
	GPtrArray *items = library_scan(data, cancel, &err);
	if (items)
		g_task_return_pointer(t, items, (GDestroyNotify)g_ptr_array_unref);
	else
		g_task_return_error(t, err);
}

static void scan_done(GObject *source, GAsyncResult *res, gpointer u)
{
	Library *l = g_object_get_data(source, "library");
	g_autoptr(GError) err = NULL;
	GPtrArray *items = g_task_propagate_pointer(G_TASK(res), &err);
	if (!items) {
		/* cancelled: the window was closed or another scan has started */
		if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED))
			gtk_label_set_text(GTK_LABEL(l->status), err->message);
		return;
	}
	g_clear_object(&l->job);
	l->items = items;
	for (guint i = 0; i < items->len; i++) {
		LibraryItem *it = items->pdata[i];
		g_autoptr(GdkPixbuf) icon = it->icon ? load_pixbuf(it->icon, 32) : NULL;
		g_autofree char *size = it->error ? NULL : size_text(it->size);
		g_autofree char *file = g_filename_display_name(
			g_str_has_prefix(it->path, l->dir) ? it->path + strlen(l->dir) + (g_str_has_suffix(l->dir, "/") ? 0 : 1) : it->path);
		g_autofree char *status = it->error ? g_strdup(it->error) :
			it->same_file ? g_strdup_printf("identical file (group %d)", it->same_file) :
			it->same_app ? g_strdup_printf("same application (group %d)", it->same_app) : NULL;
		gtk_list_store_insert_with_values(l->store, NULL, -1, COL_ICON, icon, COL_TITLE, it->title,
			COL_PLATFORMS, it->platforms, COL_CATEGORIES, it->categories, COL_SIZE, size,
			COL_STATUS, status, COL_FILE, file, COL_BYTES, it->size, COL_ITEM, it, -1);
	}
	refilter(l);
}

static void scan(Library *l, const char *dir)
{
	if (l->job)
		g_cancellable_cancel(l->job);
	g_clear_object(&l->job);
	gtk_list_store_clear(l->store);
	g_clear_pointer(&l->items, g_ptr_array_unref);
	g_free(l->dir);
	l->dir = g_strdup(dir);
	g_autofree char *name = g_filename_display_name(dir);
	gtk_window_set_title(GTK_WINDOW(l->window), name);
	gtk_label_set_text(GTK_LABEL(l->status), "Reading packages…");
	l->job = g_cancellable_new();
	GTask *t = g_task_new(l->window, l->job, scan_done, NULL);
	g_task_set_task_data(t, g_strdup(dir), g_free);
	g_task_run_in_thread(t, scan_work);
	g_object_unref(t);
}

static void choose(Library *l)
{
	g_autofree char *dir = choose_path(GTK_WINDOW(l->window), "Open a Folder of Packages",
		GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "_Open", NULL, FALSE);
	if (dir)
		scan(l, dir);
}

static void rescan(Library *l)
{
	g_autofree char *dir = g_strdup(l->dir);
	scan(l, dir);
}

static void activated(GtkTreeView *view, GtkTreePath *path, GtkTreeViewColumn *c, Library *l)
{
	GtkTreeModel *m = gtk_tree_view_get_model(view);
	GtkTreeIter it;
	LibraryItem *item = NULL;
	if (gtk_tree_model_get_iter(m, &it, path))
		gtk_tree_model_get(m, &it, COL_ITEM, &item, -1);
	if (item)
		viewer_open(gtk_window_get_application(GTK_WINDOW(l->window)), NULL, item->path);
}

static void destroyed(GtkWidget *w, Library *l)
{
	if (l->job)
		g_cancellable_cancel(l->job);
}

static void close_action(GSimpleAction *a, GVariant *p, gpointer w)
{
	gtk_window_close(w);
}

void library_open(GtkApplication *app, const char *dir)
{
	static const struct { const char *title; int col, sort; } cols[] = {
		{ "Title", COL_TITLE, COL_TITLE }, { "Platform", COL_PLATFORMS, COL_PLATFORMS },
		{ "Categories", COL_CATEGORIES, COL_CATEGORIES }, { "Size", COL_SIZE, COL_BYTES },
		{ "File", COL_FILE, COL_FILE }, { "Notes", COL_STATUS, COL_STATUS },
	};
	static const GActionEntry actions[] = { { "close", close_action } };
	Library *l = g_new0(Library, 1);
	GtkWidget *w = l->window = gtk_application_window_new(app);
	g_object_set_data_full(G_OBJECT(w), "library", l, library_free);
	g_action_map_add_action_entries(G_ACTION_MAP(w), actions, 1, w);
	gtk_window_set_default_size(GTK_WINDOW(w), 900, 560);
	gtk_window_set_icon_name(GTK_WINDOW(w), "package-x-generic");
	gtk_application_window_set_show_menubar(GTK_APPLICATION_WINDOW(w), FALSE);
	g_signal_connect(w, "destroy", G_CALLBACK(destroyed), l);

	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(bar), 8);
	gtk_container_add(GTK_CONTAINER(w), box);
	gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 0);
	GtkWidget *open = gtk_button_new_with_mnemonic("_Folder…"), *again = gtk_button_new_with_mnemonic("_Rescan");
	g_signal_connect_swapped(open, "clicked", G_CALLBACK(choose), l);
	g_signal_connect_swapped(again, "clicked", G_CALLBACK(rescan), l);
	l->search = gtk_search_entry_new();
	l->dups = gtk_check_button_new_with_mnemonic("Only _duplicates");
	l->status = gtk_label_new(NULL);
	gtk_label_set_ellipsize(GTK_LABEL(l->status), PANGO_ELLIPSIZE_END);
	gtk_box_pack_start(GTK_BOX(bar), open, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(bar), again, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(bar), l->search, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(bar), l->dups, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(bar), l->status, FALSE, FALSE, 0);
	g_signal_connect_swapped(l->search, "search-changed", G_CALLBACK(refilter), l);
	g_signal_connect_swapped(l->dups, "toggled", G_CALLBACK(refilter), l);

	l->store = gtk_list_store_new(N_COLS, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
		G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_UINT64, G_TYPE_POINTER);
	l->filter = gtk_tree_model_filter_new(GTK_TREE_MODEL(l->store), NULL);
	gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(l->filter), visible, l, NULL);
	g_autoptr(GtkTreeModel) sorted = gtk_tree_model_sort_new_with_model(l->filter);
	l->view = gtk_tree_view_new_with_model(sorted);
	gtk_tree_view_set_enable_search(GTK_TREE_VIEW(l->view), FALSE);
	gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(l->view), -1, "",
		gtk_cell_renderer_pixbuf_new(), "pixbuf", COL_ICON, NULL);
	for (gsize i = 0; i < G_N_ELEMENTS(cols); i++) {
		GtkCellRenderer *r = gtk_cell_renderer_text_new();
		GtkTreeViewColumn *c = gtk_tree_view_column_new_with_attributes(cols[i].title, r, "text", cols[i].col, NULL);
		gtk_tree_view_column_set_sort_column_id(c, cols[i].sort);
		gtk_tree_view_column_set_resizable(c, TRUE);
		if (cols[i].col == COL_TITLE || cols[i].col == COL_FILE) {
			g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
			gtk_tree_view_column_set_expand(c, TRUE);
			gtk_tree_view_column_set_min_width(c, 120);
		}
		gtk_tree_view_append_column(GTK_TREE_VIEW(l->view), c);
	}
	g_signal_connect(l->view, "row-activated", G_CALLBACK(activated), l);
	GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
	gtk_container_add(GTK_CONTAINER(sc), l->view);
	gtk_box_pack_start(GTK_BOX(box), sc, TRUE, TRUE, 0);
	gtk_widget_show_all(w);
	gtk_widget_grab_focus(l->search);
	scan(l, dir);
}
