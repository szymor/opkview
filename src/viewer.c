#include "gui.h"

#include <string.h>

#define MAX_TEXT (1024 * 1024)
#define MAX_IMAGE (32 * 1024 * 1024)

enum { COL_ICON, COL_NAME, COL_SIZE, COL_NODE, N_COLS };
enum { PAGE_OVERVIEW, PAGE_PREVIEW };

typedef struct {
	GtkWidget *window, *stack, *tree, *notebook;
	GtkWidget *icon, *title, *subtitle;
	GtkWidget *overview, *text, *image, *preview, *device, *compat, *problems;
	GtkWidget *bar, *bar_label, *bar_cancel;
	OpkInfo *info;
	GPtrArray *devices;
	GCancellable *job;    /* set while a background job runs */
	gboolean closed, loading;
} Viewer;

static Viewer *get(GtkWindow *w)
{
	return g_object_get_data(G_OBJECT(w), "viewer");
}

static void viewer_free(gpointer p)
{
	Viewer *v = p;
	opk_info_free(v->info);
	g_ptr_array_unref(v->devices);
	g_free(v);
}

static void update_actions(Viewer *v)
{
	static const char *const names[] = { "extract-all", "extract", "compare", "edit" };
	GtkTreeSelection *s = gtk_tree_view_get_selection(GTK_TREE_VIEW(v->tree));
	for (gsize i = 0; i < G_N_ELEMENTS(names); i++) {
		GAction *a = g_action_map_lookup_action(G_ACTION_MAP(v->window), names[i]);
		gboolean on = v->info && !v->job;
		if (!strcmp(names[i], "extract"))
			on = on && gtk_tree_selection_count_selected_rows(s);
		if (!strcmp(names[i], "edit"))
			on = on && v->info->apps->len;
		g_simple_action_set_enabled(G_SIMPLE_ACTION(a), on);
	}
}

/* --- message bar and background jobs --- */

static void bar_show(Viewer *v, GtkMessageType type, const char *text)
{
	gtk_info_bar_set_message_type(GTK_INFO_BAR(v->bar), type);
	gtk_label_set_text(GTK_LABEL(v->bar_label), text);
	gtk_button_set_label(GTK_BUTTON(v->bar_cancel), v->job ? "_Cancel" : "_Close");
	gtk_widget_show(v->bar);
}

static void bar_response(GtkInfoBar *bar, int response, Viewer *v)
{
	if (v->job)
		g_cancellable_cancel(v->job);
	else
		gtk_widget_hide(v->bar);
}

typedef struct {
	char *path, *other, *inside;
	OpkExtractFlags flags;
	guint skipped;
	GString *report;
} Job;

static void job_free(gpointer p)
{
	Job *j = p;
	g_free(j->path);
	g_free(j->other);
	g_free(j->inside);
	if (j->report)
		g_string_free(j->report, TRUE);
	g_free(j);
}

/* Jobs open the package again, so they share nothing with the window. */
static void start_job(Viewer *v, Job *j, GTaskThreadFunc work, GAsyncReadyCallback done, const char *what)
{
	v->job = g_cancellable_new();
	GTask *t = g_task_new(v->window, v->job, done, NULL);
	g_task_set_check_cancellable(t, FALSE); /* the work function reports it */
	g_task_set_task_data(t, j, job_free);
	bar_show(v, GTK_MESSAGE_INFO, what);
	update_actions(v);
	g_task_run_in_thread(t, work);
	g_object_unref(t);
}

/* Returns the viewer if the job succeeded and the window is still there. */
static Viewer *job_done(GObject *source, GAsyncResult *res)
{
	Viewer *v = g_object_get_data(source, "viewer");
	g_autoptr(GError) err = NULL;
	gboolean ok = g_task_propagate_boolean(G_TASK(res), &err);
	g_clear_object(&v->job);
	if (v->closed)
		return NULL;
	update_actions(v);
	if (ok)
		return v;
	bar_show(v, g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED) ? GTK_MESSAGE_INFO : GTK_MESSAGE_ERROR,
		err->message);
	return NULL;
}

/* --- showing a package --- */

