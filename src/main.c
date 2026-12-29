#include "gui.h"

static void about(GSimpleAction *a, GVariant *p, gpointer app)
{
	gtk_show_about_dialog(gtk_application_get_active_window(app),
		"program-name", "Tiny OPK Viewer",
		"version", OPKVIEW_VERSION,
		"logo-icon-name", "package-x-generic",
		"copyright", "Copyright (C) 2021 vamastah",
		"comments", "A simple tool for viewing OpenDingux and RetroFW packages.",
		"website", "https://szymor.github.io/",
		"license", "Licensed under the GNU Library General Public License, version 2.\n"
			"See the COPYING file for the full text.", NULL);
}

static void quit(GSimpleAction *a, GVariant *p, gpointer app)
{
	GList *next;
	for (GList *l = gtk_application_get_windows(app); l; l = next) {
		next = l->next;
		gtk_window_close(l->data);
	}
}

static void section(GMenu *menu, const char *const *items)
{
	g_autoptr(GMenu) s = g_menu_new();
	for (; *items; items += 2)
		g_menu_append(s, items[0], items[1]);
	g_menu_append_section(menu, NULL, G_MENU_MODEL(s));
}

static void startup(GApplication *app, gpointer u)
{
	static const GActionEntry actions[] = { { "about", about }, { "quit", quit } };
	static const struct { const char *action, *keys[2]; } accels[] = {
		{ "win.open", { "<Primary>o" } }, { "win.library", { "<Primary>l" } },
		{ "win.extract-all", { "<Primary>e" } }, { "win.extract", { "<Primary><Shift>e" } },
		{ "win.compare", { "<Primary>d" } }, { "win.edit", { "F2" } },
		{ "win.close", { "<Primary>w" } }, { "app.quit", { "<Primary>q" } },
	};
	g_action_map_add_action_entries(G_ACTION_MAP(app), actions, G_N_ELEMENTS(actions), app);
	for (gsize i = 0; i < G_N_ELEMENTS(accels); i++)
		gtk_application_set_accels_for_action(GTK_APPLICATION(app), accels[i].action, accels[i].keys);

	g_autoptr(GMenu) bar = g_menu_new(), file = g_menu_new(), package = g_menu_new(), help = g_menu_new();
	section(file, (const char *[]){ "_Open…", "win.open", "Open _Folder…", "win.library", NULL });
	section(file, (const char *[]){ "_Close", "win.close", "_Quit", "app.quit", NULL });
	section(package, (const char *[]){ "Extract _All…", "win.extract-all", "Extract _Selected…", "win.extract", NULL });
	section(package, (const char *[]){ "_Compare With…", "win.compare", "_Edit…", "win.edit", NULL });
	section(help, (const char *[]){ "_About", "app.about", NULL });
	g_menu_append_submenu(bar, "_File", G_MENU_MODEL(file));
	g_menu_append_submenu(bar, "_Package", G_MENU_MODEL(package));
	g_menu_append_submenu(bar, "_Help", G_MENU_MODEL(help));
	gtk_application_set_menubar(GTK_APPLICATION(app), G_MENU_MODEL(bar));
}

static void activate(GApplication *app, gpointer u)
{
	viewer_open(GTK_APPLICATION(app), NULL, NULL);
}

static void open_files(GApplication *app, GFile **files, int n, const char *hint, gpointer u)
{
	for (int i = 0; i < n; i++) {
		g_autofree char *path = g_file_get_path(files[i]);
		if (!path)
			g_printerr("opkview: only local files can be opened\n");
		else if (g_file_test(path, G_FILE_TEST_IS_DIR))
			library_open(GTK_APPLICATION(app), path);
		else
			viewer_open(GTK_APPLICATION(app), NULL, path);
	}
	if (!gtk_application_get_windows(GTK_APPLICATION(app)))
		activate(app, NULL);
}

int main(int argc, char **argv)
{
	g_autoptr(GtkApplication) app = gtk_application_new("io.github.szymor.opkview", G_APPLICATION_HANDLES_OPEN);
	g_application_set_option_context_parameter_string(G_APPLICATION(app), "[PACKAGE or FOLDER…]");
	g_signal_connect(app, "startup", G_CALLBACK(startup), NULL);
	g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
	g_signal_connect(app, "open", G_CALLBACK(open_files), NULL);
	return g_application_run(G_APPLICATION(app), argc, argv);
}
