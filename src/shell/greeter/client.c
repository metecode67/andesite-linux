#include "client.h"
#include "sessiond.h"
#include <gio/gunixsocketaddress.h>
#include <string.h>

/* One connection for the life of the program; sessiond closes with us. */
static GMutex lock;
static GSocket *sock;

static void wipe_strv(gpointer p)
{
	for (char **s = p; s && *s; s++)
		explicit_bzero(*s, strlen(*s));
	g_strfreev(p);
}

static void work(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) msg = g_byte_array_new();
	g_autofree char *buf = g_malloc(SESSIOND_MAX + 1);
	for (char **s = data; *s; s++)
		g_byte_array_append(msg, (const guint8 *)*s, strlen(*s) + 1);
	g_mutex_lock(&lock);
	if (!sock) {
		const char *path = g_getenv("ANDESITE_SESSIOND_SOCKET");
		g_autoptr(GSocketAddress) a = g_unix_socket_address_new(path ? path : SESSIOND_SOCKET);
		sock = g_socket_new(G_SOCKET_FAMILY_UNIX, G_SOCKET_TYPE_SEQPACKET, 0, &error);
		if (sock && !g_socket_connect(sock, a, NULL, &error))
			g_clear_object(&sock);
	}
	gssize n = -1;
	if (sock && g_socket_send(sock, (const char *)msg->data, msg->len, NULL, &error) >= 0)
		n = g_socket_receive(sock, buf, SESSIOND_MAX, NULL, &error);
	if (n <= 0)
		g_clear_object(&sock);
	g_mutex_unlock(&lock);
	explicit_bzero(msg->data, msg->len);
	if (n <= 0) {
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "The login service does not answer%s%s.",
					error ? ": " : "", error ? error->message : "");
		return;
	}
	buf[n] = 0;
	g_autoptr(GStrvBuilder) b = g_strv_builder_new();
	for (char *p = buf; p < buf + n; p += strlen(p) + 1)
		g_strv_builder_add(b, p);
	g_auto(GStrv) all = g_strv_builder_end(b);
	if (strcmp(all[0], "ok"))
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "%s", all[1] ? all[1] : "Failed.");
	else
		g_task_return_pointer(task, g_strdupv(all + 1), (GDestroyNotify)g_strfreev);
}

void sessiond_call(GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data, const char *command, ...)
{
	g_autoptr(GStrvBuilder) b = g_strv_builder_new();
	va_list ap;
	va_start(ap, command);
	for (const char *s = command; s; s = va_arg(ap, const char *))
		g_strv_builder_add(b, s);
	va_end(ap);
	g_autoptr(GTask) task = g_task_new(NULL, cancellable, callback, user_data);
	g_task_set_task_data(task, g_strv_builder_end(b), wipe_strv);
	g_task_run_in_thread(task, work);
}

char **sessiond_call_finish(GAsyncResult *result, GError **error)
{
	return g_task_propagate_pointer(G_TASK(result), error);
}