static void fill_tree(GtkTreeStore *s, GtkTreeIter *parent, OpkNode *dir)
{
	for (int folders = 1; folders >= 0; folders--) {
		for (guint i = 0; i < dir->children->len; i++) {
			OpkNode *n = dir->children->pdata[i];
			GtkTreeIter it;
			if ((n->children != NULL) != folders)
				continue;
			g_autofree char *name = g_filename_display_name(n->name);
			g_autofree char *size = S_ISREG(n->mode) ? size_text(n->size) : NULL;
			gtk_tree_store_insert_with_values(s, &it, parent, -1,
				COL_ICON, n->children ? "folder" : n->target ? "emblem-symbolic-link" :
					n->mode & 0111 ? "application-x-executable" : "text-x-generic",
				COL_NAME, name, COL_SIZE, size, COL_NODE, n, -1);
			if (n->children)
				fill_tree(s, &it, n);
		}
	}
}

static void show_image(GtkWidget *image, GdkPixbuf *p, int target)
{
	/* enlarge small pixel art by a whole factor, without blurring it */
	int f = target / MAX(1, MAX(gdk_pixbuf_get_width(p), gdk_pixbuf_get_height(p)));
	if (f > 1) {
		g_autoptr(GdkPixbuf) big = gdk_pixbuf_scale_simple(p, gdk_pixbuf_get_width(p) * f,
			gdk_pixbuf_get_height(p) * f, GDK_INTERP_NEAREST);
		gtk_image_set_from_pixbuf(GTK_IMAGE(image), big);
	} else {
		gtk_image_set_from_pixbuf(GTK_IMAGE(image), p);
	}
}

static void show_compat(Viewer *v)
{
	int i = gtk_combo_box_get_active(GTK_COMBO_BOX(v->device));
	if (!v->info || i < 0)
		return;
	g_autoptr(GPtrArray) issues = device_check(v->devices->pdata[i], v->info);
	g_autoptr(GString) s = g_string_new(device_verdict(issues));
	g_string_append(s, "\n\n");
	issues_text(issues, s);
	set_text(v->compat, s->str);
}

static void show_info(Viewer *v, OpkInfo *info)
{
	GtkTreeStore *store = gtk_tree_store_new(N_COLS, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_POINTER);
	g_autofree char *title = opk_info_title(info);
	g_autofree char *platforms = opk_info_platforms(info);
	g_autofree char *base = g_filename_display_basename(opk_path(info->opk));
	OpkApp *app = info->apps->len ? info->apps->pdata[0] : NULL;

	v->loading = TRUE;
	gtk_tree_view_set_model(GTK_TREE_VIEW(v->tree), NULL);
	opk_info_free(v->info);
	v->info = info;
	fill_tree(store, NULL, opk_root(info->opk));
	gtk_tree_view_set_model(GTK_TREE_VIEW(v->tree), GTK_TREE_MODEL(store));
	g_object_unref(store);
	/* showing the page gives focus to the tree, which then selects its first row */
	gtk_stack_set_visible_child_name(GTK_STACK(v->stack), "package");
	gtk_widget_grab_focus(v->notebook);
	gtk_tree_selection_unselect_all(gtk_tree_view_get_selection(GTK_TREE_VIEW(v->tree)));
	v->loading = FALSE;

	gtk_window_set_title(GTK_WINDOW(v->window), base);
	g_autofree char *markup = g_markup_printf_escaped("<b><big>%s</big></b>", title);
	gtk_label_set_markup(GTK_LABEL(v->title), markup);
	g_autofree char *sub = g_strjoin(" · ", platforms ? platforms : "no platform",
		app && app->comment ? app->comment : NULL, NULL);
	gtk_label_set_text(GTK_LABEL(v->subtitle), sub);

	OpkNode *icon = opk_info_icon(info);
	g_autoptr(GBytes) data = icon ? opk_read(info->opk, icon, MAX_IMAGE, NULL) : NULL;
	g_autoptr(GdkPixbuf) pix = data ? load_pixbuf(data, 64) : NULL;
	if (pix)
		show_image(v->icon, pix, 64);
	else
		gtk_image_set_from_icon_name(GTK_IMAGE(v->icon), "package-x-generic", GTK_ICON_SIZE_DIALOG);

	g_autoptr(GString) s = g_string_new(NULL);
	report_text(info, s);
	set_text(v->overview, s->str);

	g_autoptr(GPtrArray) issues = opk_check(info);
	g_string_truncate(s, 0);
	issues_text(issues, s);
	set_text(v->problems, issues->len ? s->str : "No problems found.");
	g_autofree char *tab = issues->len ? g_strdup_printf("Problems (%u)", issues->len) : g_strdup("Problems");
	gtk_notebook_set_tab_label_text(GTK_NOTEBOOK(v->notebook), gtk_widget_get_parent(v->problems), tab);

	guint i = 0;
	Device *guess = device_guess(v->devices, info);
	if (guess)
		g_ptr_array_find(v->devices, guess, &i);
	gtk_combo_box_set_active(GTK_COMBO_BOX(v->device), i);
	show_compat(v);

	set_text(v->text, "Select a file to see its contents.");
	gtk_stack_set_visible_child_name(GTK_STACK(v->preview), "text");
	gtk_notebook_set_current_page(GTK_NOTEBOOK(v->notebook), PAGE_OVERVIEW);
	gtk_widget_hide(v->bar);
	update_actions(v);
}

