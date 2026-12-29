#include "win.h"

#include <string.h>

#define CLASS L"OpkLibrary"

enum { ID_LIST = 1000, ID_FOLDER, ID_RESCAN, ID_SEARCH, ID_DUPS, ID_STATUS };
enum { COL_TITLE, COL_PLATFORMS, COL_CATEGORIES, COL_SIZE, COL_FILE, COL_NOTES, N_COLS };

typedef struct {
	LibraryItem *item;
	char *text[N_COLS];
	int icon;             /* in the image list, I_IMAGENONE, or -1: not loaded yet */
} Row;

typedef struct {
	Ui ui;
	HWND window, folder, again, search, dups, status, list;
	HIMAGELIST icons;
	GPtrArray *items, *rows, *shown; /* shown: filtered and sorted */
	Job *job;
	char *dir;
	int sort;
	gboolean down;
} Library;

static void row_free(void *p)
{
	Row *r = p;
	for (int i = 0; i < N_COLS; i++)
		g_free(r->text[i]);
	g_free(r);
}

static void clear(Library *l)
{
	ListView_SetItemCountEx(l->list, 0, 0);
	g_clear_pointer(&l->shown, g_ptr_array_unref);
	g_clear_pointer(&l->rows, g_ptr_array_unref);
	g_clear_pointer(&l->items, g_ptr_array_unref);
	ImageList_SetImageCount(l->icons, 0);
}

/* --- rows --- */

static Library *sorting; /* the comparison function has no argument for it */

static int compare_rows(const void *a, const void *b)
{
	const Row *x = *(Row *const *)a, *y = *(Row *const *)b;
	int c = sorting->sort;
	int r = c == COL_SIZE ? (x->item->size > y->item->size) - (x->item->size < y->item->size) :
		g_utf8_collate(x->text[c] ? x->text[c] : "", y->text[c] ? y->text[c] : "");
	return r ? (sorting->down ? -r : r) : strcmp(x->item->path, y->item->path);
}

