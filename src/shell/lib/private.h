#pragma once
#include "andesite.h"

#define SYSTEM_NAME  "org.andesite.System1"
#define SYSTEM_PATH  "/org/andesite/System1"
#define SHELL_NAME   "org.andesite.Shell1"
#define SHELL_PATH   "/org/andesite/Shell1"
#define ERROR_PREFIX "org.andesite.Error."

GDBusConnection *andesite_system_bus(void);   /* may be NULL */
GDBusConnection *andesite_session_bus(void);  /* may be NULL */
