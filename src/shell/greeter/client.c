#include "client.h"
#include "sessiond.h"
#include <gio/gunixsocketaddress.h>
#include <string.h>

/* The service is local and answers a request with one small packet; five
 * seconds is long enough for crypt() on a slow machine and short enough that a
 * stuck service does not block the greeter or the first-start assistant. */
#define SESSIOND_TIMEOUT_US (5 * G_USEC_PER_SEC)

/* A failed login or setup-done is deliberately answered after a 1..10 s
 * backoff (see sessiond.c), plus crypt() time. Allow for that full design
 * window and for waiting behind one 5 s request on the single connection. */
#define SESSIOND_AUTH_TIMEOUT_US (20 * G_USEC_PER_SEC)

/* One connection for the life of the program; sessiond closes with us. */
static GMutex lock;
static GCond cond;
static gboolean locked;
static GSocket *sock;

static void wipe_strv(gpointer p)
{
	for (char **s = p; s && *s; s++)
		explicit_bzero(*s, strlen(*s));
	g_strfreev(p);
}

/* login and setup-done are the two requests sessiond may answer after its
 * authentication backoff. */
static gboolean auth_request(char **args)
{
	return args && args[0] &&
	       (g_str_equal(args[0], "login") || g_str_equal(args[0], "setup-done"));
}

static void lock_wake(GCancellable *cancellable, gpointer data)
{
	g_mutex_lock(&lock);
	g_cond_broadcast(&cond);
	g_mutex_unlock(&lock);
}

/* Take the connection for one request, giving up when the request is
 * cancelled or its deadline passes. */
static gboolean lock_socket(gint64 deadline, GCancellable *cancellable, GError **error)
{
	if (g_cancellable_set_error_if_cancelled(cancellable, error))
		return FALSE;
	gulong handler = cancellable ? g_cancellable_connect(cancellable, G_CALLBACK(lock_wake), NULL, NULL) : 0;
	gboolean ok = FALSE;
	g_mutex_lock(&lock);
	for (;;) {
		if (g_cancellable_set_error_if_cancelled(cancellable, error))
			break;
		if (!locked) {
			locked = TRUE;
			ok = TRUE;
			break;
		}
		if (g_get_monotonic_time() >= deadline) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "Socket I/O timed out");
			break;
		}
		g_cond_wait_until(&cond, &lock, deadline);
	}
	g_mutex_unlock(&lock);
	if (handler)
		g_cancellable_disconnect(cancellable, handler);
	return ok;
}

static void unlock_socket(void)
{
	g_mutex_lock(&lock);
	locked = FALSE;
	g_cond_broadcast(&cond);
	g_mutex_unlock(&lock);
}

static gboolean wait_socket(GSocket *socket, GIOCondition condition, gint64 deadline,
			    GCancellable *cancellable, GError **error)
{
	if (g_cancellable_set_error_if_cancelled(cancellable, error))
		return FALSE;
	gint64 remaining = deadline - g_get_monotonic_time();
	if (remaining <= 0) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "Socket I/O timed out");
		return FALSE;
	}
	gint64 wait_us = ((remaining + 999) / 1000) * 1000;
	return g_socket_condition_timed_wait(socket, condition, wait_us, cancellable, error);
}

static gboolean open_socket(GSocketAddress *address, gint64 deadline, GCancellable *cancellable, GError **error)
{
	sock = g_socket_new(G_SOCKET_FAMILY_UNIX, G_SOCKET_TYPE_SEQPACKET, 0, error);
	if (!sock)
		return FALSE;
	g_socket_set_blocking(sock, FALSE);
	if (!g_socket_connect(sock, address, NULL, error)) {
		if (!error || !*error || !g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_PENDING)) {
			g_clear_object(&sock);
			return FALSE;
		}
		g_clear_error(error);
		if (!wait_socket(sock, G_IO_OUT, deadline, cancellable, error) ||
		    !g_socket_check_connect_result(sock, error)) {
			g_clear_object(&sock);
			return FALSE;
		}
	}
	return TRUE;
}

static gboolean send_request(GSocket *socket, const guint8 *data, gsize len, gint64 deadline,
			     GCancellable *cancellable, GError **error)
{
	for (;;) {
		if (!wait_socket(socket, G_IO_OUT, deadline, cancellable, error))
			return FALSE;
		gssize n = g_socket_send_with_blocking(socket, (const gchar *)data, len, FALSE, cancellable, error);
		if (n >= 0) {
			if ((gsize)n == len)
				return TRUE;
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Could not send the request");
			return FALSE;
		}
		if (!error || !*error || !g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK))
			return FALSE;
		g_clear_error(error);
	}
}

static gssize receive_reply(GSocket *socket, gchar *buf, gsize size, gint64 deadline,
			    GCancellable *cancellable, GError **error)
{
	for (;;) {
		if (!wait_socket(socket, G_IO_IN, deadline, cancellable, error))
			return -1;
		gssize n = g_socket_receive_with_blocking(socket, buf, size, FALSE, cancellable, error);
		if (n >= 0)
			return n;
		if (!error || !*error || !g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK))
			return -1;
		g_clear_error(error);
	}
}

static void work(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) msg = g_byte_array_new();
	g_autofree char *buf = g_malloc(SESSIOND_MAX + 1);
	for (char **s = data; *s; s++)
		g_byte_array_append(msg, (const guint8 *)*s, strlen(*s) + 1);
	gint64 timeout_us = auth_request(data) ? SESSIOND_AUTH_TIMEOUT_US : SESSIOND_TIMEOUT_US;
	gint64 deadline = g_get_monotonic_time() + timeout_us;
	gssize n = -1;
	if (lock_socket(deadline, cancellable, &error)) {
		if (!g_cancellable_set_error_if_cancelled(cancellable, &error)) {
			if (!sock) {
				const char *path = g_getenv("ANDESITE_SESSIOND_SOCKET");
				g_autoptr(GSocketAddress) a = g_unix_socket_address_new(path ? path : SESSIOND_SOCKET);
				open_socket(a, deadline, cancellable, &error);
			}
			if (sock && send_request(sock, msg->data, msg->len, deadline, cancellable, &error))
				n = receive_reply(sock, buf, SESSIOND_MAX, deadline, cancellable, &error);
		}
		if (n <= 0)
			g_clear_object(&sock);
		unlock_socket();
	}
	explicit_bzero(msg->data, msg->len);
	if (n <= 0) {
		if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
			g_task_return_error(task, g_steal_pointer(&error));
		else if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
			g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_TIMED_OUT,
						"The login service does not answer in time.");
		else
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
