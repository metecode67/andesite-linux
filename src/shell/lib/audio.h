/* Sound devices and playing programs, live from PipeWire. Without WirePlumber's library at
 * build time, or while PipeWire is not running, there is simply nothing in the lists. */
#pragma once
#include <glib-object.h>

G_BEGIN_DECLS

typedef enum { ANDESITE_AUDIO_OUTPUT, ANDESITE_AUDIO_INPUT, ANDESITE_AUDIO_STREAM } AndesiteAudioKind;

typedef struct {
    guint id;
    char *name;            /* "Built-in Speakers"; for a stream, the program */
    char *icon;            /* themed icon name */
    double volume;         /* 0 to 1 and above, on the scale people expect (cubic) */
    gboolean muted;
    gboolean is_default;
} AndesiteAudioNode;

#define ANDESITE_TYPE_AUDIO (andesite_audio_get_type())
G_DECLARE_FINAL_TYPE(AndesiteAudio, andesite_audio, ANDESITE, AUDIO, GObject)

/* The shared object; do not unref. Emits "changed" when anything below may have changed. */
AndesiteAudio *andesite_audio_get(void);
gboolean   andesite_audio_available(AndesiteAudio *self);
/* AndesiteAudioNode, by name; free with g_ptr_array_unref(). */
GPtrArray *andesite_audio_list(AndesiteAudio *self, AndesiteAudioKind kind);
/* The default device of a kind; FALSE when there is none. Do not free the strings. */
gboolean   andesite_audio_get_default(AndesiteAudio *self, AndesiteAudioKind kind, AndesiteAudioNode *out);
/* A node name or icon from another program: valid UTF-8, at most max bytes, or NULL if empty. Free with g_free(). */
char      *andesite_audio_text(const char *text, gsize max);
void       andesite_audio_set_volume(AndesiteAudio *self, guint id, double volume);
void       andesite_audio_set_muted(AndesiteAudio *self, guint id, gboolean muted);
void       andesite_audio_set_default(AndesiteAudio *self, guint id);

G_END_DECLS
