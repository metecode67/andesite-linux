#pragma once
#include <gio/gio.h>

/* Answers programs that ask the desktop portal for dark or light, the accent colour and fonts. Both stay open. */
void portal_start(GDBusConnection *bus, GSettings *interface);
void portal_write_gtk3(gboolean dark);
