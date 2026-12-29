#include "win.h"
#include <shellapi.h>

#include <string.h>

#define CLASS L"OpkViewer"
#define TEXT_CLASS L"OpkReport"
#define MAX_IMAGE (32 * 1024 * 1024)

enum { ICO_FOLDER, ICO_FILE, ICO_PROGRAM, ICO_LINK, N_ICONS };
enum { PAGE_OVERVIEW, PAGE_PREVIEW, PAGE_COMPAT, PAGE_PROBLEMS, N_PAGES };
enum { ID_TREE = 1000, ID_TABS, ID_DEVICE, ID_STATUS, ID_CANCEL, ID_OPEN, ID_OTHER };

typedef struct {
	Ui ui;
	HWND window, tree, tabs, status, cancel;
	HWND icon, title, subtitle, hint, open;
	HWND overview, text, image, device, compat, problems;
	OpkInfo *info;
	GPtrArray *devices;
	Job *job;
	int split;            /* width of the tree at 96 dpi */
	gboolean loading, picture;
} Viewer;

static Viewer *get(HWND w)
{
	return (Viewer *)GetWindowLongPtrW(w, GWLP_USERDATA);
}

static OpkNode *selected(Viewer *v)
{
	TVITEMW it = { .mask = TVIF_PARAM, .hItem = TreeView_GetSelection(v->tree) };
	return v->info && it.hItem && SendMessageW(v->tree, TVM_GETITEMW, 0, (LPARAM)&it) ? (OpkNode *)it.lParam : NULL;
}

static gboolean allowed(Viewer *v, int cmd)
{
	switch (cmd) {
	case CMD_EXTRACT_ALL: case CMD_COMPARE: return v->info && !v->job;
	case CMD_EXTRACT: return v->info && !v->job && selected(v);
	case CMD_EDIT: return v->info && !v->job && v->info->apps->len;
	}
	return TRUE;
}

static void update_actions(Viewer *v)
{
	for (int c = CMD_EXTRACT_ALL; c <= CMD_EDIT; c++)
		EnableMenuItem(GetMenu(v->window), c, MF_BYCOMMAND | (allowed(v, c) ? MF_ENABLED : MF_GRAYED));
}

static void set_status(Viewer *v, const char *text)
{
	g_autofree wchar_t *w = glite_wide(text);
	SendMessageW(v->status, SB_SETTEXTW, 0, (LPARAM)w);
}

/* --- layout --- */

static void show(HWND w, gboolean on)
{
	ShowWindow(w, on ? SW_SHOWNA : SW_HIDE);
}

static void layout(Viewer *v)
{
	RECT r, s;
	GetClientRect(v->window, &r);
	SendMessageW(v->status, WM_SIZE, 0, 0);
	GetClientRect(v->status, &s);
	int px = ui_px(&v->ui, 1), pad = ui_px(&v->ui, 8), line = ui_px(&v->ui, 26);
	int w = r.right, h = r.bottom - s.bottom;
	gboolean on = v->info != NULL;
	int page = TabCtrl_GetCurSel(v->tabs);

	int cw = ui_px(&v->ui, 80);
	ui_move(v->cancel, w - cw - ui_px(&v->ui, 20), h + px, cw, s.bottom - px);
	show(v->cancel, v->job != NULL);

	HWND empty[] = { v->hint, v->open }, full[] = { v->tree, v->icon, v->title, v->subtitle, v->tabs };
	ui_move(v->hint, 0, h / 2 - line, w, line);
	ui_move(v->open, (w - ui_px(&v->ui, 90)) / 2, h / 2 + pad, ui_px(&v->ui, 90), line);
	for (gsize i = 0; i < G_N_ELEMENTS(empty); i++)
		show(empty[i], !on);
	for (gsize i = 0; i < G_N_ELEMENTS(full); i++)
		show(full[i], on);

	int gap = ui_px(&v->ui, 5), icon = ui_px(&v->ui, 64);
	int left = CLAMP(ui_px(&v->ui, v->split), ui_px(&v->ui, 100), MAX(ui_px(&v->ui, 100), w - ui_px(&v->ui, 200)));
	int x = left + gap;
	ui_move(v->tree, 0, 0, left, h);
	ui_move(v->icon, x + pad, pad, icon, icon);
	int tx = x + icon + 2 * pad;
	ui_move(v->title, tx, pad + ui_px(&v->ui, 8), w - tx - pad, ui_px(&v->ui, 24));
	ui_move(v->subtitle, tx, pad + ui_px(&v->ui, 36), w - tx - pad, ui_px(&v->ui, 20));
	int top = icon + 2 * pad;
	ui_move(v->tabs, x, top, w - x, h - top);

	RECT p = { x, top, w, h };
	TabCtrl_AdjustRect(v->tabs, FALSE, &p);
	int pw = p.right - p.left, ph = p.bottom - p.top;
	ui_move(v->overview, p.left, p.top, pw, ph);
	ui_move(v->text, p.left, p.top, pw, ph);
	ui_move(v->image, p.left, p.top, pw, ph);
	ui_move(v->problems, p.left, p.top, pw, ph);
	ui_move(v->device, p.left + pad, p.top + pad, pw - 2 * pad, ui_px(&v->ui, 300));
	ui_move(v->compat, p.left, p.top + line + 2 * pad, pw, ph - line - 2 * pad);
	show(v->overview, on && page == PAGE_OVERVIEW);
	show(v->text, on && page == PAGE_PREVIEW && !v->picture);
	show(v->image, on && page == PAGE_PREVIEW && v->picture);
	show(v->device, on && page == PAGE_COMPAT);
	show(v->compat, on && page == PAGE_COMPAT);
	show(v->problems, on && page == PAGE_PROBLEMS);
}

