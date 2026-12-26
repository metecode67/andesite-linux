#include "private.h"

void andesite_early_init(void)
{
    /* The keyfile backend needs no extra service, and its file is easy to back up. */
    g_setenv("GSETTINGS_BACKEND", "keyfile", FALSE);
}

GSettings *andesite_settings(void)
{
    static GSettings *settings;
    if (!settings)
        settings = g_settings_new("org.andesite.desktop");
    return settings;
}

static void on_startup(GApplication *app, gpointer data) { andesite_init(); }

AdwApplication *andesite_application_new(const char *id, GApplicationFlags flags)
{
    andesite_early_init();
    AdwApplication *app = adw_application_new(id, flags);
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    return app;
}