static OpkNode *selected(Viewer *v)
{
	GtkTreeModel *m;
	GtkTreeIter it;
	OpkNode *n = NULL;
	if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(v->tree)), &m, &it))
		gtk_tree_model_get(m, &it, COL_NODE, &n, -1);
	return n;
}

static void preview_file(Viewer *v, OpkNode *n, GString *s)
{
	OpkBinary *b = opk_binary_load(v->info->opk, n);
	g_autoptr(GError) err = NULL;
	g_autoptr(GBytes) data = NULL;
	if (b->kind == KIND_IMAGE && n->size <= MAX_IMAGE) {
		data = opk_read(v->info->opk, n, MAX_IMAGE, &err);
		g_autoptr(GdkPixbuf) p = data ? load_pixbuf(data, 0) : NULL;
		if (p) {
			show_image(v->image, p, 256);
			gtk_stack_set_visible_child_name(GTK_STACK(v->preview), "image");
			opk_binary_free(b);
			return;
		}
	} else if (b->kind == KIND_TEXT || b->kind == KIND_SCRIPT) {
		data = opk_read(v->info->opk, n, MAX_TEXT, &err);
		if (data) {
			gsize len;
			const void *p = g_bytes_get_data(data, &len);
			g_autofree char *text = text_to_utf8(p ? p : "", len);
			g_string_append(s, len ? text : "The file is empty.");
			if (n->size > MAX_TEXT)
				g_string_append(s, "\n\n[Only the beginning is shown.]");
		}
	}
	if (err) {
		g_string_append(s, err->message);
	} else if (!s->len) {
		g_autofree char *path = node_display_path(n);
		g_autofree char *size = size_text(n->size);
		g_string_append_printf(s, "%s\n%s, %s\n", path, b->desc, size);
		if (b->elf && b->elf->needed->len) {
			g_string_append(s, "\nLibraries:\n");
			for (guint i = 0; i < b->elf->needed->len; i++)
				g_string_append_printf(s, "  %s\n", (char *)b->elf->needed->pdata[i]);
		}
	}
	opk_binary_free(b);
}

static void selection_changed(GtkTreeSelection *sel, Viewer *v)
{
	if (v->loading || v->closed)
		return;
	OpkNode *n = selected(v), *real = n;
	update_actions(v);
	if (!n)
		return;
	g_autoptr(GString) s = g_string_new(NULL);
	gtk_stack_set_visible_child_name(GTK_STACK(v->preview), "text");
	if (n->target) {
		g_autofree char *path = opk_node_path(n);
		real = opk_lookup(v->info->opk, path);
	}
	if (!real) {
		g_autofree char *t = g_filename_display_name(n->target);
		g_string_printf(s, "Link to %s, which is not in the package.", t);
	} else if (real->children) {
		g_string_printf(s, "Folder with %u items.", real->children->len);
	} else {
		preview_file(v, real, s);
	}
	set_text(v->text, s->str);
	gtk_notebook_set_current_page(GTK_NOTEBOOK(v->notebook), PAGE_PREVIEW);
}