static void set_page(Viewer *v, int page)
{
	TabCtrl_SetCurSel(v->tabs, page);
	layout(v);
}

/* --- background jobs --- */

typedef struct {
	char *path, *other, *inside;
	OpkExtractFlags flags;
	guint skipped;
	GString *report;
} Task;

static void task_free(Task *t)
{
	g_free(t->path);
	g_free(t->other);
	g_free(t->inside);
	if (t->report)
		g_string_free(t->report, TRUE);
	g_free(t);
}

static void start_job(Viewer *v, Task *t, gboolean (*work)(Job *, GError **),
	void (*done)(Job *, gboolean, GError *), const char *what)
{
	v->job = job_start(v, t, work, done);
	set_status(v, what);
	update_actions(v);
	layout(v);
}

/* Returns the viewer if the job succeeded and the window is still there. */
static Viewer *job_done(Job *j, gboolean ok, GError *err)
{
	Viewer *v = j->owner;
	if (!v)
		return NULL;
	v->job = NULL;
	update_actions(v);
	layout(v);
	if (ok)
		return v;
	set_status(v, err->message);
	if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED))
		show_error(v->window, "That did not work.", err->message);
	return NULL;
}

/* --- showing a package --- */

static HIMAGELIST tree_icons(void)
{
	static HIMAGELIST list;
	static const SHSTOCKICONID ids[N_ICONS] = { SIID_FOLDER, SIID_DOCNOASSOC, SIID_APPLICATION, SIID_LINK };
	if (list)
		return list;
	list = ImageList_Create(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), ILC_COLOR32 | ILC_MASK, N_ICONS, 0);
	for (int i = 0; i < N_ICONS; i++) {
		SHSTOCKICONINFO info = { sizeof info };
		if (FAILED(SHGetStockIconInfo(ids[i], SHGSI_ICON | SHGSI_SMALLICON, &info)) || !info.hIcon)
			info.hIcon = CopyIcon(LoadIconW(NULL, IDI_APPLICATION));
		ImageList_AddIcon(list, info.hIcon);
		DestroyIcon(info.hIcon);
	}
	return list;
}

