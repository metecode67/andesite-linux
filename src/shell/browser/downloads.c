#include "browser.h"

static GListStore *list;          /* GtkWidget rows are made from Item */
static GSList *buttons;
static guint running;

#define DOWNLOAD_TYPE_ITEM (download_item_get_type())
G_DECLARE_FINAL_TYPE(DownloadItem, download_item, DOWNLOAD, ITEM, GObject)
struct _DownloadItem { GObject parent; WebKitDownload *download; char *path, *state; double done; gboolean active, ok; };
G_DEFINE_FINAL_TYPE(DownloadItem, download_item, G_TYPE_OBJECT)
static guint item_changed;

static void download_item_finalize(GObject *o)
{
    DownloadItem *i = DOWNLOAD_ITEM(o);
    g_clear_object(&i->download);
    g_free(i->path);
    g_free(i->state);
    G_OBJECT_CLASS(download_item_parent_class)->finalize(o);
}
static void download_item_class_init(DownloadItemClass *class)
{
    G_OBJECT_CLASS(class)->finalize = download_item_finalize;
    item_changed = g_signal_new("changed", G_TYPE_FROM_CLASS(class), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}
static void download_item_init(DownloadItem *i) {}

gboolean downloads_active(void) { return running > 0; }

static void update_buttons(void)
{
    for (GSList *l = buttons; l; l = l->next)
        gtk_widget_set_visible(l->data, list && g_list_model_get_n_items(G_LIST_MODEL(list)) > 0);
}

static void set_state(DownloadItem *i, char *state)
{
    g_free(i->state);
    i->state = state;
    g_signal_emit(i, item_changed, 0);
}

static gboolean on_destination(WebKitDownload *d, const char *suggested, DownloadItem *i)
{
    const char *special = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
    g_autofree char *dir = special ? g_strdup(special) : g_build_filename(g_get_home_dir(), "Downloads", NULL);
    g_autofree char *name = address_file_name(suggested);
    const char *dot = strrchr(name, '.');
    int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    g_mkdir_with_parents(dir, 0755);
    char *path = g_build_filename(dir, name, NULL);
    for (int n = 2; g_file_test(path, G_FILE_TEST_EXISTS) && n < 1000; n++) {
        g_autofree char *other = g_strdup_printf("%.*s (%d)%s", stem, name, n, name + stem);
        g_free(path);
        path = g_build_filename(dir, other, NULL);
    }
    webkit_download_set_allow_overwrite(d, FALSE);
    webkit_download_set_destination(d, path);
    g_free(i->path);
    i->path = path;
    g_signal_emit(i, item_changed, 0);
    return TRUE;
}

static void on_data(WebKitDownload *d, guint64 length, DownloadItem *i)
{
    WebKitURIResponse *r = webkit_download_get_response(d);
    guint64 total = r ? webkit_uri_response_get_content_length(r) : 0, got = webkit_download_get_received_data_length(d);
    double elapsed = webkit_download_get_elapsed_time(d);
    i->done = total ? (double)got / total : -1;
    g_autofree char *a = g_format_size(got), *b = total ? g_format_size(total) : NULL;
    gint64 left = total && got && elapsed > 1 ? (gint64)(elapsed * (total - got) / got) : 0;
    g_autofree char *time = left > 60 ? andesite_format_duration(left) : left ? g_strdup_printf("%d s", (int)left) : NULL;
    set_state(i, time ? g_strdup_printf("%s of %s, %s left", a, b, time) : b ? g_strdup_printf("%s of %s", a, b) : g_strdup(a));
}

static void finish(DownloadItem *i, gboolean ok, const char *why)
{
    if (!i->active)
        return;
    i->active = FALSE;
    i->ok = ok;
    running--;
    g_autofree char *name = i->path ? g_path_get_basename(i->path) : g_strdup("File");
    g_autofree char *size = g_format_size(webkit_download_get_received_data_length(i->download));
    set_state(i, ok ? g_strdup(size) : g_strdup(why));
    g_autoptr(GNotification) n = g_notification_new(ok ? "Download finished" : "Download failed");
    g_autofree char *body = ok ? g_strdup(name) : g_strdup_printf("%s: %s", name, why);
    g_notification_set_body(n, body);
    if (ok) {
        g_notification_set_default_action_and_target(n, "app.open-file", "s", i->path);
        g_notification_add_button_with_target(n, "Open", "app.open-file", "s", i->path);
        g_notification_add_button_with_target(n, "Show in folder", "app.show-file", "s", i->path);
        g_autoptr(GFile) file = g_file_new_for_path(i->path);
        g_autofree char *uri = g_file_get_uri(file);
        gtk_recent_manager_add_item(gtk_recent_manager_get_default(), uri);
    }
    g_autofree char *id = g_strdup_printf("download-%p", (void *)i);
    g_application_send_notification(G_APPLICATION(browser_app()), id, n);
    g_application_release(G_APPLICATION(browser_app()));
}

static void on_failed(WebKitDownload *d, GError *error, DownloadItem *i)
{
    if (g_error_matches(error, WEBKIT_DOWNLOAD_ERROR, WEBKIT_DOWNLOAD_ERROR_CANCELLED_BY_USER)) {
        i->active = FALSE;
        running--;
        set_state(i, g_strdup("Cancelled"));
        g_application_release(G_APPLICATION(browser_app()));
    } else {
        finish(i, FALSE, error->message);
    }
}

static void on_finished(WebKitDownload *d, DownloadItem *i) { finish(i, TRUE, NULL); }

static void on_started(WebKitNetworkSession *s, WebKitDownload *d, gpointer data)
{
    g_autoptr(DownloadItem) i = g_object_new(DOWNLOAD_TYPE_ITEM, NULL);
    i->download = g_object_ref(d);
    i->active = TRUE;
    i->done = -1;
    i->state = g_strdup("Starting");
    running++;
    g_application_hold(G_APPLICATION(browser_app())); /* goes on when the last window closes */
    g_signal_connect_object(d, "decide-destination", G_CALLBACK(on_destination), i, 0);
    g_signal_connect_object(d, "received-data", G_CALLBACK(on_data), i, 0);
    g_signal_connect_object(d, "failed", G_CALLBACK(on_failed), i, 0);
    g_signal_connect_object(d, "finished", G_CALLBACK(on_finished), i, 0);
    g_list_store_insert(list, 0, i);
    update_buttons();
    WebKitWebView *view = webkit_download_get_web_view(d);
    if (view)
        andesite_toast(GTK_WIDGET(view), "Download started");
}

/* --- The list ------------------------------------------------------------- */

static void on_open(GtkButton *b, DownloadItem *i) { g_action_group_activate_action(G_ACTION_GROUP(browser_app()), "open-file", g_variant_new_string(i->path)); }
static void on_show(GtkButton *b, DownloadItem *i) { g_action_group_activate_action(G_ACTION_GROUP(browser_app()), "show-file", g_variant_new_string(i->path)); }
static void on_cancel(GtkButton *b, DownloadItem *i) { webkit_download_cancel(i->download); }

static void update_row(DownloadItem *i, GtkWidget *row)
{
    GtkWidget *name = g_object_get_data(G_OBJECT(row), "name"), *state = g_object_get_data(G_OBJECT(row), "state"), *bar = g_object_get_data(G_OBJECT(row), "bar");
    g_autofree char *base = i->path ? g_path_get_basename(i->path) : g_strdup("Download");
    gtk_label_set_text(GTK_LABEL(name), base);
    gtk_label_set_text(GTK_LABEL(state), i->state);
    gtk_widget_set_visible(bar, i->active);
    if (i->done >= 0) gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), i->done);
    else if (i->active) gtk_progress_bar_pulse(GTK_PROGRESS_BAR(bar));
    gtk_widget_set_visible(g_object_get_data(G_OBJECT(row), "open"), i->ok);
    gtk_widget_set_visible(g_object_get_data(G_OBJECT(row), "show"), i->ok);
    gtk_widget_set_visible(g_object_get_data(G_OBJECT(row), "cancel"), i->active);
}

