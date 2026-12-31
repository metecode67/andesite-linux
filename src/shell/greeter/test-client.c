/* A queued sessiond request must stop waiting when cancelled, authentication
 * replies delayed by sessiond's backoff must still arrive as the server's
 * error, a stuck service must time out in bounded time, and a later retry must
 * succeed on a fresh connection. */
#include "client.h"
#include "sessiond.h"
#include <glib/gstdio.h>
#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

typedef struct {
	gboolean done;
	char **reply;
	GError *error;
} Answer;

static void finished(GObject *source, GAsyncResult *result, gpointer data)
{
	Answer *a = data;
	g_assert_false(a->done);
	a->reply = sessiond_call_finish(result, &a->error);
	a->done = TRUE;
}

static gboolean wait_answer(Answer *a, gint64 timeout_us)
{
	for (gint64 end = g_get_monotonic_time() + timeout_us; !a->done && g_get_monotonic_time() < end; g_usleep(1000))
		g_main_context_iteration(NULL, FALSE);
	return a->done;
}

static int listen_on(const char *path)
{
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	g_assert_cmpint(fd, >=, 0);
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	g_assert_cmpuint(strlen(path), <, sizeof addr.sun_path);
	strcpy(addr.sun_path, path);
	g_assert_cmpint(bind(fd, (struct sockaddr *)&addr, sizeof addr), ==, 0);
	g_assert_cmpint(listen(fd, 4), ==, 0);
	return fd;
}

static int accept_client(int listener)
{
	struct pollfd p = { .fd = listener, .events = POLLIN };
	int r;
	do
		r = poll(&p, 1, 2000);
	while (r < 0 && errno == EINTR);
	g_assert_cmpint(r, >, 0);
	int fd = accept(listener, NULL, NULL);
	g_assert_cmpint(fd, >=, 0);
	return fd;
}

static void read_request(int fd, char *buf, gsize size)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };
	int r;
	do
		r = poll(&p, 1, 2000);
	while (r < 0 && errno == EINTR);
	g_assert_cmpint(r, >, 0);
	ssize_t n = recv(fd, buf, size, 0);
	g_assert_cmpint(n, >, 0);
	buf[n] = 0;
}

static void send_reply(int fd, const char *data, gsize len)
{
	g_assert_cmpint(send(fd, data, len, MSG_NOSIGNAL), ==, (ssize_t)len);
}

static void expect_error(Answer *a, GIOErrorEnum code, const char *message)
{
	g_assert_true(a->done);
	g_assert_null(a->reply);
	g_assert_nonnull(a->error);
	g_assert_true(g_error_matches(a->error, G_IO_ERROR, code));
	if (message)
		g_assert_cmpstr(a->error->message, ==, message);
	g_clear_error(&a->error);
}

