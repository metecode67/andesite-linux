#include "browser.h"
#include <gio/gdesktopappinfo.h>

static const char *const web_types[] = { "x-scheme-handler/http", "x-scheme-handler/https", "text/html", "application/xhtml+xml" };

static gboolean is_ours(GAppInfo *app)
{
    return app && g_strcmp0(g_app_info_get_id(app), "org.andesite.Browser.desktop") == 0;
}

static GAppInfo *default_for(const char *type)
{
    const char *prefix = "x-scheme-handler/";
    return g_str_has_prefix(type, prefix) ? g_app_info_get_default_for_uri_scheme(type + strlen(prefix))
                                          : g_app_info_get_default_for_type(type, FALSE);
}

static gboolean is_default(void)
{
    for (gsize i = 0; i < G_N_ELEMENTS(web_types); i++) {
        g_autoptr(GAppInfo) app = default_for(web_types[i]);
        if (!is_ours(app))
            return FALSE;
    }
    return TRUE;
}

/* Default-browser associations are process-wide, not dialog-local. Keep a
 * non-owning list of live rows, all managed on the GTK thread. A user-started
 * write must finish even when the initiating settings dialog is closed. */
static GList *default_rows;
static gboolean writing_default;

static void row_destroyed(gpointer data, GObject *row)
{
    default_rows = g_list_remove(default_rows, row);
}

typedef struct {
    GWeakRef row, button;
    GCancellable *cancel;
} DefaultTask;

typedef struct {
    gboolean ours;
    char *failure;
} DefaultResult;

static void default_result_free(gpointer data)
{
    DefaultResult *r = data;
    if (!r)
        return;
    g_free(r->failure);
    g_free(r);
}

static void default_task_free(DefaultTask *t)
{
    g_weak_ref_clear(&t->row);
    g_weak_ref_clear(&t->button);
    g_clear_object(&t->cancel);
    g_free(t);
}

static void cancel_task(gpointer data)
{
    GCancellable *cancel = data;
    g_cancellable_cancel(cancel);
    g_object_unref(cancel);
}

static DefaultTask *default_task_new(GtkWidget *row, GtkWidget *button)
{
    DefaultTask *t = g_new0(DefaultTask, 1);
    g_weak_ref_init(&t->row, row);
    g_weak_ref_init(&t->button, button);
    GCancellable *cancel = g_cancellable_new();
    t->cancel = g_object_ref(cancel);
    g_object_set_data_full(G_OBJECT(row), "default-cancel", cancel, cancel_task);
    return t;
}

static void set_default_row(GtkWidget *row, GtkWidget *button, gboolean ours)
{
    gtk_widget_set_visible(button, !ours);
    gtk_widget_set_sensitive(button, TRUE);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), ours ? "Links open here" : "Another browser opens links");
}

static void default_check_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
    (void)source;
    (void)data;
    (void)cancellable;
    if (g_task_return_error_if_cancelled(task))
        return;
    gboolean ours = is_default();
    if (g_task_return_error_if_cancelled(task))
        return;
    g_task_return_boolean(task, ours);
}

static void on_default_checked(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    DefaultTask *t = data;
    g_autoptr(GError) error = NULL;
    gboolean ours = g_task_propagate_boolean(G_TASK(result), &error);
    if (!error) {
        GtkWidget *row = g_weak_ref_get(&t->row);
        GtkWidget *button = g_weak_ref_get(&t->button);
        if (row && button && !g_cancellable_is_cancelled(t->cancel) &&
            g_object_get_data(G_OBJECT(row), "default-cancel") == t->cancel) {
            g_object_set_data(G_OBJECT(row), "default-cancel", NULL);
            g_object_set_data(G_OBJECT(row), "default-busy", NULL);
            set_default_row(row, button, ours);
        }
        g_clear_object(&row);
        g_clear_object(&button);
    }
    default_task_free(t);
}

static void set_writing_row(GtkWidget *row)
{
    GtkWidget *button = g_object_get_data(G_OBJECT(row), "button");
    /* Any outstanding status check started before the current write. */
    g_object_set_data(G_OBJECT(row), "default-cancel", NULL);
    g_object_set_data(G_OBJECT(row), "default-busy", GINT_TO_POINTER(1));
    gtk_widget_set_visible(button, TRUE);
    gtk_widget_set_sensitive(button, FALSE);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), "Making default…");
}

static void check_default_status(GtkWidget *row)
{
    default_rows = g_list_prepend(default_rows, row);
    g_object_weak_ref(G_OBJECT(row), row_destroyed, NULL);
    if (writing_default) {
        set_writing_row(row);
        return;
    }
    GtkWidget *button = g_object_get_data(G_OBJECT(row), "button");
    g_object_set_data(G_OBJECT(row), "default-busy", GINT_TO_POINTER(1));
    gtk_widget_set_visible(button, FALSE);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), "Checking…");
    DefaultTask *t = default_task_new(row, button);
    g_autoptr(GTask) task = g_task_new(NULL, t->cancel, on_default_checked, t);
    g_task_run_in_thread(task, default_check_worker);
}

