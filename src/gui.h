#pragma once
#include <gtk/gtk.h>
#include "info.h"

/* Opens a package in target if that viewer is empty, or in a new window.
 * With path NULL, shows an empty viewer. */
void viewer_open(GtkApplication *app, GtkWindow *target, const char *path);
void library_open(GtkApplication *app, const char *dir);
/* Runs the dialog and calls done(user, path) after a package was written. */
void edit_dialog(GtkWindow *parent, OpkInfo *info,
	void (*done)(gpointer user, const char *path), gpointer user);

void show_error(GtkWindow *parent, const char *title, const char *detail);
gboolean ask(GtkWindow *parent, const char *question, const char *detail, const char *yes);
/* File chooser; returns a path to free, or NULL. */
char *choose_path(GtkWindow *parent, const char *title, GtkFileChooserAction action,
	const char *button, const char *suggest, gboolean opk_only);
/* Refuses absurd dimensions; shrinks to max pixels if max is not 0. */
GdkPixbuf *load_pixbuf(GBytes *data, int max);
GtkWidget *text_view(GtkWidget **scrolled);
void set_text(GtkWidget *view, const char *text);
