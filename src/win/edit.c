#include "win.h"

enum { ID_FILE = 1000, ID_IMAGE, ID_BROWSE, ID_SAVE_AS, ID_STATUS, ID_FIELD, ID_LABEL = ID_FIELD + DRAFT_FIELDS };

typedef struct {
	Ui ui;
	HWND window, parent;
	HWND file, field[DRAFT_FIELDS], image, browse, status, save, save_as, cancel;
	HWND label[DRAFT_FIELDS + 2];
	Draft *draft;
	Job *job;
	void (*done)(HWND, const char *);
} Edit;

static void close_dialog(Edit *e)
{
	/* before the dialog goes, or another window comes to the front */
	EnableWindow(e->parent, TRUE);
	DestroyWindow(e->window);
}

static void store(Edit *e)
{
	for (int i = 0; i < DRAFT_FIELDS; i++) {
		g_autofree char *t = get_text(e->field[i]);
		draft_set(e->draft, i, t);
	}
}

static void fill(Edit *e)
{
	for (int i = 0; i < DRAFT_FIELDS; i++) {
		g_autofree char *t = draft_get(e->draft, i);
		set_text(e->field[i], t);
	}
}

static void enable(Edit *e, gboolean on)
{
	HWND w[] = { e->file, e->image, e->browse, e->save, e->save_as };
	if (!on)
		SetFocus(e->cancel);
	for (gsize i = 0; i < G_N_ELEMENTS(w); i++)
		EnableWindow(w[i], on);
	for (int i = 0; i < DRAFT_FIELDS; i++)
		EnableWindow(e->field[i], on);
}

typedef struct { char *src, *dest; GPtrArray *edits; } Work;

static gboolean save_work(Job *j, GError **error)
{
	Work *w = j->data;
	return opk_repack(w->src, w->dest, w->edits, j->cancel, error);
}

static void save_done(Job *j, gboolean ok, GError *err)
{
	Work *w = j->data;
	Edit *e = j->owner;
	if (e) {
		e->job = NULL;
		if (ok) {
			void (*done)(HWND, const char *) = e->done;
			HWND parent = e->parent;
			close_dialog(e);
			done(parent, w->dest);
		} else {
			enable(e, TRUE);
			set_text(e->status, err->message);
		}
	}
	g_free(w->src);
	g_free(w->dest);
	g_ptr_array_unref(w->edits);
	g_free(w);
}

static void save(Edit *e, gboolean as)
{
	g_autofree char *image = get_text(e->image);
	g_autoptr(GError) err = NULL;
	store(e);
	GPtrArray *edits = draft_finish(e->draft, *image ? image : NULL, &err);
	fill(e); /* an icon name may have been added */
	if (!edits) {
		set_text(e->status, err->message);
		return;
	}
	char *dest = as ? choose_path(e->window, CHOOSE_SAVE, "Save the Package As", "Save", e->draft->path) :
		g_strdup(e->draft->path);
	if (!dest) {
		g_ptr_array_unref(edits);
		return;
	}
	Work *w = g_new0(Work, 1);
	*w = (Work){ g_strdup(e->draft->path), dest, edits };
	set_text(e->status, "Writing the package…");
	enable(e, FALSE);
	e->job = job_start(e, w, save_work, save_done);
}

