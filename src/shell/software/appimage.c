/* The page of an AppImage, or of another program that somebody downloaded. andesite-appimage
 * does the work, as the person who opened the file: nothing here needs an administrator. */
#include "software.h"
#include <glib/gstdio.h>
#include <string.h>

#define TOOL "andesite-appimage"

typedef struct {
    char *file, *id; /* one of them: a file, or a program that is in Start already */
    GtkWidget *box;
    GVariant *details;
    char *error, *busy; /* busy: what is going on */
    GCancellable *cancel;
    gboolean wait_runtime, ask_remove;
    gboolean passing; /* the page shows something that is going on */
    const char *libraries; /* the package with those that the program expects */
} Page;

static void fill(Page *p);
static void inspect(Page *p);

static void run(Page *p, const char *action, GAsyncReadyCallback done)
{
    const char *words[] = { p->id ? p->id : p->file, NULL };
    g_autoptr(GError) error = NULL;
    if (!foreign_run(TOOL, action, words, p->cancel, done, p, &error)) {
        g_clear_pointer(&p->busy, g_free);
        p->error = g_strdup(error->message);
    }
    if (p->busy || p->error || !p->details)
        fill(p);
}

/* What the tool said, or NULL if the page has gone. */
static char *finish(GObject *source, GAsyncResult *result, gboolean *ok, char **message)
{
    g_autofree char *err = NULL;
    char *out = NULL;
    g_autoptr(GError) error = NULL;
    g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &out, &err, &error);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return NULL;
    *ok = !error && g_subprocess_get_successful(G_SUBPROCESS(source));
    if (!*ok) {
        const char *text = err ? strstr(err, TOOL ": ") : NULL;
        *message = g_strchomp(g_strdup(text ? text + strlen(TOOL ": ") : "The file is damaged or not a program."));
    }
    return out ? out : g_strdup("");
}

static void on_added(GObject *source, GAsyncResult *result, gpointer data)
{
    gboolean ok;
    g_autofree char *message = NULL, *out = finish(source, result, &ok, &message);
    if (!out)
        return;
    Page *p = data;
    g_clear_pointer(&p->busy, g_free);
    if (ok && g_str_has_prefix(out, "id\t")) {
        g_free(p->id);
        p->id = g_strchomp(g_strdup(out + 3));
        foreign_images_changed();
        inspect(p);
    } else {
        andesite_toast(p->box, "%s", message ? message : "The program could not be added");
        fill(p);
    }
}

static gboolean has_runtime(Page *p)
{
    const char *problem = andesite_dict_string(p->details, "problem");
    if (g_str_has_prefix(problem, "runtime"))
        p->libraries = g_str_equal(problem, "runtime32") ? "debian-runtime32" : "debian-runtime";
    return !g_str_has_prefix(problem, "runtime");
}

static void on_add(GtkButton *button, gpointer data)
{
    Page *p = data;
    if (has_runtime(p)) {
        p->busy = g_strdup("Unpacking");
        run(p, "add", on_added);
        return;
    }
    const char *names[] = { p->libraries, NULL };
    p->wait_runtime = TRUE;
    store_start(p->box, "Install", names, p->libraries, "Install the libraries that this program needs");
}

static void on_updated(GObject *source, GAsyncResult *result, gpointer data)
{
    gboolean ok;
    g_autofree char *message = NULL, *out = finish(source, result, &ok, &message);
    if (!out)
        return;
    Page *p = data;
    g_clear_pointer(&p->busy, g_free);
    andesite_toast(p->box, "%s", ok ? g_strchomp(out) : message);
    foreign_images_changed();
    inspect(p);
}

static void on_update(GtkButton *button, gpointer data)
{
    Page *p = data;
    p->busy = g_strdup("Looking for an update");
    run(p, "update", on_updated);
}

/* A program for Andesite's own C library, or for none, needs nothing from elsewhere. */
static gboolean is_native(const char *file)
{
    char head[4096] = { 0 };
    g_autoptr(GFile) f = g_file_new_for_path(file);
    g_autoptr(GFileInputStream) in = g_file_read(f, NULL, NULL);
    gsize n = 0;
    if (!in || !g_input_stream_read_all(G_INPUT_STREAM(in), head, sizeof head, &n, NULL, NULL) || n < 64 || memcmp(head, "\177ELF", 4))
        return FALSE;
    return memcmp(head + 8, "AI", 2) && !memmem(head, n, "/ld-linux", 9);
}

