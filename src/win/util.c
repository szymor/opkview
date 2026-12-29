#include "win.h"
#include <shobjidl.h>
#include <wincodec.h>

#include <string.h>

/* --- fonts and sizes --- */

static int window_dpi(HWND w)
{
	/* Windows 10; older versions have one scale for all screens */
	UINT (WINAPI *get)(HWND) = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
	int dpi = get ? get(w) : 0;
	if (!dpi) {
		HDC dc = GetDC(NULL);
		dpi = GetDeviceCaps(dc, LOGPIXELSY);
		ReleaseDC(NULL, dc);
	}
	return dpi;
}

void ui_init(Ui *ui, HWND w)
{
	NONCLIENTMETRICSW m = { sizeof m };
	HDC dc = GetDC(NULL);
	int system = GetDeviceCaps(dc, LOGPIXELSY);
	ReleaseDC(NULL, dc);
	ui->dpi = window_dpi(w);
	SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0);
	LOGFONTW f = m.lfMessageFont;
	f.lfHeight = MulDiv(f.lfHeight, ui->dpi, system);
	ui->font = CreateFontIndirectW(&f);
	f.lfWeight = FW_BOLD;
	f.lfHeight = MulDiv(f.lfHeight, 5, 4);
	ui->bold = CreateFontIndirectW(&f);
	ui->mono = CreateFontW(-MulDiv(10, ui->dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
		CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
}

void ui_free(Ui *ui)
{
	DeleteObject(ui->font);
	DeleteObject(ui->bold);
	DeleteObject(ui->mono);
}

int ui_px(const Ui *ui, int px)
{
	return MulDiv(px, ui->dpi, 96);
}

int ui_text_width(const Ui *ui, const char *text)
{
	g_autofree wchar_t *w = glite_wide(text);
	SIZE s;
	HDC dc = GetDC(NULL);
	HGDIOBJ old = SelectObject(dc, ui->font);
	GetTextExtentPoint32W(dc, w, wcslen(w), &s);
	SelectObject(dc, old);
	ReleaseDC(NULL, dc);
	return s.cx;
}

HWND ui_add(Ui *ui, HWND parent, const wchar_t *class, const char *text, DWORD style, DWORD ex, int id)
{
	g_autofree wchar_t *w = glite_wide(text ? text : "");
	HWND c = CreateWindowExW(ex, class, w, WS_CHILD | WS_CLIPSIBLINGS | style, 0, 0, 0, 0, parent,
		(HMENU)(INT_PTR)id, app_instance, NULL);
	SendMessageW(c, WM_SETFONT, (WPARAM)ui->font, FALSE);
	return c;
}

typedef struct { Ui *old, *new; } FontChange;

static BOOL CALLBACK change_font(HWND w, LPARAM lp)
{
	FontChange *c = (FontChange *)lp;
	HFONT f = (HFONT)SendMessageW(w, WM_GETFONT, 0, 0);
	HFONT n = f == c->old->font ? c->new->font : f == c->old->bold ? c->new->bold :
		f == c->old->mono ? c->new->mono : NULL;
	if (n)
		SendMessageW(w, WM_SETFONT, (WPARAM)n, FALSE);
	return TRUE;
}

void ui_dpi_changed(Ui *ui, HWND w, WPARAM wp, LPARAM lp)
{
	const RECT *r = (const RECT *)lp;
	Ui old = *ui;
	ui_init(ui, w);
	EnumChildWindows(w, change_font, (LPARAM)&(FontChange){ &old, ui });
	ui_free(&old);
	SetWindowPos(w, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
	RedrawWindow(w, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

#define TEXT_PROP L"OpkText"

gboolean ui_message(Ui *ui, HWND w, UINT msg, WPARAM wp, LPARAM lp, LRESULT *result)
{
	*result = 0;
	switch (msg) {
	case WM_ACTIVATE:
		if (LOWORD(wp) == WA_INACTIVE) {
			HWND f = GetFocus();
			if (f && IsChild(w, f))
				ui->focus = f;
		}
		return FALSE;
	case WM_SETFOCUS:
		if (ui->focus && IsWindow(ui->focus) && IsWindowVisible(ui->focus))
			SetFocus(ui->focus);
		return TRUE;
	case WM_CTLCOLORSTATIC:
		if (!GetPropW((HWND)lp, TEXT_PROP))
			return FALSE;
		SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW));
		SetTextColor((HDC)wp, GetSysColor(COLOR_WINDOWTEXT));
		*result = (LRESULT)GetSysColorBrush(COLOR_WINDOW);
		return TRUE;
	}
	return FALSE;
}

void ui_move(HWND w, int x, int y, int width, int height)
{
	SetWindowPos(w, NULL, x, y, MAX(width, 0), MAX(height, 0), SWP_NOZORDER | SWP_NOACTIVATE);
}

/* --- text --- */

static LRESULT CALLBACK text_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data)
{
	if (msg == WM_GETDLGCODE) /* leave Tab, Enter and Escape to the window */
		return DLGC_WANTARROWS | DLGC_WANTCHARS;
	if (msg == WM_KEYDOWN && wp == 'A' && GetKeyState(VK_CONTROL) < 0) {
		SendMessageW(w, EM_SETSEL, 0, -1);
		return 0;
	}
	if (msg == WM_CHAR && wp == 1)
		return 0;
	if (msg == WM_NCDESTROY) {
		RemovePropW(w, TEXT_PROP);
		RemoveWindowSubclass(w, text_proc, id);
	}
	return DefSubclassProc(w, msg, wp, lp);
}

HWND text_view(Ui *ui, HWND parent, int id)
{
	HWND w = ui_add(ui, parent, L"EDIT", NULL, WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL,
		0, id);
	SetPropW(w, TEXT_PROP, (HANDLE)1);
	SetWindowSubclass(w, text_proc, 0, 0);
	SendMessageW(w, EM_SETLIMITTEXT, 0x7ffffffe, 0);
	set_mono(ui, w);
	return w;
}

void set_mono(Ui *ui, HWND w)
{
	SendMessageW(w, WM_SETFONT, (WPARAM)ui->mono, TRUE);
	SendMessageW(w, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(ui_px(ui, 8), ui_px(ui, 8)));
}

void set_text(HWND w, const char *text)
{
	/* text fields want \r\n */
	g_autoptr(GString) s = g_string_new(NULL);
	for (const char *p = text; *p; p++) {
		if (*p == '\r' && p[1] == '\n')
			continue;
		if (*p == '\n' || *p == '\r')
			g_string_append(s, "\r\n");
		else
			g_string_append_c(s, *p);
	}
	g_autofree wchar_t *wide = glite_wide(s->str);
	SetWindowTextW(w, wide);
}

char *get_text(HWND w)
{
	int n = GetWindowTextLengthW(w) + 1;
	g_autofree wchar_t *t = g_new0(wchar_t, n);
	GetWindowTextW(w, t, n);
	return glite_utf8(t);
}

/* --- pictures --- */

typedef struct { HBITMAP bitmap; int width, height, x, y, wheel; } Image;

static void image_layout(HWND w, Image *m)
{
	/* one bar can make the other necessary */
	for (int i = 0; i < 2; i++) {
		RECT r;
		GetClientRect(w, &r);
		m->x = CLAMP(m->x, 0, MAX(0, m->width - r.right));
		m->y = CLAMP(m->y, 0, MAX(0, m->height - r.bottom));
		if (!(GetWindowLongPtrW(w, GWL_STYLE) & WS_TABSTOP)) /* the icon next to the title */
			break;
		SetScrollInfo(w, SB_HORZ, &(SCROLLINFO){ sizeof(SCROLLINFO), SIF_ALL, 0, MAX(m->width - 1, 0), r.right, m->x }, TRUE);
		SetScrollInfo(w, SB_VERT, &(SCROLLINFO){ sizeof(SCROLLINFO), SIF_ALL, 0, MAX(m->height - 1, 0), r.bottom, m->y }, TRUE);
	}
	InvalidateRect(w, NULL, TRUE);
}

static void image_scroll(HWND w, Image *m, int bar, int code)
{
	SCROLLINFO s = { sizeof s, SIF_ALL };
	int *pos = bar == SB_HORZ ? &m->x : &m->y, line = 40;
	GetScrollInfo(w, bar, &s);
	switch (code) {
	case SB_LINEUP: *pos -= line; break;
	case SB_LINEDOWN: *pos += line; break;
	case SB_PAGEUP: *pos -= s.nPage; break;
	case SB_PAGEDOWN: *pos += s.nPage; break;
	case SB_THUMBTRACK: case SB_THUMBPOSITION: *pos = s.nTrackPos; break;
	case SB_TOP: *pos = 0; break;
	case SB_BOTTOM: *pos = s.nMax; break;
	}
	image_layout(w, m);
}

static void image_paint(HWND w, Image *m)
{
	PAINTSTRUCT ps;
	RECT r;
	HDC dc = BeginPaint(w, &ps);
	if (m->bitmap) {
		HDC mem = CreateCompatibleDC(dc);
		HGDIOBJ old = SelectObject(mem, m->bitmap);
		GetClientRect(w, &r);
		int x = m->width < r.right ? (r.right - m->width) / 2 : -m->x;
		int y = m->height < r.bottom ? (r.bottom - m->height) / 2 : -m->y;
		AlphaBlend(dc, x, y, m->width, m->height, mem, 0, 0, m->width, m->height,
			(BLENDFUNCTION){ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA });
		SelectObject(mem, old);
		DeleteDC(mem);
	}
	EndPaint(w, &ps);
}

static LRESULT CALLBACK image_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	Image *m = (Image *)GetWindowLongPtrW(w, GWLP_USERDATA);
	if (msg == WM_NCCREATE)
		SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)g_new0(Image, 1));
	if (!m)
		return DefWindowProcW(w, msg, wp, lp);
	switch (msg) {
	case WM_PAINT:
		image_paint(w, m);
		return 0;
	case WM_SIZE:
		image_layout(w, m);
		return 0;
	case WM_HSCROLL:
	case WM_VSCROLL:
		image_scroll(w, m, msg == WM_HSCROLL ? SB_HORZ : SB_VERT, LOWORD(wp));
		return 0;
	case WM_MOUSEWHEEL:
		m->wheel += GET_WHEEL_DELTA_WPARAM(wp);
		for (; abs(m->wheel) >= WHEEL_DELTA / 3; m->wheel -= m->wheel > 0 ? WHEEL_DELTA / 3 : -WHEEL_DELTA / 3)
			image_scroll(w, m, SB_VERT, m->wheel > 0 ? SB_LINEUP : SB_LINEDOWN);
		return 0;
	case WM_GETDLGCODE:
		return DLGC_WANTARROWS;
	case WM_LBUTTONDOWN:
		SetFocus(w);
		return 0;
	case WM_KEYDOWN:
		switch (wp) {
		case VK_UP: image_scroll(w, m, SB_VERT, SB_LINEUP); break;
		case VK_DOWN: image_scroll(w, m, SB_VERT, SB_LINEDOWN); break;
		case VK_LEFT: image_scroll(w, m, SB_HORZ, SB_LINEUP); break;
		case VK_RIGHT: image_scroll(w, m, SB_HORZ, SB_LINEDOWN); break;
		case VK_PRIOR: image_scroll(w, m, SB_VERT, SB_PAGEUP); break;
		case VK_NEXT: image_scroll(w, m, SB_VERT, SB_PAGEDOWN); break;
		}
		return 0;
	case WM_NCDESTROY:
		DeleteObject(m->bitmap);
		g_free(m);
		SetWindowLongPtrW(w, GWLP_USERDATA, 0);
		return 0;
	}
	return DefWindowProcW(w, msg, wp, lp);
}