/* --- actions --- */

static void open_action(GSimpleAction *a, GVariant *p, gpointer w)
{
	g_autofree char *path = choose_path(w, "Open a Package", GTK_FILE_CHOOSER_ACTION_OPEN, "_Open", NULL, TRUE);
	if (path)
		viewer_open(gtk_window_get_application(w), w, path);
}

static void library_action(GSimpleAction *a, GVariant *p, gpointer w)
{
	g_autofree char *dir = choose_path(w, "Open a Folder of Packages",
		GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "_Open", NULL, FALSE);
	if (dir)
		library_open(gtk_window_get_application(w), dir);
}

static void extract_work(GTask *t, gpointer source, gpointer data, GCancellable *cancel)
{
	Job *j = data;
	GError *err = NULL;
	g_autoptr(Opk) opk = opk_open(j->path, &err);
	OpkNode *n = opk ? opk_lookup(opk, j->inside) : NULL;
	if (opk && !n)
		g_set_error_literal(&err, OPK_ERROR, OPK_ERROR_READ, "The package has changed, open it again.");
	if (n && opk_extract(opk, n, j->other, j->flags, &j->skipped, cancel, &err))
		g_task_return_boolean(t, TRUE);
	else
		g_task_return_error(t, err);
}

static void extract_done(GObject *source, GAsyncResult *res, gpointer u)
{
	Viewer *v = job_done(source, res);
	Job *j = g_task_get_task_data(G_TASK(res));
	if (!v)
		return;
	g_autofree char *dest = g_filename_display_name(j->other);
	g_autofree char *msg = j->skipped ?
		g_strdup_printf("Extracted to %s. Skipped %u special files.", dest, j->skipped) :
		g_strdup_printf("Extracted to %s.", dest);
	bar_show(v, GTK_MESSAGE_INFO, msg);
}

static void extract_node_to(Viewer *v, OpkNode *n)
{
	GtkWindow *w = GTK_WINDOW(v->window);
	g_autofree char *dest = choose_path(w, "Extract To", GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
		"_Extract", NULL, FALSE);
	if (!dest || !v->info)
		return;
	guint exist = 0, total = n->parent ? 1 : n->children->len;
	for (guint i = 0; i < total; i++) {
		OpkNode *c = n->parent ? n : n->children->pdata[i];
		g_autofree char *path = g_build_filename(dest, c->name, NULL);
		exist += g_file_test(path, G_FILE_TEST_EXISTS) || g_file_test(path, G_FILE_TEST_IS_SYMLINK);
	}
	if (exist && !ask(w, "Replace existing files?",
			"The folder already has files with the same names.", "_Replace"))
		return;
	Job *j = g_new0(Job, 1);
	j->path = g_strdup(opk_path(v->info->opk));
	j->other = g_steal_pointer(&dest);
	j->inside = opk_node_path(n);
	j->flags = exist ? OPK_EXTRACT_OVERWRITE : 0;
	start_job(v, j, extract_work, extract_done, "Extracting…");
}

static void extract_all_action(GSimpleAction *a, GVariant *p, gpointer w)
{
	Viewer *v = get(w);
	extract_node_to(v, opk_root(v->info->opk));
}

static void extract_action(GSimpleAction *a, GVariant *p, gpointer w)
{
	Viewer *v = get(w);
	OpkNode *n = selected(v);
	if (n)
		extract_node_to(v, n);
}

static void compare_work(GTask *t, gpointer source, gpointer data, GCancellable *cancel)
{
	Job *j = data;
	GError *err = NULL;
	g_autoptr(OpkInfo) a = opk_info_load(j->path, &err);
	g_autoptr(OpkInfo) b = a ? opk_info_load(j->other, &err) : NULL;
	g_autofree char *na = g_filename_display_name(j->path), *nb = g_filename_display_name(j->other);
	j->report = g_string_new(NULL);
	g_string_printf(j->report, "Old: %s\nNew: %s\n\n", na, nb);
	if (b)
		opk_diff(a, b, j->report, cancel, &err);
	if (err)
		g_task_return_error(t, err);
	else
		g_task_return_boolean(t, TRUE);
}