static void on_open(GtkButton *button, gpointer data)
{
    Page *p = data;
    if (!p->id && is_native(p->file)) {
        const char *argv[] = { p->file, NULL };
        g_autoptr(GSubprocess) process = NULL;
        if (!g_chmod(p->file, 0755) || g_file_test(p->file, G_FILE_TEST_IS_EXECUTABLE))
            process = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_NONE, NULL);
        if (!process)
            andesite_toast(GTK_WIDGET(button), "The program could not be started");
        return;
    }
    if (p->id) {
        g_autofree char *id = g_strdup_printf("appimage-%s.desktop", p->id);
        if (andesite_launch(id, NULL))
            return;
    } else {
        const char *argv[] = { TOOL, "start", p->file, NULL };
        g_autoptr(GSubprocess) process = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_NONE, NULL);
        if (process)
            return;
    }
    andesite_toast(GTK_WIDGET(button), "The program could not be started");
}

static void on_removed(GObject *source, GAsyncResult *result, gpointer data)
{
    gboolean ok;
    g_autofree char *message = NULL, *out = finish(source, result, &ok, &message);
    if (!out)
        return;
    Page *p = data;
    g_clear_pointer(&p->busy, g_free);
    foreign_images_changed();
    if (ok)
        gtk_widget_activate_action(p->box, "navigation.pop", NULL);
    else {
        andesite_toast(p->box, "%s", message);
        fill(p);
    }
}

static void on_remove_answer(AdwAlertDialog *dialog, const char *answer, gpointer data)
{
    Page *p = g_object_get_data(data, "page");
    if (!g_str_equal(answer, "remove"))
        return;
    p->busy = g_strdup("Removing");
    run(p, "remove", on_removed);
}

static void on_remove(GtkButton *button, gpointer data)
{
    Page *p = data;
    AdwDialog *d = adw_alert_dialog_new(NULL, "Your own files and settings stay where they are.");
    adw_alert_dialog_format_heading(ADW_ALERT_DIALOG(d), "Remove %s?", andesite_dict_string(p->details, "name"));
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(d), "cancel", "Cancel", "remove", "Remove", NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(d), "remove", ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(d), "cancel");
    g_signal_connect_object(d, "response", G_CALLBACK(on_remove_answer), p->box, 0);
    adw_dialog_present(d, p->box);
}

static void fill(Page *p)
{
    GVariant *d = p->details;
    if (d)
        has_runtime(p); /* which libraries it is about, before looking whether they are on their way */
    p->passing = p->busy || store_job(p->libraries);
    widget_clear(p->box);
    if (!d) {
        GtkWidget *w;
        if (!foreign_on()) {
            w = adw_status_page_new();
            adw_status_page_set_icon_name(ADW_STATUS_PAGE(w), "application-x-executable");
            adw_status_page_set_title(ADW_STATUS_PAGE(w), "This Program Was Not Made for Andesite");
            adw_status_page_set_description(ADW_STATUS_PAGE(w), "Turn on programs from Debian to open it. The libraries that it needs come from there.");
            adw_status_page_set_child(ADW_STATUS_PAGE(w), foreign_group());
        } else if (p->error) {
            g_autofree char *safe = g_markup_escape_text(p->error, -1);
            w = adw_status_page_new();
            adw_status_page_set_icon_name(ADW_STATUS_PAGE(w), "dialog-error-symbolic");
            adw_status_page_set_title(ADW_STATUS_PAGE(w), "This Program Cannot Be Opened");
            adw_status_page_set_description(ADW_STATUS_PAGE(w), safe);
        } else {
            w = gtk_spinner_new();
            gtk_spinner_start(GTK_SPINNER(w));
            gtk_widget_set_size_request(w, 32, 32);
        }
        gtk_widget_set_vexpand(w, TRUE);
        gtk_box_append(GTK_BOX(p->box), w);
        return;
    }

    gboolean image = g_str_equal(andesite_dict_string(d, "kind"), "appimage");
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *job = job_bar_new(p->libraries), *state = NULL;
    if (p->busy) {
        GtkWidget *spinner = gtk_spinner_new();
        state = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_spinner_start(GTK_SPINNER(spinner));
        gtk_box_append(GTK_BOX(state), spinner);
        gtk_box_append(GTK_BOX(state), gtk_label_new(p->busy));
    } else if (store_job(p->libraries)) {
        /* the bar says what is going on */
    } else if (p->id) {
        page_button(buttons, "Open", "suggested-action", G_CALLBACK(on_open), p);
        page_button(buttons, "Update", NULL, G_CALLBACK(on_update), p);
        page_button(buttons, "Remove", NULL, G_CALLBACK(on_remove), p);
    } else if (image)
        page_button(buttons, andesite_dict_bool(d, "installed") ? "Replace the One in Start" : "Add to Start", "suggested-action", G_CALLBACK(on_add), p);
    else if (has_runtime(p))
        page_button(buttons, "Open", "suggested-action", G_CALLBACK(on_open), p);
    else
        page_button(buttons, "Get Its Libraries", "suggested-action", G_CALLBACK(on_add), p);
    const char *icon = andesite_dict_string(d, "icon");
    gtk_box_append(GTK_BOX(p->box), page_header(*icon ? icon : "application-x-executable", andesite_dict_string(d, "name"), andesite_dict_string(d, "summary"), buttons,
                                                state ? state : job));
    if (state)
        g_object_ref_sink(job), g_object_unref(job);
    if (gtk_widget_get_first_child(buttons))
        gtk_widget_grab_focus(gtk_widget_get_first_child(buttons));
    if (p->ask_remove && p->id) {
        p->ask_remove = FALSE;
        on_remove(NULL, p);
    }

    if (!p->id)
        page_note(p->box, "dialog-warning-symbolic", "warning", "Only open programs you trust",
                  "Nobody has checked or signed this program: you know where you got it. It can read and change your files.");
    if (!p->id && !has_runtime(p)) {
        g_autofree char *text = g_strdup_printf("They come from %s and are installed first, once for all such programs.", foreign_title());
        page_note(p->box, "dialog-information-symbolic", NULL, "It needs libraries that are not here yet", text);
    }
    GtkWidget *facts = adw_preferences_group_new();
    g_autofree char *space = g_format_size(andesite_dict_uint(d, "installed_size"));
    if (*andesite_dict_string(d, "version"))
        page_fact(facts, "Version", andesite_dict_string(d, "version"));
    page_fact(facts, p->id ? "Space on Disk" : "Size of the File", space);
    page_fact(facts, "Kind", image ? "AppImage" : "Program");
    gtk_box_append(GTK_BOX(p->box), facts);
}