static void fill_tree(HWND tree, HTREEITEM parent, OpkNode *dir)
{
	for (int folders = 1; folders >= 0; folders--) {
		for (guint i = 0; i < dir->children->len; i++) {
			OpkNode *n = dir->children->pdata[i];
			if ((n->children != NULL) != folders)
				continue;
			g_autofree char *name = g_filename_display_name(n->name);
			g_autofree char *size = S_ISREG(n->mode) ? size_text(n->size) : NULL;
			g_autofree char *label = size ? g_strdup_printf("%s  (%s)", name, size) : g_strdup(name);
			g_autofree wchar_t *w = glite_wide(label);
			int icon = n->children ? ICO_FOLDER : n->target ? ICO_LINK : n->mode & 0111 ? ICO_PROGRAM : ICO_FILE;
			TVINSERTSTRUCTW ins = { parent, TVI_LAST, { .itemex = {
				.mask = TVIF_TEXT | TVIF_PARAM | TVIF_IMAGE | TVIF_SELECTEDIMAGE, .pszText = w,
				.lParam = (LPARAM)n, .iImage = icon, .iSelectedImage = icon } } };
			HTREEITEM it = (HTREEITEM)SendMessageW(tree, TVM_INSERTITEMW, 0, (LPARAM)&ins);
			if (n->children)
				fill_tree(tree, it, n);
		}
	}
}

static void show_compat(Viewer *v)
{
	int i = ComboBox_GetCurSel(v->device);
	if (!v->info || i < 0)
		return;
	g_autofree char *text = compat_text(v->devices->pdata[i], v->info);
	set_text(v->compat, text);
}

static void show_icon(Viewer *v)
{
	OpkNode *icon = v->info ? opk_info_icon(v->info) : NULL;
	g_autoptr(GBytes) data = icon ? opk_read(v->info->opk, icon, MAX_IMAGE, NULL) : NULL;
	int size = ui_px(&v->ui, 64);
	image_set(v->icon, data ? load_bitmap(data, size, size) : NULL);
}

static void show_info(Viewer *v, OpkInfo *info)
{
	g_autofree char *title = opk_info_title(info);
	g_autofree char *platforms = opk_info_platforms(info);
	g_autofree char *base = g_filename_display_basename(opk_path(info->opk));
	OpkApp *app = info->apps->len ? info->apps->pdata[0] : NULL;

	v->loading = TRUE;
	SendMessageW(v->tree, WM_SETREDRAW, FALSE, 0);
	TreeView_DeleteAllItems(v->tree);
	opk_info_free(v->info);
	v->info = info;
	fill_tree(v->tree, TVI_ROOT, opk_root(info->opk));
	SendMessageW(v->tree, WM_SETREDRAW, TRUE, 0);

	g_autofree char *caption = g_strdup_printf("%s - Tiny OPK Viewer", base);
	set_text(v->window, caption);
	set_text(v->title, title);
	g_autofree char *sub = g_strjoin(" · ", platforms ? platforms : "no platform",
		app && app->comment ? app->comment : NULL, NULL);
	set_text(v->subtitle, sub);
	show_icon(v);

	g_autoptr(GString) s = g_string_new(NULL);
	report_text(info, s);
	set_text(v->overview, s->str);

	guint count, i = 0;
	g_autofree char *problems = problems_text(info, &count);
	set_text(v->problems, problems);
	g_autofree char *tab = count ? g_strdup_printf("Problems (%u)", count) : g_strdup("Problems");
	g_autofree wchar_t *wtab = glite_wide(tab);
	SendMessageW(v->tabs, TCM_SETITEMW, PAGE_PROBLEMS, (LPARAM)&(TCITEMW){ .mask = TCIF_TEXT, .pszText = wtab });

	Device *guess = device_guess(v->devices, info);
	if (guess)
		g_ptr_array_find(v->devices, guess, &i);
	ComboBox_SetCurSel(v->device, i);
	show_compat(v);

	image_set(v->image, NULL);
	v->picture = FALSE;
	set_text(v->text, "Select a file to see its contents.");
	set_page(v, PAGE_OVERVIEW);
	/* not the tree: it would select its first item */
	v->ui.focus = v->tabs;
	if (GetForegroundWindow() == v->window)
		SetFocus(v->tabs);
	TreeView_SelectItem(v->tree, NULL);
	v->loading = FALSE;
	set_status(v, "");
	update_actions(v);
}

static void selection_changed(Viewer *v)
{
	OpkNode *n = selected(v);
	update_actions(v);
	if (v->loading || !n)
		return;
	Preview *p = preview_load(v->info, n);
	HBITMAP b = p->image ? load_bitmap(p->image, 0, ui_px(&v->ui, 256)) : NULL;
	v->picture = b != NULL;
	image_set(v->image, b);
	set_text(v->text, p->text);
	preview_free(p);
	set_page(v, PAGE_PREVIEW);
}