void image_register(void)
{
	RegisterClassExW(&(WNDCLASSEXW){ .cbSize = sizeof(WNDCLASSEXW), .lpfnWndProc = image_proc,
		.hInstance = app_instance, .hCursor = LoadCursorW(NULL, IDC_ARROW),
		.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1), .lpszClassName = IMAGE_CLASS });
}

void image_set(HWND w, HBITMAP bitmap)
{
	Image *m = (Image *)GetWindowLongPtrW(w, GWLP_USERDATA);
	BITMAP b = { 0 };
	DeleteObject(m->bitmap);
	if (bitmap)
		GetObjectW(bitmap, sizeof b, &b);
	*m = (Image){ bitmap, b.bmWidth, b.bmHeight };
	image_layout(w, m);
}

static HBITMAP new_bitmap(int width, int height, guint32 **bits)
{
	BITMAPINFO bi = { .bmiHeader = { .biSize = sizeof(BITMAPINFOHEADER), .biWidth = width, .biHeight = -height,
		.biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB } };
	return CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)bits, NULL, 0);
}

#define RELEASE(p) do { if (p) IUnknown_Release((IUnknown *)(p)); } while (0)

HBITMAP load_bitmap(GBytes *data, int max, int grow)
{
	static IWICImagingFactory *factory;
	IWICStream *stream = NULL;
	IWICBitmapDecoder *dec = NULL;
	IWICBitmapFrameDecode *frame = NULL;
	IWICBitmapScaler *scaler = NULL;
	IWICFormatConverter *conv = NULL;
	IWICBitmapSource *src;
	HBITMAP result = NULL;
	gsize len;
	void *p = (void *)g_bytes_get_data(data, &len);
	UINT w, h;

	if (!factory && FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
			&IID_IWICImagingFactory, (void **)&factory)))
		return NULL;
	if (FAILED(IWICImagingFactory_CreateStream(factory, &stream)) ||
	    FAILED(IWICStream_InitializeFromMemory(stream, p, len)) ||
	    FAILED(IWICImagingFactory_CreateDecoderFromStream(factory, (IStream *)stream, NULL,
			WICDecodeMetadataCacheOnDemand, &dec)) ||
	    FAILED(IWICBitmapDecoder_GetFrame(dec, 0, &frame)) ||
	    FAILED(IWICBitmapFrameDecode_GetSize(frame, &w, &h)) || !image_size_ok(w, h))
		goto out;
	/* convert first: scaling needs premultiplied colours to keep edges clean */
	if (FAILED(IWICImagingFactory_CreateFormatConverter(factory, &conv)) ||
	    FAILED(IWICFormatConverter_Initialize(conv, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppPBGRA,
			WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom)))
		goto out;
	src = (IWICBitmapSource *)conv;
	if (max && (int)MAX(w, h) > max) {
		UINT big = MAX(w, h);
		w = MAX(1, (guint64)w * max / big);
		h = MAX(1, (guint64)h * max / big);
		if (FAILED(IWICImagingFactory_CreateBitmapScaler(factory, &scaler)) ||
		    FAILED(IWICBitmapScaler_Initialize(scaler, src, w, h, WICBitmapInterpolationModeFant)))
			goto out;
		src = (IWICBitmapSource *)scaler;
	}
	guint32 *bits;
	result = new_bitmap(w, h, &bits);
	if (result && FAILED(IWICBitmapSource_CopyPixels(src, NULL, w * 4, w * 4 * h, (BYTE *)bits))) {
		DeleteObject(result);
		result = NULL;
	}
	int f = grow ? preview_zoom(w, h, grow) : 1;
	if (result && f > 1) {
		guint32 *large;
		HBITMAP b = new_bitmap(w * f, h * f, &large);
		if (b) {
			for (guint y = 0; y < h * f; y++)
				for (guint x = 0; x < w * f; x++)
					large[y * w * f + x] = bits[y / f * w + x / f];
			DeleteObject(result);
			result = b;
		}
	}