static GVariant *with_name(const char *out, const char *name)
{
    g_autofree char *found = NULL;
    g_autoptr(GVariant) facts = parse_facts(out, "\t", &found);
    GVariantDict v;
    g_variant_dict_init(&v, facts);
    g_variant_dict_insert(&v, "name", "s", found ? found : name);
    return g_variant_ref_sink(g_variant_dict_end(&v));
}

static void on_inspected(GObject *source, GAsyncResult *result, gpointer data)
{
    gboolean ok;
    g_autofree char *message = NULL, *out = finish(source, result, &ok, &message);
    if (!out)
        return;
    Page *p = data;
    g_autoptr(GVariant) before = g_steal_pointer(&p->details);
    g_clear_pointer(&p->error, g_free);
    if (ok)
        p->details = with_name(out, "");
    else
        p->error = g_steal_pointer(&message);
    /* Most news from the package manager changes nothing here. Drawing the page again would take
     * away the button that somebody is pressing. */
    if (!ok || !before || p->passing || !g_variant_equal(before, p->details))
        fill(p);
    if (ok && p->wait_runtime && has_runtime(p)) { /* go on with what was asked for */
        p->wait_runtime = FALSE;
        if (g_str_equal(andesite_dict_string(p->details, "kind"), "appimage"))
            on_add(NULL, p);
    }
}

static void inspect(Page *p)
{
    if (foreign_on())
        run(p, "info", on_inspected);
    else {
        g_clear_pointer(&p->details, g_variant_unref);
        if (p->file && is_native(p->file)) {
            g_autofree char *name = g_path_get_basename(p->file), *facts = NULL;
            GStatBuf st = { 0 };
            g_stat(p->file, &st);
            facts = g_strdup_printf("kind\tprogram\nsize\t%" G_GOFFSET_FORMAT "\n", (goffset)st.st_size);
            p->details = with_name(facts, name);
        }
        fill(p);
    }
}

static void on_store(gpointer data)
{
    Page *p = data;
    gboolean ok;
    if (p->wait_runtime && store_take_result(p->libraries, &ok) && !ok)
        p->wait_runtime = FALSE;
    if (!p->busy && !store_job(p->libraries))
        inspect(p);
    else
        fill(p);
}

static void page_free(gpointer data)
{
    Page *p = data;
    g_cancellable_cancel(p->cancel);
    g_object_unref(p->cancel);
    g_clear_pointer(&p->details, g_variant_unref);
    g_free(p->file);
    g_free(p->id);
    g_free(p->error);
    g_free(p->busy);
    g_free(p);
}

AdwNavigationPage *appimage_page_new(const char *file, const char *id, gboolean ask_remove)
{
    Page *p = g_new0(Page, 1);
    p->libraries = "debian-runtime";
    g_autofree char *title = file ? g_path_get_basename(file) : NULL;
    App *app = id ? store_app_of(id) : NULL;
    p->file = g_strdup(file);
    p->id = id ? g_strdup(id + strlen("appimage-")) : NULL;
    p->cancel = g_cancellable_new();
    p->ask_remove = ask_remove;
    p->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 24);
    g_object_set_data_full(G_OBJECT(p->box), "page", p, page_free);
    GtkWidget *view = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), page_scroller(p->box, 760));
    store_watch(p->box, on_store, p);
    return adw_navigation_page_new(view, title ? title : app ? app->name : id);
}
