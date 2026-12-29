/* The Win32 interface. Text is UTF-8 up to the calls that show it. */
#pragma once
#define COBJMACROS
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include "../info.h"
#include "resource.h"

extern HINSTANCE app_instance;

/* --- main.c --- */

/* Every top-level window calls these; the program ends after the last one. */
void app_window_opened(void);
void app_window_closed(void);
void app_quit(void);
/* Opens a package or a folder; target is a viewer to reuse if it is empty, or NULL. */
void app_open(HWND target, const char *path);
/* Opens everything that was dropped on a window. */
void app_dropped(HWND w, HDROP drop);
void app_about(HWND w);

/* Work on another thread. done runs on the main thread, always, and frees data. If
 * the window is gone by then, it must have set owner to NULL. */
typedef struct Job Job;
struct Job {
	void *owner, *data;
	gboolean (*work)(Job *j, GError **error);
	void (*done)(Job *j, gboolean ok, GError *error);
	GCancellable *cancel;
	GError *error;
	gboolean ok;
};
Job *job_start(void *owner, void *data, gboolean (*work)(Job *, GError **), void (*done)(Job *, gboolean, GError *));
/* For a window that closes: cancels and forgets the job. */
void job_abandon(Job **j);

/* --- util.c --- */

typedef struct {
	int dpi;
	HFONT font, bold, mono;
	HWND focus;
} Ui;

void ui_init(Ui *ui, HWND w);
void ui_free(Ui *ui);
int ui_px(const Ui *ui, int px); /* from 96 dpi */
int ui_text_width(const Ui *ui, const char *text);
HWND ui_add(Ui *ui, HWND parent, const wchar_t *class, const char *text, DWORD style, DWORD ex, int id);
/* Fonts and size after a move to a screen with another scale. */
void ui_dpi_changed(Ui *ui, HWND w, WPARAM wp, LPARAM lp);
/* What top-level windows share: remembering the focus, white text fields. */
gboolean ui_message(Ui *ui, HWND w, UINT msg, WPARAM wp, LPARAM lp, LRESULT *result);
void ui_move(HWND w, int x, int y, int width, int height);

/* A read-only text field. */
HWND text_view(Ui *ui, HWND parent, int id);
void set_text(HWND w, const char *text);
char *get_text(HWND w);
void set_mono(Ui *ui, HWND w);

/* A picture, with scroll bars if it does not fit. */
#define IMAGE_CLASS L"OpkImage"
void image_register(void);
void image_set(HWND w, HBITMAP bitmap); /* takes the bitmap, which may be NULL */
/* max: shrink to this size, or 0. grow: enlarge small images up to this size, or 0. */
HBITMAP load_bitmap(GBytes *data, int max, int grow);

void show_error(HWND parent, const char *title, const char *detail);
gboolean ask(HWND parent, const char *question, const char *detail);
typedef enum { CHOOSE_OPK, CHOOSE_PNG, CHOOSE_FOLDER, CHOOSE_SAVE } Choose;
char *choose_path(HWND parent, Choose what, const char *title, const char *button, const char *suggest);

/* --- windows --- */

void viewer_register(void);
void viewer_open(HWND target, const char *path); /* both may be NULL */
void library_register(void);
void library_open(const char *dir);
/* done is not called when nothing was saved. */
void edit_dialog(HWND parent, OpkInfo *info, void (*done)(HWND parent, const char *path));
