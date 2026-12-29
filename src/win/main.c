#include "win.h"
#include "../plat.h"
#include <shellapi.h>
#include <objbase.h>

HINSTANCE app_instance;
static HWND courier;      /* receives finished jobs */
static int windows, jobs;

#define WM_JOB_DONE (WM_APP + 1)

/* A job in progress keeps the program alive, to clean up its files. */
static void maybe_quit(void)
{
	if (!windows && !jobs)
		PostQuitMessage(0);
}

void app_window_opened(void)
{
	windows++;
}

void app_window_closed(void)
{
	windows--;
	maybe_quit();
}

static BOOL CALLBACK close_window(HWND w, LPARAM lp)
{
	PostMessageW(w, WM_CLOSE, 0, 0);
	return TRUE;
}

void app_quit(void)
{
	EnumThreadWindows(GetCurrentThreadId(), close_window, 0);
}

/* --- jobs --- */

static DWORD WINAPI job_thread(void *p)
{
	Job *j = p;
	j->ok = j->work(j, &j->error);
	PostMessageW(courier, WM_JOB_DONE, 0, (LPARAM)j);
	return 0;
}

Job *job_start(void *owner, void *data, gboolean (*work)(Job *, GError **), void (*done)(Job *, gboolean, GError *))
{
	Job *j = g_new0(Job, 1);
	*j = (Job){ .owner = owner, .data = data, .work = work, .done = done, .cancel = g_cancellable_new() };
	jobs++;
	HANDLE t = CreateThread(NULL, 0, job_thread, j, 0, NULL);
	if (t)
		CloseHandle(t);
	else
		job_thread(j); /* slower, but it works */
	return j;
}

void job_abandon(Job **j)
{
	if (*j) {
		g_cancellable_cancel((*j)->cancel);
		(*j)->owner = NULL;
		*j = NULL;
	}
}

static LRESULT CALLBACK courier_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg != WM_JOB_DONE)
		return DefWindowProcW(w, msg, wp, lp);
	Job *j = (Job *)lp;
	j->done(j, j->ok, j->error);
	g_clear_error(&j->error);
	g_free(j->cancel);
	g_free(j);
	jobs--;
	maybe_quit();
	return 0;
}

/* --- opening things --- */

void app_open(HWND target, const char *path)
{
	if (g_file_test(path, G_FILE_TEST_IS_DIR))
		library_open(path);
	else
		viewer_open(target, path);
}

void app_dropped(HWND w, HDROP drop)
{
	guint n = IsWindowEnabled(w) ? DragQueryFileW(drop, 0xffffffff, NULL, 0) : 0;
	g_autoptr(GPtrArray) paths = g_ptr_array_new_with_free_func(g_free);
	for (guint i = 0; i < n; i++) {
		guint len = DragQueryFileW(drop, i, NULL, 0) + 1;
		g_autofree wchar_t *path = g_new0(wchar_t, len);
		DragQueryFileW(drop, i, path, len);
		g_ptr_array_add(paths, glite_utf8(path));
	}
	DragFinish(drop);
	for (guint i = 0; i < paths->len; i++)
		app_open(w, paths->pdata[i]);
}

void app_about(HWND w)
{
	MessageBoxW(w, L"Tiny OPK Viewer " TEXT(OPKVIEW_VERSION) L"\n\n"
		L"A simple tool for viewing OpenDingux and RetroFW packages.\n"
		L"https://szymor.github.io/\n\n"
		L"Copyright (C) 2021 vamastah\n"
		L"Licensed under the GNU Library General Public License, version 2.",
		L"About Tiny OPK Viewer", MB_OK);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prev, wchar_t *cmd, int show)
{
	app_instance = instance;
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
	InitCommonControlsEx(&(INITCOMMONCONTROLSEX){ sizeof(INITCOMMONCONTROLSEX),
		ICC_STANDARD_CLASSES | ICC_TREEVIEW_CLASSES | ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_BAR_CLASSES });
	RegisterClassExW(&(WNDCLASSEXW){ .cbSize = sizeof(WNDCLASSEXW), .lpfnWndProc = courier_proc,
		.hInstance = instance, .lpszClassName = L"OpkCourier" });
	courier = CreateWindowExW(0, L"OpkCourier", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, instance, NULL);
	image_register();
	viewer_register();
	library_register();

	int argc = 0;
	wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	for (int i = 1; i < argc; i++) {
		g_autofree char *arg = glite_utf8(argv[i]);
		g_autofree char *path = plat_absolute(arg);
		app_open(NULL, path);
	}
	LocalFree(argv);
	if (!windows)
		viewer_open(NULL, NULL);

	HACCEL accel = LoadAcceleratorsW(instance, MAKEINTRESOURCEW(ID_ACCEL));
	MSG m;
	while (GetMessageW(&m, NULL, 0, 0) > 0) {
		HWND root = m.hwnd ? GetAncestor(m.hwnd, GA_ROOT) : NULL;
		if (root && (TranslateAcceleratorW(root, accel, &m) || IsDialogMessageW(root, &m)))
			continue;
		TranslateMessage(&m);
		DispatchMessageW(&m);
	}
	CoUninitialize();
	return 0;
}
