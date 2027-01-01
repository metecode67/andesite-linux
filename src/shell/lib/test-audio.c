/* Starting a desktop before PipeWire must work even without a session bus. */
#include "audio.h"
#include <gio/gio.h>
#include <glib/gstdio.h>

static void offline(gconstpointer scenario)
{
    /* The audio object and PipeWire configuration are process-wide. */
    if (!g_test_subprocess()) {
        g_test_trap_subprocess(NULL, 5 * G_USEC_PER_SEC, 0);
        g_test_trap_assert_passed();
        return;
    }
    g_autofree char *dir = g_dir_make_tmp("andesite-audio-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_setenv("XDG_RUNTIME_DIR", dir, TRUE);
    g_setenv("PIPEWIRE_RUNTIME_DIR", dir, TRUE);
    g_setenv("PIPEWIRE_CONFIG_DIR", dir, TRUE);
    g_setenv("PIPEWIRE_CONFIG_NAME", "client.conf", TRUE);
    g_unsetenv("PIPEWIRE_REMOTE");
    g_unsetenv("PIPEWIRE_FD");
    g_autofree char *socket = g_build_filename(dir, "pipewire-0", NULL);
    g_autofree char *conf = g_build_filename(dir, "client.conf", NULL);
    gboolean missing_spa = !g_strcmp0(scenario, "missing-spa");
    if (scenario)
        g_assert_true(g_file_set_contents(socket, "", 0, NULL));
    if (missing_spa) {
        g_assert_true(g_file_set_contents(conf, "context.properties = {}\n", -1, NULL));
        g_setenv("SPA_PLUGIN_DIR", dir, TRUE);
    }

    AndesiteAudio *audio = andesite_audio_get();
    g_assert_false(andesite_audio_available(audio));
    for (AndesiteAudioKind k = ANDESITE_AUDIO_OUTPUT; k <= ANDESITE_AUDIO_STREAM; k++) {
        g_autoptr(GPtrArray) nodes = andesite_audio_list(audio, k);
        g_assert_cmpuint(nodes->len, ==, 0);
        AndesiteAudioNode node;
        g_assert_false(andesite_audio_get_default(audio, k, &node));
    }
    andesite_audio_set_volume(audio, 0, 0.5);
    andesite_audio_set_muted(audio, 0, TRUE);
    andesite_audio_set_default(audio, 0);
    if (scenario)
        g_assert_cmpint(g_unlink(socket), ==, 0);
    if (missing_spa)
        g_assert_cmpint(g_unlink(conf), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void stale_socket(gconstpointer data)
{
    if (!g_test_subprocess()) {
        g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
        g_test_trap_assert_passed();
        return;
    }
    g_autofree char *dir = g_dir_make_tmp("andesite-audio-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_setenv("XDG_RUNTIME_DIR", dir, TRUE);
    g_setenv("PIPEWIRE_RUNTIME_DIR", dir, TRUE);
    /* Use the installed PipeWire configuration, as on a real desktop. */
    g_unsetenv("PIPEWIRE_CONFIG_DIR");
    g_unsetenv("PIPEWIRE_CONFIG_NAME");
    g_unsetenv("SPA_PLUGIN_DIR");
    g_unsetenv("PIPEWIRE_REMOTE");
    g_unsetenv("PIPEWIRE_FD");
    g_autofree char *socket = g_build_filename(dir, "pipewire-0", NULL);
    g_assert_true(g_file_set_contents(socket, "", 0, NULL));

    AndesiteAudio *audio = andesite_audio_get();
    g_assert_false(andesite_audio_available(audio));
    GMainContext *context = g_main_context_default();
    gint64 start = g_get_monotonic_time(), end = start + 8 * G_USEC_PER_SEC;
    gboolean quiet = FALSE;
    while (g_get_monotonic_time() < end) {
        while (g_main_context_iteration(context, FALSE))
            ;
        gint timeout = -1;
        g_main_context_query(context, G_PRIORITY_DEFAULT, &timeout, NULL, 0);
        if (g_get_monotonic_time() - start > G_USEC_PER_SEC && timeout < 0) {
            quiet = TRUE;
            break;
        }
        g_usleep(20000);
    }
    g_assert_false(andesite_audio_available(audio));
    g_assert_true(quiet); /* retries stop when no server is listening */
    g_assert_cmpint(g_unlink(socket), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_text(void)
{
    char *bad = andesite_audio_text("bad\xffname", 128);
    g_assert_nonnull(bad);
    g_assert_true(g_utf8_validate(bad, -1, NULL));
    g_assert_nonnull(strstr(bad, "bad"));
    g_assert_nonnull(strstr(bad, "name"));
    (void)g_utf8_collate(bad, "good");
    g_free(bad);

    char *ctrl = andesite_audio_text("  a\nb\tc  ", 128);
    g_assert_cmpstr(ctrl, ==, "a b c");
    g_free(ctrl);
    char *long_name = g_strnfill(300, 'x');
    char *cut = andesite_audio_text(long_name, 16);
    g_assert_nonnull(cut);
    g_assert_cmpuint(strlen(cut), <=, 16);
    g_free(cut);
    g_free(long_name);
    char *multi = andesite_audio_text("éééé", 5);
    g_assert_cmpstr(multi, ==, "éé");
    g_assert_true(g_utf8_validate(multi, -1, NULL));
    g_free(multi);
    g_assert_null(andesite_audio_text("", 16));
    g_assert_null(andesite_audio_text(NULL, 16));
    g_assert_null(andesite_audio_text("   ", 16));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_data_func("/audio/no-server", NULL, offline);
    g_test_add_data_func("/audio/missing-client-config", "missing-client-config", offline);
    g_test_add_data_func("/audio/missing-spa", "missing-spa", offline);
    g_test_add_data_func("/audio/stale-socket", NULL, stale_socket);
    g_test_add_func("/audio/text", test_text);
    return g_test_run();
}