static void compare_done(GObject *source, GAsyncResult *res, gpointer u)
{
	Viewer *v = job_done(source, res);
	Job *j = g_task_get_task_data(G_TASK(res));
	if (!v)
		return;
	gtk_widget_hide(v->bar);
	GtkWidget *w = gtk_window_new(GTK_WINDOW_TOPLEVEL), *scrolled, *t = text_view(&scrolled);
	gtk_window_set_title(GTK_WINDOW(w), "Comparison");
	gtk_window_set_default_size(GTK_WINDOW(w), 640, 420);
	gtk_window_set_transient_for(GTK_WINDOW(w), GTK_WINDOW(v->window));
	gtk_window_set_destroy_with_parent(GTK_WINDOW(w), TRUE);
	gtk_container_add(GTK_CONTAINER(w), scrolled);
	set_text(t, j->report->str);
	gtk_widget_show_all(w);
}

static void compare_action(GSimpleAction *a, GVariant *p, gpointer w)
{
	Viewer *v = get(w);
	g_autofree char *path = choose_path(w, "Compare With a Newer Package",
		GTK_FILE_CHOOSER_ACTION_OPEN, "_Compare", NULL, TRUE);
	if (!path || !v->info)
		return;
	Job *j = g_new0(Job, 1);
	j->path = g_strdup(opk_path(v->info->opk));
	j->other = g_steal_pointer(&path);
	start_job(v, j, compare_work, compare_done, "Comparing…");
}

static void load(Viewer *v, const char *path)
{
	g_autoptr(GError) err = NULL;
	g_autofree char *shown = g_filename_display_basename(path);
	OpkInfo *info = opk_info_load(path, &err);
	if (info) {
		show_info(v, info);
		return;
	}
	g_autofree char *msg = g_strdup_printf("Cannot open %s", shown);
	show_error(GTK_WINDOW(v->window), msg, err->message);
}

static void edited(gpointer window, const char *path)
{
	Viewer *v = get(window);
	load(v, path);
	g_autofree char *shown = g_filename_display_name(path);
	g_autofree char *msg = g_strdup_printf("Saved %s.", shown);
	bar_show(v, GTK_MESSAGE_INFO, msg);
}

static void edit_action(GSimpleAction *a, GVariant *p, gpointer w)
{
	edit_dialog(w, get(w)->info, edited, w);
}

static void close_action(GSimpleAction *a, GVariant *p, gpointer w)
{
	gtk_window_close(w);
}

/* --- window --- */

static gboolean tree_button(GtkWidget *tree, GdkEventButton *e, Viewer *v)
{
	GtkTreePath *path;
	if (e->type != GDK_BUTTON_PRESS || e->button != GDK_BUTTON_SECONDARY || !v->info ||
	    !gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(tree), e->x, e->y, &path, NULL, NULL, NULL))
		return FALSE;
	gtk_tree_selection_select_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), path);
	gtk_tree_path_free(path);
	g_autoptr(GMenu) m = g_menu_new();
	g_menu_append(m, "Extract…", "win.extract");
	GtkWidget *menu = gtk_menu_new_from_model(G_MENU_MODEL(m));
	gtk_menu_attach_to_widget(GTK_MENU(menu), v->window, NULL);
	g_signal_connect(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), NULL);
	gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)e);
	return TRUE;
}

static void dropped(GtkWidget *w, GdkDragContext *c, int x, int y, GtkSelectionData *data,
	guint info, guint time, gpointer u)
{
	g_auto(GStrv) uris = gtk_selection_data_get_uris(data);
	gboolean any = FALSE;
	GtkApplication *app = gtk_window_get_application(GTK_WINDOW(w));
	gtk_drag_finish(c, uris != NULL, FALSE, time);
	for (char **p = uris; p && *p; p++) {
		g_autofree char *path = g_filename_from_uri(*p, NULL, NULL);
		if (!path)
			continue;
		any = TRUE;
		if (g_file_test(path, G_FILE_TEST_IS_DIR))
			library_open(app, path);
		else
			viewer_open(app, GTK_WINDOW(w), path);
	}
	if (!any)
		show_error(GTK_WINDOW(w), "Cannot open what was dropped", "Only files on this computer can be opened.");
}