static void refilter(Library *l)
{
	if (!l->items)
		return;
	g_autofree char *query = get_text(l->search);
	gboolean dups = Button_GetCheck(l->dups) == BST_CHECKED;
	g_clear_pointer(&l->shown, g_ptr_array_unref);
	l->shown = g_ptr_array_new();
	for (guint i = 0; i < l->rows->len; i++) {
		Row *r = l->rows->pdata[i];
		if ((!dups || r->item->same_file || r->item->same_app) && library_item_matches(r->item, query))
			g_ptr_array_add(l->shown, r);
	}
	sorting = l;
	g_ptr_array_sort(l->shown, compare_rows);
	ListView_SetItemState(l->list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
	ListView_SetItemCountEx(l->list, l->shown->len, 0);
	InvalidateRect(l->list, NULL, TRUE);
	g_autofree char *s = g_strdup_printf("%u of %u packages", l->shown->len, l->items->len);
	set_text(l->status, s);
}

static int row_icon(Library *l, Row *r)
{
	if (r->icon != -1)
		return r->icon;
	r->icon = I_IMAGENONE;
	int size, h;
	ImageList_GetIconSize(l->icons, &size, &h);
	HBITMAP b = r->item->icon ? load_bitmap(r->item->icon, size, size) : NULL;
	BITMAP d;
	if (!b || !GetObjectW(b, sizeof d, &d))
		return r->icon;
	/* image lists want one size */
	BITMAPINFO bi = { .bmiHeader = { sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB } };
	void *bits;
	HBITMAP square = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
	if (square) {
		int x = (size - d.bmWidth) / 2, y = (size - d.bmHeight) / 2;
		for (int i = 0; i < d.bmHeight; i++)
			memcpy((guint32 *)bits + (i + y) * size + x, (guint32 *)d.bmBits + i * d.bmWidth, d.bmWidth * 4);
		int n = ImageList_Add(l->icons, square, NULL);
		r->icon = n < 0 ? I_IMAGENONE : n;
		DeleteObject(square);
	}
	DeleteObject(b);
	return r->icon;
}

static void fill_cell(Library *l, NMLVDISPINFOW *d)
{
	static wchar_t *text; /* valid until the next call, which is enough */
	if (!l->shown || d->item.iItem < 0 || (guint)d->item.iItem >= l->shown->len)
		return;
	Row *r = l->shown->pdata[d->item.iItem];
	if (d->item.mask & LVIF_TEXT) {
		g_free(text);
		text = glite_wide(r->text[d->item.iSubItem] ? r->text[d->item.iSubItem] : "");
		d->item.pszText = text;
	}
	if (d->item.mask & LVIF_IMAGE && !d->item.iSubItem)
		d->item.iImage = row_icon(l, r);
}

/* --- scanning --- */

typedef struct { char *dir; GPtrArray *items; } Scan;

static gboolean scan_work(Job *j, GError **error)
{
	Scan *s = j->data;
	s->items = library_scan(s->dir, j->cancel, error);
	return s->items != NULL;
}

static void scan_done(Job *j, gboolean ok, GError *err)
{
	Library *l = j->owner;
	Scan *s = j->data;
	if (l) {
		l->job = NULL;
		if (ok) {
			gsize skip = strlen(l->dir) + (g_str_has_suffix(l->dir, "\\") ? 0 : 1);
			l->items = g_steal_pointer(&s->items);
			l->rows = g_ptr_array_new_with_free_func(row_free);
			for (guint i = 0; i < l->items->len; i++) {
				LibraryItem *it = l->items->pdata[i];
				Row *r = g_new0(Row, 1);
				*r = (Row){ it, { g_strdup(it->title), g_strdup(it->platforms), g_strdup(it->categories),
					it->error ? NULL : size_text(it->size),
					g_strdup(g_str_has_prefix(it->path, l->dir) ? it->path + skip : it->path),
					library_item_note(it) }, -1 };
				g_ptr_array_add(l->rows, r);
			}
			refilter(l);
		} else {
			set_text(l->status, "The folder cannot be read.");
			show_error(l->window, "Cannot read the folder", err->message);
		}
	}
	if (s->items)
		g_ptr_array_unref(s->items);
	g_free(s->dir);
	g_free(s);
}

static void scan(Library *l, const char *dir)
{
	char *copy = g_strdup(dir); /* dir may be l->dir */
	job_abandon(&l->job);
	clear(l);
	g_free(l->dir);
	l->dir = copy;
	g_autofree char *caption = g_strdup_printf("%s - Tiny OPK Viewer", copy);
	set_text(l->window, caption);
	set_text(l->status, "Reading packages…");
	Scan *s = g_new0(Scan, 1);
	s->dir = g_strdup(copy);
	l->job = job_start(l, s, scan_work, scan_done);
}

/* --- window --- */

static void layout(Library *l)
{
	RECT r;
	GetClientRect(l->window, &r);
	Ui *ui = &l->ui;
	int pad = ui_px(ui, 8), h = ui_px(ui, 26), x = pad, right = r.right - pad;
	int bw = ui_px(ui, 80), dw = ui_text_width(ui, "Only duplicates") + ui_px(ui, 28);
	int sw = ui_text_width(ui, "00000 of 00000 packages");
	int text = ui_px(ui, 18);
	ui_move(l->folder, x, pad, bw, h);
	x += bw + pad;
	ui_move(l->again, x, pad, bw, h);
	x += bw + pad;
	right -= sw;
	ui_move(l->status, right, pad + (h - text) / 2, sw, text);
	right -= dw + pad;
	ui_move(l->dups, right, pad, dw, h);
	ui_move(l->search, x, pad + ui_px(ui, 1), right - pad - x, h - ui_px(ui, 2));
	ui_move(l->list, 0, h + 2 * pad, r.right, r.bottom - h - 2 * pad);
}

static void new_icons(Library *l)
{
	int size = ui_px(&l->ui, 32);
	HIMAGELIST old = l->icons;
	l->icons = ImageList_Create(size, size, ILC_COLOR32, 16, 64);
	ListView_SetImageList(l->list, l->icons, LVSIL_SMALL);
	if (old)
		ImageList_Destroy(old);
	for (guint i = 0; l->rows && i < l->rows->len; i++)
		((Row *)l->rows->pdata[i])->icon = -1;
}

static void show_sorting(Library *l)
{
	HWND head = ListView_GetHeader(l->list);
	for (int i = 0; i < N_COLS; i++) {
		HDITEMW h = { .mask = HDI_FORMAT };
		SendMessageW(head, HDM_GETITEMW, i, (LPARAM)&h);
		h.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
		if (i == l->sort)
			h.fmt |= l->down ? HDF_SORTDOWN : HDF_SORTUP;
		SendMessageW(head, HDM_SETITEMW, i, (LPARAM)&h);
	}
}

static void create(Library *l)
{
	static const struct { const wchar_t *title; int width; } cols[N_COLS] = {
		{ L"Title", 240 }, { L"Platform", 90 }, { L"Categories", 110 }, { L"Size", 80 }, { L"File", 220 }, { L"Notes", 190 } };
	HWND w = l->window;
	Ui *ui = &l->ui;
	ui_init(ui, w);
	l->folder = ui_add(ui, w, L"BUTTON", "&Folder…", WS_VISIBLE | WS_TABSTOP, 0, ID_FOLDER);
	l->again = ui_add(ui, w, L"BUTTON", "&Rescan", WS_VISIBLE | WS_TABSTOP, 0, ID_RESCAN);
	l->search = ui_add(ui, w, L"EDIT", NULL, WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, ID_SEARCH);
	SendMessageW(l->search, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search");
	l->dups = ui_add(ui, w, L"BUTTON", "Only &duplicates", WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, ID_DUPS);
	l->status = ui_add(ui, w, L"STATIC", NULL, WS_VISIBLE | SS_RIGHT | SS_NOPREFIX | SS_ENDELLIPSIS, 0, ID_STATUS);
	l->list = ui_add(ui, w, WC_LISTVIEWW, "Packages", WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
		LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS, 0, ID_LIST);
	ListView_SetExtendedListViewStyle(l->list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
	for (int i = 0; i < N_COLS; i++) {
		LVCOLUMNW c = { .mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT, .fmt = i == COL_SIZE ? LVCFMT_RIGHT : LVCFMT_LEFT,
			.cx = ui_px(ui, cols[i].width), .pszText = (wchar_t *)cols[i].title };
		SendMessageW(l->list, LVM_INSERTCOLUMNW, i, (LPARAM)&c);
	}
	new_icons(l);
	show_sorting(l);
	ui->focus = l->search;
	DragAcceptFiles(w, TRUE);
	SetWindowPos(w, NULL, 0, 0, ui_px(ui, 980), ui_px(ui, 560), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	layout(l);
}

static void open_row(Library *l, int i)
{
	if (l->shown && i >= 0 && (guint)i < l->shown->len)
		viewer_open(NULL, ((Row *)l->shown->pdata[i])->item->path);
}

static void command(Library *l, int cmd)
{
	HWND f = GetFocus();
	g_autofree char *dir = NULL;
	switch (cmd) {
	case ID_FOLDER:
	case CMD_LIBRARY:
		if ((dir = choose_path(l->window, CHOOSE_FOLDER, "Open a Folder of Packages", "Open", NULL)))
			scan(l, dir);
		break;
	case CMD_OPEN:
		if ((dir = choose_path(l->window, CHOOSE_OPK, "Open a Package", "Open", NULL)))
			app_open(NULL, dir);
		break;
	case ID_RESCAN: scan(l, l->dir); break;
	case ID_DUPS: refilter(l); break;
	case CMD_CLOSE: PostMessageW(l->window, WM_CLOSE, 0, 0); break;
	case CMD_QUIT: app_quit(); break;
	case IDOK: /* Enter */
		if (f == l->list)
			open_row(l, ListView_GetNextItem(l->list, -1, LVNI_SELECTED));
		else if (f == l->folder || f == l->again)
			command(l, GetDlgCtrlID(f));
		else if (f == l->search && l->shown && l->shown->len) {
			SetFocus(l->list);
			ListView_SetItemState(l->list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		}
		break;
	case IDCANCEL: /* Escape */
		set_text(l->search, "");
		break;
	}
}

static LRESULT notify(Library *l, NMHDR *n)
{
	if (n->hwndFrom != l->list)
		return 0;
	if (n->code == LVN_GETDISPINFOW) {
		fill_cell(l, (NMLVDISPINFOW *)n);
	} else if (n->code == LVN_ITEMACTIVATE) {
		open_row(l, ((NMITEMACTIVATE *)n)->iItem);
	} else if (n->code == LVN_COLUMNCLICK) {
		int c = ((NMLISTVIEW *)n)->iSubItem;
		l->down = c == l->sort && !l->down;
		l->sort = c;
		show_sorting(l);
		refilter(l);
	}
	return 0;
}

static LRESULT CALLBACK library_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	Library *l = (Library *)GetWindowLongPtrW(w, GWLP_USERDATA);
	LRESULT result;
	if (msg == WM_CREATE) {
		l = g_new0(Library, 1);
		l->window = w;
		create(l);
		SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)l);
		app_window_opened();
		return 0;
	}
	if (!l)
		return DefWindowProcW(w, msg, wp, lp);
	switch (msg) {
	case WM_SIZE:
		if (wp != SIZE_MINIMIZED)
			layout(l);
		return 0;
	case WM_GETMINMAXINFO:
		((MINMAXINFO *)lp)->ptMinTrackSize = (POINT){ ui_px(&l->ui, 620), ui_px(&l->ui, 240) };
		return 0;
	case WM_COMMAND:
		if ((HWND)lp == l->search) {
			if (HIWORD(wp) == EN_CHANGE)
				refilter(l);
		} else if (!lp || HIWORD(wp) == BN_CLICKED) {
			command(l, LOWORD(wp));
		}
		return 0;
	case WM_NOTIFY:
		return notify(l, (NMHDR *)lp);
	case WM_DROPFILES:
		app_dropped(w, (HDROP)wp);
		return 0;
	case WM_DPICHANGED: {
		int old = l->ui.dpi;
		ui_dpi_changed(&l->ui, w, wp, lp);
		for (int i = 0; i < N_COLS; i++)
			ListView_SetColumnWidth(l->list, i, MulDiv(ListView_GetColumnWidth(l->list, i), l->ui.dpi, old));
		new_icons(l);
		layout(l);
		return 0;
	}
	case WM_CLOSE:
		if (IsWindowEnabled(w))
			DestroyWindow(w);
		return 0;
	case WM_DESTROY:
		job_abandon(&l->job);
		clear(l);
		return 0;
	case WM_NCDESTROY:
		SetWindowLongPtrW(w, GWLP_USERDATA, 0);
		ImageList_Destroy(l->icons);
		ui_free(&l->ui);
		g_free(l->dir);
		g_free(l);
		app_window_closed();
		return 0;
	}
	return ui_message(&l->ui, w, msg, wp, lp, &result) ? result : DefWindowProcW(w, msg, wp, lp);
}

void library_register(void)
{
	RegisterClassExW(&(WNDCLASSEXW){ .cbSize = sizeof(WNDCLASSEXW), .lpfnWndProc = library_proc,
		.hInstance = app_instance, .hIcon = LoadIconW(app_instance, MAKEINTRESOURCEW(ID_ICON)),
		.hCursor = LoadCursorW(NULL, IDC_ARROW), .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1), .lpszClassName = CLASS });
}

void library_open(const char *dir)
{
	HWND w = CreateWindowExW(0, CLASS, L"Tiny OPK Viewer", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
		CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, app_instance, NULL);
	ShowWindow(w, SW_SHOWNORMAL);
	SetForegroundWindow(w);
	scan((Library *)GetWindowLongPtrW(w, GWLP_USERDATA), dir);
}