static void default_write_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
    (void)source;
    (void)data;
    (void)cancellable;
    DefaultResult *r = g_new0(DefaultResult, 1);
    g_autoptr(GDesktopAppInfo) app = g_desktop_app_info_new("org.andesite.Browser.desktop");
    if (!app)
        r->failure = g_strdup("Could not find Andesite Browser's desktop entry");
    for (gsize i = 0; app && i < G_N_ELEMENTS(web_types); i++) {
        g_autoptr(GError) error = NULL;
        if (!g_app_info_set_as_default_for_type(G_APP_INFO(app), web_types[i], &error) && !r->failure)
            r->failure = g_strdup(error ? error->message : "Could not make Andesite Browser the default");
    }
    r->ours = is_default();
    g_task_return_pointer(task, r, default_result_free);
}

static void on_default_done(GObject *source, GAsyncResult *result, gpointer data)
{
    DefaultResult *r = g_task_propagate_pointer(G_TASK(result), NULL);
    writing_default = FALSE;
    /* Snapshot live rows with strong refs during updates; the stored list
     * never holds any dialog alive. */
    g_autoptr(GPtrArray) rows = g_ptr_array_new_with_free_func(g_object_unref);
    for (GList *l = default_rows; l; l = l->next)
        g_ptr_array_add(rows, g_object_ref(l->data));
    for (guint i = 0; i < rows->len; i++) {
        GtkWidget *row = g_ptr_array_index(rows, i);
        GtkWidget *button = g_object_get_data(G_OBJECT(row), "button");
        g_object_set_data(G_OBJECT(row), "default-busy", NULL);
        set_default_row(row, button, r->ours);
    }
    /* Report a failure on the initiating row if it is still alive, otherwise
     * on another open settings row. Never show duplicate toasts. */
    GWeakRef *origin = data;
    g_autoptr(GtkWidget) row = g_weak_ref_get(origin);
    if (!row && rows->len)
        row = g_object_ref(g_ptr_array_index(rows, 0));
    if (row && r->failure)
        andesite_toast(g_object_get_data(G_OBJECT(row), "button"), "%s", r->failure);
    g_weak_ref_clear(origin);
    g_free(origin);
    default_result_free(r);
    g_application_release(G_APPLICATION(source));
}

static void on_default(GtkButton *b, GtkWidget *row)
{
    if (writing_default || g_object_get_data(G_OBJECT(row), "default-busy") ||
        !gtk_widget_get_visible(GTK_WIDGET(b)))
        return;
    writing_default = TRUE;
    for (GList *l = default_rows; l; l = l->next)
        set_writing_row(l->data);
    GWeakRef *origin = g_new0(GWeakRef, 1);
    g_weak_ref_init(origin, row);
    GApplication *app = G_APPLICATION(browser_app());
    /* Closing the last window must not abandon a committed choice partway
     * through updating its associations. Only status reads are cancellable. */
    g_application_hold(app);
    g_autoptr(GTask) task = g_task_new(app, NULL, on_default_done, origin);
    g_task_run_in_thread(task, default_write_worker);
}

void browser_refresh_blocking(const char *origin, BrowserTab *except)
{
    for (GList *l = gtk_application_get_windows(GTK_APPLICATION(browser_app())); l; l = l->next) {
        if (!BROWSER_IS_WINDOW(l->data))
            continue;
        AdwTabView *tabs = browser_window_tabs(BROWSER_WINDOW(l->data));
        for (int i = 0; i < adw_tab_view_get_n_pages(tabs); i++) {
            AdwTabPage *page = adw_tab_view_get_nth_page(tabs, i);
            BrowserTab *tab = BROWSER_TAB(adw_tab_page_get_child(page));
            if (tab == except)
                continue;
            if (origin) {
                g_autofree char *other = origin_of(browser_tab_uri(tab));
                if (g_strcmp0(origin, other))
                    continue;
            }
            browser_tab_refresh_filter(tab);
        }
    }
}

/* An open Settings dialog in another window shows the same process-wide
 * switch. Keep only borrowed rows; take refs while emitting their notify. */
static GList *block_rows;

static void block_row_gone(gpointer data, GObject *row)
{
    block_rows = g_list_remove(block_rows, row);
}