static void destroyed(GtkWidget *w, Viewer *v)
{
	v->closed = TRUE;
	if (v->job)
		g_cancellable_cancel(v->job);
}

static GtkWidget *add_page(Viewer *v, GtkWidget *child, const char *label)
{
	gtk_notebook_append_page(GTK_NOTEBOOK(v->notebook), child, gtk_label_new(label));
	return child;
}

static Viewer *viewer_new(GtkApplication *app)
{
	static const GActionEntry actions[] = {
		{ "open", open_action }, { "library", library_action }, { "compare", compare_action },
		{ "extract-all", extract_all_action }, { "extract", extract_action },
		{ "edit", edit_action }, { "close", close_action },
	};
	static const GtkTargetEntry target = { "text/uri-list", 0, 0 };
	Viewer *v = g_new0(Viewer, 1);
	GtkWidget *w, *sc;

	v->devices = devices_load();
	v->window = w = gtk_application_window_new(app);
	g_object_set_data_full(G_OBJECT(w), "viewer", v, viewer_free);
	gtk_window_set_title(GTK_WINDOW(w), "Tiny OPK Viewer");
	gtk_window_set_default_size(GTK_WINDOW(w), 820, 540);
	gtk_window_set_icon_name(GTK_WINDOW(w), "package-x-generic");
	g_action_map_add_action_entries(G_ACTION_MAP(w), actions, G_N_ELEMENTS(actions), w);
	g_signal_connect(w, "destroy", G_CALLBACK(destroyed), v);
	gtk_drag_dest_set(w, GTK_DEST_DEFAULT_ALL, &target, 1, GDK_ACTION_COPY);
	g_signal_connect(w, "drag-data-received", G_CALLBACK(dropped), NULL);

	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_container_add(GTK_CONTAINER(w), box);

	v->bar = gtk_info_bar_new();
	v->bar_label = gtk_label_new(NULL);
	gtk_label_set_xalign(GTK_LABEL(v->bar_label), 0);
	gtk_label_set_line_wrap(GTK_LABEL(v->bar_label), TRUE);
	gtk_container_add(GTK_CONTAINER(gtk_info_bar_get_content_area(GTK_INFO_BAR(v->bar))), v->bar_label);
	v->bar_cancel = gtk_info_bar_add_button(GTK_INFO_BAR(v->bar), "_Close", GTK_RESPONSE_CLOSE);
	g_signal_connect(v->bar, "response", G_CALLBACK(bar_response), v);
	gtk_widget_show(v->bar_label);
	gtk_widget_set_no_show_all(v->bar, TRUE);
	gtk_box_pack_start(GTK_BOX(box), v->bar, FALSE, FALSE, 0);

	v->stack = gtk_stack_new();
	gtk_box_pack_start(GTK_BOX(box), v->stack, TRUE, TRUE, 0);

	/* empty window */
	GtkWidget *empty = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	GtkWidget *hint = gtk_label_new("Open an OPK package, or drop one here.");
	GtkWidget *button = gtk_button_new_with_mnemonic("_Open…");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(button), "win.open");
	gtk_widget_set_halign(button, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(empty, GTK_ALIGN_CENTER);
	gtk_container_add(GTK_CONTAINER(empty), hint);
	gtk_container_add(GTK_CONTAINER(empty), button);
	gtk_stack_add_named(GTK_STACK(v->stack), empty, "empty");

	/* file tree */
	GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	gtk_stack_add_named(GTK_STACK(v->stack), paned, "package");
	v->tree = gtk_tree_view_new();
	GtkTreeViewColumn *col = gtk_tree_view_column_new();
	GtkCellRenderer *r = gtk_cell_renderer_pixbuf_new();
	gtk_tree_view_column_set_title(col, "File");
	gtk_tree_view_column_set_expand(col, TRUE);
	gtk_tree_view_column_set_resizable(col, TRUE);
	gtk_tree_view_column_pack_start(col, r, FALSE);
	gtk_tree_view_column_add_attribute(col, r, "icon-name", COL_ICON);
	r = gtk_cell_renderer_text_new();
	g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, NULL);
	gtk_tree_view_column_pack_start(col, r, TRUE);
	gtk_tree_view_column_add_attribute(col, r, "text", COL_NAME);
	gtk_tree_view_append_column(GTK_TREE_VIEW(v->tree), col);
	r = gtk_cell_renderer_text_new();
	g_object_set(r, "xalign", 1.0, NULL);
	gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(v->tree), -1, "Size", r, "text", COL_SIZE, NULL);
	gtk_tree_view_set_search_column(GTK_TREE_VIEW(v->tree), COL_NAME);
	g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(v->tree)), "changed",
		G_CALLBACK(selection_changed), v);
	g_signal_connect(v->tree, "button-press-event", G_CALLBACK(tree_button), v);
	sc = gtk_scrolled_window_new(NULL, NULL);
	gtk_container_add(GTK_CONTAINER(sc), v->tree);
	gtk_paned_pack1(GTK_PANED(paned), sc, FALSE, FALSE);
	gtk_widget_set_size_request(sc, 160, -1);
	gtk_paned_set_position(GTK_PANED(paned), 290);

	/* title */
	GtkWidget *right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_paned_pack2(GTK_PANED(paned), right, TRUE, FALSE);
	GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	GtkWidget *names = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
	gtk_container_set_border_width(GTK_CONTAINER(head), 12);
	gtk_box_pack_start(GTK_BOX(right), head, FALSE, FALSE, 0);
	v->icon = gtk_image_new();
	gtk_container_add(GTK_CONTAINER(head), v->icon);
	gtk_widget_set_valign(names, GTK_ALIGN_CENTER);
	gtk_box_pack_start(GTK_BOX(head), names, TRUE, TRUE, 0);
	v->title = gtk_label_new(NULL);
	v->subtitle = gtk_label_new(NULL);
	GtkWidget *labels[] = { v->title, v->subtitle };
	for (int i = 0; i < 2; i++) {
		gtk_label_set_xalign(GTK_LABEL(labels[i]), 0);
		gtk_label_set_ellipsize(GTK_LABEL(labels[i]), PANGO_ELLIPSIZE_END);
		gtk_label_set_selectable(GTK_LABEL(labels[i]), TRUE);
		gtk_widget_set_can_focus(labels[i], FALSE);
		gtk_container_add(GTK_CONTAINER(names), labels[i]);
	}

	/* pages */
	v->notebook = gtk_notebook_new();
	gtk_box_pack_start(GTK_BOX(right), v->notebook, TRUE, TRUE, 0);
	v->overview = text_view(&sc);
	add_page(v, sc, "Overview");

	v->preview = gtk_stack_new();
	v->text = text_view(&sc);
	gtk_stack_add_named(GTK_STACK(v->preview), sc, "text");
	v->image = gtk_image_new();
	sc = gtk_scrolled_window_new(NULL, NULL);
	gtk_container_add(GTK_CONTAINER(sc), v->image);
	gtk_stack_add_named(GTK_STACK(v->preview), sc, "image");
	add_page(v, v->preview, "Preview");

	GtkWidget *compat = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	v->device = gtk_combo_box_text_new();
	for (guint i = 0; i < v->devices->len; i++)
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(v->device), ((Device *)v->devices->pdata[i])->name);
	gtk_widget_set_margin_start(v->device, 8);
	gtk_widget_set_margin_end(v->device, 8);
	gtk_widget_set_margin_top(v->device, 8);
	g_signal_connect_swapped(v->device, "changed", G_CALLBACK(show_compat), v);
	v->compat = text_view(&sc);
	gtk_box_pack_start(GTK_BOX(compat), v->device, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(compat), sc, TRUE, TRUE, 0);
	add_page(v, compat, "Compatibility");

	v->problems = text_view(&sc);
	add_page(v, sc, "Problems");

	gtk_widget_show_all(box);
	update_actions(v);
	return v;
}

void viewer_open(GtkApplication *app, GtkWindow *target, const char *path)
{
	Viewer *v = target ? get(target) : NULL;
	if (!v || v->info || v->job)
		v = viewer_new(app);
	gtk_window_present(GTK_WINDOW(v->window));
	if (path)
		load(v, path);
}
