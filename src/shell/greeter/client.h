/* Asynchronous requests to andesite-sessiond; see sessiond.h. */
#pragma once
#include <gio/gio.h>

/* `args` ends with NULL. The reply is the strings after "ok". */
void   sessiond_call(GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data, const char *command, ...) G_GNUC_NULL_TERMINATED;
char **sessiond_call_finish(GAsyncResult *result, GError **error);