static void sync_block_rows(AdwSwitchRow *source, gboolean on)
{
    g_autoptr(GPtrArray) rows = g_ptr_array_new_with_free_func(g_object_unref);
    for (GList *l = block_rows; l; l = l->next)
        if (l->data != source)
            g_ptr_array_add(rows, g_object_ref(l->data));
    for (guint i = 0; i < rows->len; i++) {
        AdwSwitchRow *row = g_ptr_array_index(rows, i);
        if (adw_switch_row_get_active(row) == on)
            continue;
        g_object_set_data(G_OBJECT(row), "sync-block", GINT_TO_POINTER(1));
        adw_switch_row_set_active(row, on);
        g_object_set_data(G_OBJECT(row), "sync-block", NULL);
    }
}

static void on_engine(AdwComboRow *row, GParamSpec *spec, gpointer data) { pref_set("search", search_engines[adw_combo_row_get_selected(row)].id); }

static void on_switch(AdwSwitchRow *row, GParamSpec *spec, const char *key)
{
    if (g_object_get_data(G_OBJECT(row), "sync-block"))
        return;
    gboolean on = adw_switch_row_get_active(row);
    pref_set(key, on ? "true" : "false");
    if (on && g_str_equal(key, "restore"))
        session_changed();
    else if (g_str_equal(key, "block")) {
        browser_refresh_blocking(NULL, NULL);
        sync_block_rows(row, on);
    }
}

static void on_clear_data(GtkButton *b, gpointer data)
{
    browser_clear_website_data(GTK_WIDGET(b));
}

static void on_clear_sites(GtkButton *b, gpointer data)
{
    store_forget_sites();
    browser_refresh_blocking(NULL, NULL); /* site exceptions were removed too */
    andesite_toast(GTK_WIDGET(b), "All sites have to ask again");
}

static GtkWidget *button_row(const char *title, const char *text, const char *label, GCallback fn)
{
    GtkWidget *row = adw_action_row_new(), *b = gtk_button_new_with_label(label);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), text);
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    g_signal_connect(b, "clicked", fn, row);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), b);
    g_object_set_data(G_OBJECT(row), "button", b);
    return row;
}

static GtkWidget *switch_row(const char *title, const char *text, const char *key)
{
    GtkWidget *row = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), text);
    adw_switch_row_set_active(ADW_SWITCH_ROW(row), pref_bool(key, TRUE));
    g_signal_connect(row, "notify::active", G_CALLBACK(on_switch), (gpointer)key);
    if (g_str_equal(key, "block")) {
        block_rows = g_list_prepend(block_rows, row);
        g_object_weak_ref(G_OBJECT(row), block_row_gone, NULL);
    }
    return row;
}

void prefs_show(BrowserWindow *window)
{
    AdwDialog *dialog = adw_preferences_dialog_new();
    AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
    AdwPreferencesGroup *general = ADW_PREFERENCES_GROUP(adw_preferences_group_new()), *privacy = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(privacy, "Privacy");
    GtkWidget *standard = button_row("Default browser", "Checking…", "Make default", G_CALLBACK(on_default));
    check_default_status(standard);
    adw_preferences_group_add(general, standard);

    GtkWidget *engine = adw_combo_row_new();
    g_autoptr(GtkStringList) names = gtk_string_list_new(NULL);
    g_autofree char *chosen = pref_get("search", search_engines[0].id);
    guint at = 0;
    for (guint i = 0; search_engines[i].id; i++) {
        gtk_string_list_append(names, search_engines[i].name);
        if (g_str_equal(search_engines[i].id, chosen))
            at = i;
    }
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(engine), "Search with");
    adw_combo_row_set_model(ADW_COMBO_ROW(engine), G_LIST_MODEL(names));
    adw_combo_row_set_selected(ADW_COMBO_ROW(engine), at);
    g_signal_connect(engine, "notify::selected", G_CALLBACK(on_engine), NULL);
    adw_preferences_group_add(general, engine);
    adw_preferences_group_add(general, switch_row("Open the last tabs again", "Turning this off removes the saved list of tabs", "restore"));

    adw_preferences_group_add(privacy, switch_row("Block ads and trackers", "Turn it off for a single site from the lock in the address bar", "block"));
    adw_preferences_group_add(privacy, button_row("Cookies and site data", "Signs you out of all sites", "Clear", G_CALLBACK(on_clear_data)));
    adw_preferences_group_add(privacy, button_row("Site permissions", "Camera, microphone, location, notifications, clipboard, screen sharing, zoom", "Forget", G_CALLBACK(on_clear_sites)));
    adw_preferences_page_add(page, general);
    adw_preferences_page_add(page, privacy);
    adw_preferences_dialog_add(ADW_PREFERENCES_DIALOG(dialog), page);
    adw_dialog_set_title(dialog, "Browser settings");
    adw_dialog_present(dialog, GTK_WIDGET(window));
}
