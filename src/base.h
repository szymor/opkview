/* GLib, or our small replacement for the parts of it that the core uses. */
#pragma once
#ifdef OPK_GLITE
#include "glite.h"
#else
#include <gio/gio.h>
#endif
#include <sys/stat.h>

#ifdef _WIN32
/* same values and spelling as in squashfuse's win32.h */
#ifndef S_IFLNK
#define S_IFLNK 0120000
#endif
#ifndef S_ISLNK
#define S_ISLNK(_m) (((_m) & S_IFMT) == S_IFLNK)
#endif
#endif