/* --- actions --- */

static gboolean extract_work(Job *j, GError **error)
{
	Task *t = j->data;
	g_autoptr(Opk) opk = opk_open(t->path, error);
	OpkNode *n = opk ? opk_lookup(opk, t->inside) : NULL;
	if (opk && !n)
		g_set_error_literal(error, OPK_ERROR, OPK_ERROR_READ, "The package has changed, open it again.");
	return n && opk_extract(opk, n, t->other, t->flags, &t->skipped, j->cancel, error);
}

static void extract_done(Job *j, gboolean ok, GError *err)
{
	Task *t = j->data;
	Viewer *v = job_done(j, ok, err);
	if (v) {
		g_autofree char *msg = t->skipped ?
			g_strdup_printf("Extracted to %s. Skipped %u links or special files.", t->other, t->skipped) :
			g_strdup_printf("Extracted to %s.", t->other);
		set_status(v, msg);
	}
	task_free(t);
}

static void extract_node_to(Viewer *v, OpkNode *n)
{
	char *dest = choose_path(v->window, CHOOSE_FOLDER, "Extract To", "Extract", NULL);
	if (!dest)
		return;
	gboolean exist = extract_would_replace(n, dest);
	if (exist && !ask(v->window, "Replace existing files?", "The folder already has files with the same names.")) {
		g_free(dest);
		return;
	}
	Task *t = g_new0(Task, 1);
	t->path = g_strdup(opk_path(v->info->opk));
	t->other = dest;
	t->inside = opk_node_path(n);
	t->flags = exist ? OPK_EXTRACT_OVERWRITE : 0;
	start_job(v, t, extract_work, extract_done, "Extracting…");
}

static LRESULT CALLBACK report_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	Ui *ui = (Ui *)GetWindowLongPtrW(w, GWLP_USERDATA);
	LRESULT result;
	if (msg == WM_CREATE) {
		ui = g_new0(Ui, 1);
		SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)ui);
		ui_init(ui, w);
		ui->focus = text_view(ui, w, ID_OTHER);
		ShowWindow(ui->focus, SW_SHOW);
		app_window_opened();
		return 0;
	}
	if (!ui)
		return DefWindowProcW(w, msg, wp, lp);
	switch (msg) {
	case WM_SIZE:
		ui_move(GetDlgItem(w, ID_OTHER), 0, 0, LOWORD(lp), HIWORD(lp));
		return 0;
	case WM_DPICHANGED:
		ui_dpi_changed(ui, w, wp, lp);
		set_mono(ui, GetDlgItem(w, ID_OTHER));
		return 0;
	case WM_COMMAND:
		if (LOWORD(wp) == IDCANCEL || LOWORD(wp) == CMD_CLOSE)
			DestroyWindow(w);
		else if (LOWORD(wp) == CMD_QUIT)
			app_quit();
		return 0;
	case WM_NCDESTROY:
		SetWindowLongPtrW(w, GWLP_USERDATA, 0);
		ui_free(ui);
		g_free(ui);
		app_window_closed();
		return 0;
	}
	return ui_message(ui, w, msg, wp, lp, &result) ? result : DefWindowProcW(w, msg, wp, lp);
}

static gboolean compare_work(Job *j, GError **error)
{
	Task *t = j->data;
	GError *err = NULL;
	g_autoptr(OpkInfo) a = opk_info_load(t->path, &err);
	g_autoptr(OpkInfo) b = a ? opk_info_load(t->other, &err) : NULL;
	t->report = g_string_new(NULL);
	g_string_append_printf(t->report, "Old: %s\nNew: %s\n\n", t->path, t->other);
	if (b)
		opk_diff(a, b, t->report, j->cancel, &err);
	if (err)
		g_propagate_error(error, err);
	return !err;
}

