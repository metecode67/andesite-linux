/* The GPU probe answer the login screen leaves for the user's session. */
#include <pwd.h>
#include <glib/gstdio.h>
#include <unistd.h>

static char *cache_path;

static const char *test_cache_path(void) { return cache_path; }

/* The test runs as its own user; behave as if that user were the greeter. */
static struct passwd *fake_getpwnam(const char *name)
{
    static struct passwd p;
    (void)name;
    p.pw_uid = geteuid();
    return &p;
}

#define getpwnam fake_getpwnam
#define GPU_CACHE test_cache_path()
#define main supervisor_main
#include "session.c"
#undef main
#undef GPU_CACHE
#undef getpwnam

/* The other halves of andesite-session are not under test here. */
void config_write_labwc(void) {}
void config_write_foot(void) {}
void config_apply_displays(void) {}
void portal_start(GDBusConnection *bus, GSettings *interface) {}
void portal_write_gtk3(gboolean dark) {}

static gboolean wait_for_cache(void)
{
    gint64 end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (!g_file_test(cache_path, G_FILE_TEST_EXISTS)) {
        if (g_get_monotonic_time() >= end)
            return FALSE;
        g_usleep(1000);
    }
    return TRUE;
}

static void write_cache(const char *text)
{
    g_assert_true(g_file_set_contents(cache_path, text, -1, NULL));
    g_assert_cmpint(g_chmod(cache_path, 0644), ==, 0);
}

int main(void)
{
    g_autofree char *tmp = g_dir_make_tmp("andesite-gpu-test-XXXXXX", NULL);
    g_assert_nonnull(tmp);
    g_setenv("XDG_RUNTIME_DIR", tmp, TRUE);
    g_setenv("GSETTINGS_BACKEND", "memory", TRUE);
    cache_path = g_build_filename(tmp, "probe", NULL);

    g_autofree char *key = gpu_probe_key();
    g_assert_nonnull(key);
    g_assert_cmpuint(strlen(key), ==, 64);

    /* A file with another key is ignored. */
    g_autofree char *bad = g_strdup_printf("%064d 1\n", 0);
    write_cache(bad);
    gboolean render = FALSE;
    g_assert_false(gpu_cache_read(&render));

    /* A current answer is read, copied to the session and used once. */
    g_autofree char *answer = g_strdup_printf("%s 1\n", key);
    write_cache(answer);
    g_assert_true(gpu_cache_read(&render));
    g_assert_true(render);
    gpu_cache_load();
    g_assert_true(gpu_probe_wait());
    g_autofree char *session_answer = g_build_filename(session_dir(), GPU_ANSWER_FILE, NULL);
    g_assert_false(g_file_test(session_answer, G_FILE_TEST_EXISTS));

    /* A file other people can change is not trusted. */
    g_assert_cmpint(g_chmod(cache_path, 0666), ==, 0);
    g_assert_false(gpu_cache_read(&render));
    g_unlink(cache_path);

    /* The greeter's probe starts detached and writes a complete answer; the session
     * only uses it when it is there, and accepts either driver result. */
    g_assert_true(gpu_cache_probe_start());
    g_assert_true(wait_for_cache());
    g_assert_true(gpu_cache_read(&render));
    gboolean exists = render;
    gpu_cache_load();
    g_assert_cmpint(gpu_probe_wait(), ==, exists);

    g_unlink(cache_path);
    g_rmdir(tmp);
    g_print("ok\n");
    return 0;
}