out:
	RELEASE(scaler);
	RELEASE(conv);
	RELEASE(frame);
	RELEASE(dec);
	RELEASE(stream);
	return result;
}

/* --- questions --- */

static int message(HWND parent, const char *title, const char *detail, UINT flags)
{
	g_autofree char *text = g_strdup_printf("%s\n\n%s", title, detail);
	g_autofree wchar_t *w = glite_wide(text);
	return MessageBoxW(parent, w, L"Tiny OPK Viewer", flags);
}

void show_error(HWND parent, const char *title, const char *detail)
{
	message(parent, title, detail, MB_OK | MB_ICONERROR);
}

gboolean ask(HWND parent, const char *question, const char *detail)
{
	return message(parent, question, detail, MB_OKCANCEL | MB_DEFBUTTON2 | MB_ICONWARNING) == IDOK;
}

char *choose_path(HWND parent, Choose what, const char *title, const char *button, const char *suggest)
{
	static const COMDLG_FILTERSPEC opk[] = { { L"OPK packages", L"*.opk" }, { L"All files", L"*.*" } };
	static const COMDLG_FILTERSPEC png[] = { { L"PNG images", L"*.png" } };
	IFileDialog *d;
	IShellItem *item;
	wchar_t *found;
	char *path = NULL;
	DWORD opts;
	gboolean save = what == CHOOSE_SAVE;
	if (FAILED(CoCreateInstance(save ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
			&IID_IFileDialog, (void **)&d)))
		return NULL;
	g_autofree wchar_t *t = glite_wide(title), *b = glite_wide(button);
	IFileDialog_SetTitle(d, t);
	IFileDialog_SetOkButtonLabel(d, b);
	IFileDialog_GetOptions(d, &opts);
	IFileDialog_SetOptions(d, opts | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | (what == CHOOSE_FOLDER ? FOS_PICKFOLDERS : 0));
	if (what == CHOOSE_PNG)
		IFileDialog_SetFileTypes(d, 1, png);
	else if (what != CHOOSE_FOLDER)
		IFileDialog_SetFileTypes(d, 2, opk);
	if (save) {
		g_autofree wchar_t *full = glite_wide(suggest);
		wchar_t *slash = wcsrchr(full, '\\');
		IFileDialog_SetDefaultExtension(d, L"opk");
		IFileDialog_SetFileName(d, slash ? slash + 1 : full);
		if (slash) {
			slash[slash > full && slash[-1] == ':' ? 1 : 0] = 0; /* "C:\" keeps its slash */
			if (SUCCEEDED(SHCreateItemFromParsingName(full, NULL, &IID_IShellItem, (void **)&item))) {
				IFileDialog_SetFolder(d, item);
				IShellItem_Release(item);
			}
		}
	}
	if (SUCCEEDED(IFileDialog_Show(d, parent)) && SUCCEEDED(IFileDialog_GetResult(d, &item))) {
		if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &found))) {
			path = glite_utf8(found);
			CoTaskMemFree(found);
		}
		IShellItem_Release(item);
	}
	IFileDialog_Release(d);
	return path;
}
