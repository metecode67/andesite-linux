#pragma once
#include "andesite.h"

#define SYSTEM_NAME  "org.andesite.System1"
#define SYSTEM_PATH  "/org/andesite/System1"
#define SHELL_NAME   "org.andesite.Shell1"
#define SHELL_PATH   "/org/andesite/Shell1"
#define ERROR_PREFIX "org.andesite.Error."

typedef void (*AndesiteBusFunc)(GDBusConnection *bus, gpointer data);
/* Ask for a bus without blocking; `fn` runs on the main loop, with NULL if there is no bus. */
void andesite_system_bus_async(AndesiteBusFunc fn, gpointer data);
void andesite_session_bus_async(AndesiteBusFunc fn, gpointer data);