int main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_autofree char *dir = g_dir_make_tmp("andesite-sessiond-XXXXXX", NULL);
	g_assert_nonnull(dir);
	g_autofree char *path = g_build_filename(dir, "s", NULL);
	g_setenv("ANDESITE_SESSIOND_SOCKET", path, TRUE);
	int listener = listen_on(path);
	char request[SESSIOND_MAX + 1];

	/* Cancelling a request stuck on a silent service releases the connection at once. */
	g_autoptr(GCancellable) cancel = g_cancellable_new();
	Answer first = { 0 };
	sessiond_call(cancel, finished, &first, "login", "alice", "secret", "andesite", NULL);
	int conn = accept_client(listener);
	read_request(conn, request, sizeof request - 1);
	g_assert_cmpstr(request, ==, "login");
	g_assert_false(first.done);
	gint64 start = g_get_monotonic_time();
	g_cancellable_cancel(cancel);
	g_assert_true(wait_answer(&first, 2 * G_USEC_PER_SEC));
	g_assert_cmpint(g_get_monotonic_time() - start, <, 2 * G_USEC_PER_SEC);
	expect_error(&first, G_IO_ERROR_CANCELLED, NULL);
	close(conn);

	/* A request queued behind another one is also released promptly when cancelled. */
	Answer active = { 0 }, queued = { 0 };
	g_autoptr(GCancellable) queued_cancel = g_cancellable_new();
	sessiond_call(NULL, finished, &active, "users", NULL);
	conn = accept_client(listener);
	read_request(conn, request, sizeof request - 1);
	g_assert_cmpstr(request, ==, "users");
	sessiond_call(queued_cancel, finished, &queued, "login", "alice", "secret", "andesite", NULL);
	g_usleep(50000); /* the second worker is waiting for the single connection */
	start = g_get_monotonic_time();
	g_cancellable_cancel(queued_cancel);
	g_assert_true(wait_answer(&queued, 2 * G_USEC_PER_SEC));
	g_assert_cmpint(g_get_monotonic_time() - start, <, 2 * G_USEC_PER_SEC);
	g_assert_false(active.done);
	expect_error(&queued, G_IO_ERROR_CANCELLED, NULL);
	static const char users_reply[] = "ok\0alice\0Alice\0";
	send_reply(conn, users_reply, sizeof users_reply - 1);
	g_assert_true(wait_answer(&active, G_USEC_PER_SEC));
	g_assert_null(active.error);
	g_assert_nonnull(active.reply);
	g_assert_cmpstr(active.reply[0], ==, "alice");
	g_assert_cmpstr(active.reply[1], ==, "Alice");
	g_assert_null(active.reply[2]);
	g_strfreev(active.reply);
	/* The successful reply keeps the shared connection for the next request. */

	/* A 6 s failed-login backoff reply is a password error, not a timeout. */
	Answer delayed6 = { 0 };
	start = g_get_monotonic_time();
	sessiond_call(NULL, finished, &delayed6, "login", "alice", "wrong", "andesite", NULL);
	read_request(conn, request, sizeof request - 1);
	g_assert_cmpstr(request, ==, "login");
	g_usleep(6 * G_USEC_PER_SEC);
	static const char wrong_reply[] = "error\0The password is wrong. Please try again.\0";
	send_reply(conn, wrong_reply, sizeof wrong_reply - 1);
	g_assert_true(wait_answer(&delayed6, 2 * G_USEC_PER_SEC));
	gint64 elapsed = g_get_monotonic_time() - start;
	g_assert_cmpint(elapsed, >=, 6 * G_USEC_PER_SEC - 100000);
	g_assert_cmpint(elapsed, <, 10 * G_USEC_PER_SEC);
	expect_error(&delayed6, G_IO_ERROR_PERMISSION_DENIED, "The password is wrong. Please try again.");

	/* The full 10 s design window also arrives as the server's error. */
	Answer delayed10 = { 0 };
	start = g_get_monotonic_time();
	sessiond_call(NULL, finished, &delayed10, "setup-done", "alice", "wrong", "andesite", "blue", "dark", "no", NULL);
	read_request(conn, request, sizeof request - 1);
	g_assert_cmpstr(request, ==, "setup-done");
	g_usleep(10 * G_USEC_PER_SEC);
	static const char locked_reply[] = "error\0The account is locked.\0";
	send_reply(conn, locked_reply, sizeof locked_reply - 1);
	g_assert_true(wait_answer(&delayed10, 2 * G_USEC_PER_SEC));
	elapsed = g_get_monotonic_time() - start;
	g_assert_cmpint(elapsed, >=, 10 * G_USEC_PER_SEC - 100000);
	g_assert_cmpint(elapsed, <, 15 * G_USEC_PER_SEC);
	expect_error(&delayed10, G_IO_ERROR_PERMISSION_DENIED, "The account is locked.");

	/* A genuinely silent service still times out the ordinary request below the 5 s deadline. */
	Answer silent = { 0 };
	start = g_get_monotonic_time();
	sessiond_call(NULL, finished, &silent, "status", NULL);
	read_request(conn, request, sizeof request - 1);
	g_assert_cmpstr(request, ==, "status");
	g_assert_true(wait_answer(&silent, 8 * G_USEC_PER_SEC));
	elapsed = g_get_monotonic_time() - start;
	g_assert_cmpint(elapsed, >=, 4 * G_USEC_PER_SEC + 800000);
	g_assert_cmpint(elapsed, <, 8 * G_USEC_PER_SEC);
	expect_error(&silent, G_IO_ERROR_TIMED_OUT, "The login service does not answer in time.");
	close(conn); /* the client dropped its timed-out connection */

	/* The timed-out connection is gone; a retry opens a fresh one. */
	Answer retry = { 0 };
	sessiond_call(NULL, finished, &retry, "status", NULL);
	conn = accept_client(listener);
	read_request(conn, request, sizeof request - 1);
	g_assert_cmpstr(request, ==, "status");
	static const char status_reply[] = "ok\0\0alice\0andesite\0";
	send_reply(conn, status_reply, sizeof status_reply - 1);
	g_assert_true(wait_answer(&retry, G_USEC_PER_SEC));
	g_assert_null(retry.error);
	g_assert_nonnull(retry.reply);
	g_assert_cmpstr(retry.reply[0], ==, "");
	g_assert_cmpstr(retry.reply[1], ==, "alice");
	g_assert_cmpstr(retry.reply[2], ==, "andesite");
	g_strfreev(retry.reply);

	close(conn);
	close(listener);
	g_assert_cmpint(g_unlink(path), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
	g_print("ok\n");
	return 0;
}