static void compare_done(Job *j, gboolean ok, GError *err)
{
	Task *t = j->data;
	Viewer *v = job_done(j, ok, err);
	if (v) {
		set_status(v, "");
		HWND w = CreateWindowExW(0, TEXT_CLASS, L"Comparison", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, 0,
			ui_px(&v->ui, 640), ui_px(&v->ui, 420), v->window, NULL, app_instance, NULL);
		set_text(GetDlgItem(w, ID_OTHER), t->report->str);
		ShowWindow(w, SW_SHOW);
	}
	task_free(t);
}

static void compare(Viewer *v)
{
	char *path = choose_path(v->window, CHOOSE_OPK, "Compare With a Newer Package", "Compare", NULL);
	if (!path)
		return;
	Task *t = g_new0(Task, 1);
	t->path = g_strdup(opk_path(v->info->opk));
	t->other = path;
	start_job(v, t, compare_work, compare_done, "Comparing…");
}

static void load(Viewer *v, const char *path)
{
	g_autoptr(GError) err = NULL;
	OpkInfo *info = opk_info_load(path, &err);
	if (info) {
		show_info(v, info);
		return;
	}
	g_autofree char *shown = g_filename_display_basename(path);
	g_autofree char *msg = g_strdup_printf("Cannot open %s", shown);
	show_error(v->window, msg, err->message);
}

static void edited(HWND w, const char *path)
{
	g_autofree char *msg = g_strdup_printf("Saved %s.", path);
	load(get(w), path);
	set_status(get(w), msg);
}

static void command(Viewer *v, int cmd)
{
	g_autofree char *path = NULL;
	if (!allowed(v, cmd))
		return;
	switch (cmd) {
	case ID_OPEN:
	case CMD_OPEN:
		if ((path = choose_path(v->window, CHOOSE_OPK, "Open a Package", "Open", NULL)))
			app_open(v->window, path);
		break;
	case CMD_LIBRARY:
		if ((path = choose_path(v->window, CHOOSE_FOLDER, "Open a Folder of Packages", "Open", NULL)))
			library_open(path);
		break;
	case CMD_CLOSE: PostMessageW(v->window, WM_CLOSE, 0, 0); break;
	case CMD_QUIT: app_quit(); break;
	case CMD_EXTRACT_ALL: extract_node_to(v, opk_root(v->info->opk)); break;
	case CMD_EXTRACT: extract_node_to(v, selected(v)); break;
	case CMD_COMPARE: compare(v); break;
	case CMD_EDIT: edit_dialog(v->window, v->info, edited); break;
	case CMD_ABOUT: app_about(v->window); break;
	case IDOK: /* Enter */
		if (GetFocus() == v->open)
			command(v, CMD_OPEN);
		break;
	case IDCANCEL: /* Escape */
	case ID_CANCEL:
		if (v->job)
			g_cancellable_cancel(v->job->cancel);
		break;
	}
}

/* --- window --- */