static void layout(Edit *e, gboolean resize)
{
	Ui *ui = &e->ui;
	RECT r;
	int pad = ui_px(ui, 12), gap = ui_px(ui, 6), h = ui_px(ui, 24), bw = ui_px(ui, 86), lw = 0, y = pad;
	for (int i = 0; i < DRAFT_FIELDS + 2; i++) {
		g_autofree char *t = get_text(e->label[i]);
		lw = MAX(lw, ui_text_width(ui, t));
	}
	int height = 2 * pad + (DRAFT_FIELDS + 2) * (h + gap) + ui_px(ui, 40) + gap + ui_px(ui, 26);
	if (resize) {
		RECT s = { 0, 0, ui_px(ui, 480), height };
		AdjustWindowRectEx(&s, GetWindowLongW(e->window, GWL_STYLE), FALSE, GetWindowLongW(e->window, GWL_EXSTYLE));
		SetWindowPos(e->window, NULL, 0, 0, s.right - s.left, s.bottom - s.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	}
	GetClientRect(e->window, &r);
	int x = pad + lw + pad, w = r.right - x - pad;
	for (int i = 0; i < DRAFT_FIELDS + 2; i++, y += h + gap) {
		ui_move(e->label[i], pad, y + ui_px(ui, 4), lw, ui_px(ui, 18));
		if (i == 0)
			ui_move(e->file, x, y, w, ui_px(ui, 200));
		else if (i <= DRAFT_FIELDS)
			ui_move(e->field[i - 1], x, y, w, h);
	}
	y -= h + gap;
	ui_move(e->image, x, y, w - bw - gap, h);
	ui_move(e->browse, x + w - bw, y, bw, h);
	y += h + gap;
	ui_move(e->status, pad, y, r.right - 2 * pad, ui_px(ui, 40));
	y += ui_px(ui, 40) + gap;
	ui_move(e->cancel, r.right - pad - bw, y, bw, ui_px(ui, 26));
	ui_move(e->save_as, r.right - pad - 2 * bw - gap, y, bw, ui_px(ui, 26));
	ui_move(e->save, r.right - pad - 3 * bw - 2 * gap, y, bw, ui_px(ui, 26));
}

static void create(Edit *e)
{
	HWND w = e->window;
	Ui *ui = &e->ui;
	RECT p, r;
	ui_init(ui, w);
	SetWindowTextW(w, L"Edit Package");
	/* screen readers name a field after the label before it */
	e->label[0] = ui_add(ui, w, L"STATIC", "File", WS_VISIBLE | SS_RIGHT, 0, ID_LABEL);
	e->file = ui_add(ui, w, L"COMBOBOX", NULL, WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, ID_FILE);
	for (guint i = 0; i < e->draft->files->len; i++) {
		g_autofree char *shown = g_filename_display_name(e->draft->files->pdata[i]);
		g_autofree wchar_t *t = glite_wide(shown);
		SendMessageW(e->file, CB_ADDSTRING, 0, (LPARAM)t);
	}
	ComboBox_SetCurSel(e->file, 0);
	for (int i = 0; i < DRAFT_FIELDS; i++) {
		e->label[i + 1] = ui_add(ui, w, L"STATIC", draft_fields[i].label, WS_VISIBLE | SS_RIGHT, 0, ID_LABEL + i + 1);
		e->field[i] = ui_add(ui, w, L"EDIT", NULL, WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, ID_FIELD + i);
		if (draft_fields[i].hint) {
			g_autofree wchar_t *hint = glite_wide(draft_fields[i].hint);
			SendMessageW(e->field[i], EM_SETCUEBANNER, TRUE, (LPARAM)hint);
		}
	}
	e->label[DRAFT_FIELDS + 1] = ui_add(ui, w, L"STATIC", "New icon", WS_VISIBLE | SS_RIGHT, 0, ID_LABEL + DRAFT_FIELDS + 1);
	e->image = ui_add(ui, w, L"EDIT", NULL, WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, ID_IMAGE);
	e->browse = ui_add(ui, w, L"BUTTON", "&Browse…", WS_VISIBLE | WS_TABSTOP, 0, ID_BROWSE);
	e->status = ui_add(ui, w, L"STATIC", NULL, WS_VISIBLE | SS_NOPREFIX, 0, ID_STATUS);
	e->save = ui_add(ui, w, L"BUTTON", "&Save", WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, IDOK);
	e->save_as = ui_add(ui, w, L"BUTTON", "Save &As…", WS_VISIBLE | WS_TABSTOP, 0, ID_SAVE_AS);
	e->cancel = ui_add(ui, w, L"BUTTON", "Cancel", WS_VISIBLE | WS_TABSTOP, 0, IDCANCEL);
	fill(e);
	layout(e, TRUE);
	GetWindowRect(e->parent, &p);
	GetWindowRect(w, &r);
	SetWindowPos(w, NULL, p.left + MAX(0, (p.right - p.left - r.right + r.left) / 2),
		p.top + MAX(0, (p.bottom - p.top - r.bottom + r.top) / 2), 0, 0, SWP_NOSIZE | SWP_NOZORDER);
	SetFocus(e->field[0]);
	Edit_SetSel(e->field[0], 0, -1);
}

static void command(Edit *e, int id, int code)
{
	g_autofree char *path = NULL;
	if (id == IDCANCEL) {
		if (e->job)
			g_cancellable_cancel(e->job->cancel); /* save_done reports it; a second try closes */
		else
			close_dialog(e);
	} else if (e->job) {
		return;
	} else if (id == IDOK) {
		save(e, FALSE);
	} else if (id == ID_SAVE_AS && code == BN_CLICKED) {
		save(e, TRUE);
	} else if (id == ID_BROWSE && code == BN_CLICKED) {
		if ((path = choose_path(e->window, CHOOSE_PNG, "Choose a PNG Image", "Choose", NULL)))
			set_text(e->image, path);
	} else if (id == ID_FILE && code == CBN_SELCHANGE) {
		store(e);
		e->draft->current = ComboBox_GetCurSel(e->file);
		fill(e);
	}
}

static INT_PTR CALLBACK edit_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	Edit *e = (Edit *)GetWindowLongPtrW(w, DWLP_USER);
	switch (msg) {
	case WM_INITDIALOG:
		e = (Edit *)lp;
		e->window = w;
		SetWindowLongPtrW(w, DWLP_USER, lp);
		create(e);
		return FALSE; /* the focus is set */
	case WM_COMMAND:
		if (e)
			command(e, LOWORD(wp), HIWORD(wp));
		return TRUE;
	case WM_DPICHANGED:
		ui_dpi_changed(&e->ui, w, wp, lp);
		layout(e, FALSE);
		return TRUE;
	case WM_DESTROY:
		job_abandon(&e->job);
		return TRUE;
	case WM_NCDESTROY:
		SetWindowLongPtrW(w, DWLP_USER, 0);
		draft_free(e->draft);
		ui_free(&e->ui);
		g_free(e);
		return TRUE;
	}
	return FALSE;
}

void edit_dialog(HWND parent, OpkInfo *info, void (*done)(HWND, const char *))
{
	/* an empty dialog; three zeros stand for the menu, the class and the title */
	static const struct { DLGTEMPLATE t; WORD zero[3]; } empty = {
		{ .style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME, .cx = 100, .cy = 100 }, { 0 } };
	Edit *e = g_new0(Edit, 1);
	e->draft = draft_new(info);
	e->parent = parent;
	e->done = done;
	HWND w = CreateDialogIndirectParamW(app_instance, &empty.t, parent, edit_proc, (LPARAM)e);
	if (!w)
		return;
	EnableWindow(parent, FALSE);
	ShowWindow(w, SW_SHOW);
}
