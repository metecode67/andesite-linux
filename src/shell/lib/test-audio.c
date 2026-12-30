/* Starting a desktop before PipeWire must work even without a session bus. */
#include "audio.h"
#include <gio/gio.h>
#include <glib/gstdio.h>

static void no_server(void)
{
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
}

int main(int argc, char **argv)
{
    g_autofree char *dir = g_dir_make_tmp("andesite-audio-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_setenv("XDG_RUNTIME_DIR", dir, TRUE);
    g_setenv("PIPEWIRE_RUNTIME_DIR", dir, TRUE);
    g_setenv("PIPEWIRE_CONFIG_DIR", dir, TRUE);
    g_setenv("SPA_PLUGIN_DIR", dir, TRUE);
    g_unsetenv("PIPEWIRE_REMOTE");
    g_unsetenv("PIPEWIRE_FD");
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/audio/no-server", no_server);
    int result = g_test_run();
    g_rmdir(dir);
    return result;
}