static void create(Viewer *v)
{
	static const wchar_t *const pages[N_PAGES] = { L"Overview", L"Preview", L"Compatibility", L"Problems" };
	HWND w = v->window;
	Ui *ui = &v->ui;
	ui_init(ui, w);
	v->split = 270;
	v->devices = devices_load();
	/* in the order of the Tab key */
	v->hint = ui_add(ui, w, L"STATIC", "Open an OPK package, or drop one here.", SS_CENTER, 0, ID_OTHER);
	v->open = ui_add(ui, w, L"BUTTON", "&Open…", WS_TABSTOP, 0, ID_OPEN);
	v->tree = ui_add(ui, w, WC_TREEVIEWW, "Files", WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT |
		TVS_SHOWSELALWAYS, WS_EX_CLIENTEDGE, ID_TREE);
	TreeView_SetImageList(v->tree, tree_icons(), TVSIL_NORMAL);
	v->icon = ui_add(ui, w, IMAGE_CLASS, NULL, 0, 0, ID_OTHER);
	v->title = ui_add(ui, w, L"STATIC", NULL, SS_NOPREFIX | SS_ENDELLIPSIS, 0, ID_OTHER);
	SendMessageW(v->title, WM_SETFONT, (WPARAM)ui->bold, FALSE);
	v->subtitle = ui_add(ui, w, L"STATIC", NULL, SS_NOPREFIX | SS_ENDELLIPSIS, 0, ID_OTHER);
	v->tabs = ui_add(ui, w, WC_TABCONTROLW, NULL, WS_TABSTOP, 0, ID_TABS);
	for (int i = 0; i < N_PAGES; i++)
		SendMessageW(v->tabs, TCM_INSERTITEMW, i, (LPARAM)&(TCITEMW){ .mask = TCIF_TEXT, .pszText = (wchar_t *)pages[i] });
	v->overview = text_view(ui, w, ID_OTHER);
	v->text = text_view(ui, w, ID_OTHER);
	v->image = ui_add(ui, w, IMAGE_CLASS, NULL, WS_TABSTOP | WS_HSCROLL | WS_VSCROLL, 0, ID_OTHER);
	v->device = ui_add(ui, w, L"COMBOBOX", NULL, WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, ID_DEVICE);
	for (guint i = 0; i < v->devices->len; i++) {
		g_autofree wchar_t *name = glite_wide(((Device *)v->devices->pdata[i])->name);
		SendMessageW(v->device, CB_ADDSTRING, 0, (LPARAM)name);
	}
	v->compat = text_view(ui, w, ID_OTHER);
	v->problems = text_view(ui, w, ID_OTHER);
	v->cancel = ui_add(ui, w, L"BUTTON", "Cancel", WS_TABSTOP, 0, ID_CANCEL);
	v->status = ui_add(ui, w, STATUSCLASSNAMEW, NULL, WS_VISIBLE | SBARS_SIZEGRIP, 0, ID_STATUS);
	/* pages lie on top of the tabs, and the button on the status bar */
	SetWindowPos(v->status, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
	SetWindowPos(v->tabs, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
	SetWindowPos(v->tree, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
	v->ui.focus = v->open;
	DragAcceptFiles(w, TRUE);
	SetWindowPos(w, NULL, 0, 0, ui_px(ui, 820), ui_px(ui, 540), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	update_actions(v);
	layout(v);
}

static gboolean over_splitter(Viewer *v, int x)
{
	RECT r;
	GetClientRect(v->tree, &r);
	MapWindowPoints(v->tree, v->window, (POINT *)&r, 2);
	return v->info && x >= r.right - 1 && x <= r.right + ui_px(&v->ui, 6);
}

static void tree_menu(Viewer *v, int x, int y)
{
	HTREEITEM it = TreeView_GetSelection(v->tree);
	if (!it)
		return;
	if (x == -1) { /* from the keyboard */
		RECT r;
		TreeView_GetItemRect(v->tree, it, &r, TRUE);
		MapWindowPoints(v->tree, NULL, (POINT *)&r, 2);
		x = r.left;
		y = r.bottom;
	}
	HMENU m = CreatePopupMenu();
	AppendMenuW(m, allowed(v, CMD_EXTRACT) ? MF_STRING : MF_STRING | MF_GRAYED, CMD_EXTRACT, L"&Extract…");
	TrackPopupMenu(m, TPM_RIGHTBUTTON, x, y, 0, v->window, NULL);
	DestroyMenu(m);
}

static LRESULT notify(Viewer *v, NMHDR *n)
{
	if (n->hwndFrom == v->tree && n->code == TVN_SELCHANGEDW) {
		if (!v->loading)
			selection_changed(v);
	} else if (n->hwndFrom == v->tree && n->code == NM_RCLICK) {
		TVHITTESTINFO h = { 0 };
		GetCursorPos(&h.pt);
		ScreenToClient(v->tree, &h.pt);
		if (TreeView_HitTest(v->tree, &h)) {
			TreeView_SelectItem(v->tree, h.hItem);
			ClientToScreen(v->tree, &h.pt);
			tree_menu(v, h.pt.x, h.pt.y);
		}
		return 1;
	} else if (n->hwndFrom == v->tabs && n->code == TCN_SELCHANGE) {
		layout(v);
	}
	return 0;
}

static LRESULT CALLBACK viewer_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	Viewer *v = get(w);
	LRESULT result;
	if (msg == WM_CREATE) {
		v = g_new0(Viewer, 1);
		v->window = w;
		SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)v);
		create(v);
		app_window_opened();
		return 0;
	}
	if (!v)
		return DefWindowProcW(w, msg, wp, lp);
	switch (msg) {
	case WM_SIZE:
		if (wp != SIZE_MINIMIZED)
			layout(v);
		return 0;
	case WM_GETMINMAXINFO:
		((MINMAXINFO *)lp)->ptMinTrackSize = (POINT){ ui_px(&v->ui, 420), ui_px(&v->ui, 280) };
		return 0;
	case WM_COMMAND:
		if ((HWND)lp == v->device && HIWORD(wp) == CBN_SELCHANGE)
			show_compat(v);
		else if (!lp || HIWORD(wp) == BN_CLICKED)
			command(v, LOWORD(wp));
		return 0;
	case WM_NOTIFY:
		return notify(v, (NMHDR *)lp);
	case WM_CONTEXTMENU:
		if ((HWND)wp == v->tree)
			tree_menu(v, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
		return 0;
	case WM_DROPFILES:
		app_dropped(w, (HDROP)wp);
		return 0;
	case WM_SETCURSOR: {
		POINT p;
		GetCursorPos(&p);
		ScreenToClient(w, &p);
		if ((HWND)wp != w || LOWORD(lp) != HTCLIENT || !over_splitter(v, p.x))
			break;
		SetCursor(LoadCursorW(NULL, IDC_SIZEWE));
		return TRUE;
	}
	case WM_LBUTTONDOWN:
		if (over_splitter(v, GET_X_LPARAM(lp)))
			SetCapture(w);
		return 0;
	case WM_MOUSEMOVE:
		if (GetCapture() == w) {
			RECT r;
			GetClientRect(w, &r);
			v->split = MulDiv(CLAMP(GET_X_LPARAM(lp), 0, r.right), 96, v->ui.dpi);
			layout(v);
		}
		return 0;
	case WM_LBUTTONUP:
		if (GetCapture() == w)
			ReleaseCapture();
		return 0;
	case WM_DPICHANGED: {
		ui_dpi_changed(&v->ui, w, wp, lp);
		HWND views[] = { v->overview, v->text, v->compat, v->problems };
		for (gsize i = 0; i < G_N_ELEMENTS(views); i++)
			set_mono(&v->ui, views[i]);
		show_icon(v);
		layout(v);
		return 0;
	}
	case WM_CLOSE:
		if (IsWindowEnabled(w)) /* else a dialog is open */
			DestroyWindow(w);
		return 0;
	case WM_DESTROY:
		job_abandon(&v->job);
		v->loading = TRUE;
		return 0;
	case WM_NCDESTROY:
		SetWindowLongPtrW(w, GWLP_USERDATA, 0);
		opk_info_free(v->info);
		g_ptr_array_unref(v->devices);
		ui_free(&v->ui);
		g_free(v);
		app_window_closed();
		return 0;
	}
	return ui_message(&v->ui, w, msg, wp, lp, &result) ? result : DefWindowProcW(w, msg, wp, lp);
}

void viewer_register(void)
{
	WNDCLASSEXW c = { .cbSize = sizeof c, .lpfnWndProc = viewer_proc, .hInstance = app_instance,
		.hIcon = LoadIconW(app_instance, MAKEINTRESOURCEW(ID_ICON)), .hCursor = LoadCursorW(NULL, IDC_ARROW),
		.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1), .lpszMenuName = MAKEINTRESOURCEW(ID_MENU), .lpszClassName = CLASS };
	RegisterClassExW(&c);
	c.lpfnWndProc = report_proc;
	c.lpszMenuName = NULL;
	c.lpszClassName = TEXT_CLASS;
	RegisterClassExW(&c);
}

void viewer_open(HWND target, const char *path)
{
	wchar_t class[32] = L"";
	if (target)
		GetClassNameW(target, class, G_N_ELEMENTS(class));
	Viewer *v = !wcscmp(class, CLASS) ? get(target) : NULL;
	if (!v || v->info || v->job || !IsWindowEnabled(target)) {
		HWND w = CreateWindowExW(0, CLASS, L"Tiny OPK Viewer", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
			CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, app_instance, NULL);
		v = get(w);
		ShowWindow(w, SW_SHOWNORMAL);
	}
	SetForegroundWindow(v->window);
	if (path)
		load(v, path);
}