static GtkWidget *row_button(GtkWidget *row, GtkWidget *line, const char *key, const char *icon, const char *tip, GCallback fn, DownloadItem *i)
{
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect_object(b, "clicked", fn, i, 0);
    g_object_set_data(G_OBJECT(row), key, b);
    gtk_box_append(GTK_BOX(line), b);
    return b;
}

static GtkWidget *make_row(gpointer item, gpointer data)
{
    DownloadItem *i = item;
    GtkWidget *row = gtk_list_box_row_new(), *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget *name = gtk_label_new(NULL), *state = gtk_label_new(NULL), *bar = gtk_progress_bar_new();
    gtk_label_set_xalign(GTK_LABEL(name), 0);
    gtk_label_set_xalign(GTK_LABEL(state), 0);
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_ellipsize(GTK_LABEL(state), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(state, "caption");
    gtk_widget_add_css_class(state, "dim-label");
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_box_append(GTK_BOX(texts), name);
    gtk_box_append(GTK_BOX(texts), bar);
    gtk_box_append(GTK_BOX(texts), state);
    gtk_box_append(GTK_BOX(line), texts);
    g_object_set_data(G_OBJECT(row), "name", name);
    g_object_set_data(G_OBJECT(row), "state", state);
    g_object_set_data(G_OBJECT(row), "bar", bar);
    row_button(row, line, "open", "document-open-symbolic", "Open", G_CALLBACK(on_open), i);
    row_button(row, line, "show", "folder-symbolic", "Show in folder", G_CALLBACK(on_show), i);
    row_button(row, line, "cancel", "process-stop-symbolic", "Cancel", G_CALLBACK(on_cancel), i);
    gtk_widget_set_margin_top(line, 7);
    gtk_widget_set_margin_bottom(line, 7);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), line);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
    g_signal_connect_object(i, "changed", G_CALLBACK(update_row), row, 0);
    update_row(i, row);
    return row;
}

static void on_button_gone(gpointer data, GObject *button) { buttons = g_slist_remove(buttons, button); }

GtkWidget *downloads_button(void)
{
    GtkWidget *button = gtk_menu_button_new(), *popover = gtk_popover_new(), *scroll = gtk_scrolled_window_new(), *box = gtk_list_box_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(button), "folder-download-symbolic");
    gtk_widget_set_tooltip_text(button, "Downloads");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(box), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(box, "suggestions");
    if (!list)
        list = g_list_store_new(DOWNLOAD_TYPE_ITEM);
    gtk_list_box_bind_model(GTK_LIST_BOX(box), G_LIST_MODEL(list), make_row, NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 420);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), box);
    gtk_widget_set_size_request(scroll, 370, -1);
    gtk_popover_set_child(GTK_POPOVER(popover), scroll);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), popover);
    buttons = g_slist_prepend(buttons, button);
    g_object_weak_ref(G_OBJECT(button), on_button_gone, NULL);
    update_buttons();
    return button;
}

void downloads_watch(WebKitNetworkSession *session)
{
    if (!list)
        list = g_list_store_new(DOWNLOAD_TYPE_ITEM);
    g_signal_connect(session, "download-started", G_CALLBACK(on_started), NULL);
}
