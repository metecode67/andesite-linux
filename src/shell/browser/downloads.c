#include "browser.h"

#define DOWNLOAD_TYPE_ITEM (download_item_get_type())
G_DECLARE_FINAL_TYPE(DownloadItem, download_item, DOWNLOAD, ITEM, GObject)
struct _DownloadItem { GObject parent; WebKitDownload *download; GCancellable *lookup; char *path, *state; double done; gboolean active, cancelling, ok, private; };
G_DEFINE_FINAL_TYPE(DownloadItem, download_item, G_TYPE_OBJECT)
static guint item_changed;
static GHashTable *reserved_paths; /* destinations chosen for active downloads */
/* A fast download can write its file and leave reserved_paths while a slower
 * worker still holds an earlier "free" result. Keep bounded decision stamps,
 * not completed paths; a hash collision only causes an extra worker lookup. */
static guint64 choice_epoch, last_choice[64];

static GHashTable *reserved(void)
{
    if (!reserved_paths)
        reserved_paths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    return reserved_paths;
}

static void cancel_lookup(DownloadItem *i)
{
    g_autoptr(GCancellable) lookup = g_steal_pointer(&i->lookup);
    if (lookup)
        g_cancellable_cancel(lookup);
}

static void download_item_finalize(GObject *o)
{
    DownloadItem *i = DOWNLOAD_ITEM(o);
    if (i->active && reserved_paths && i->path)
        g_hash_table_remove(reserved_paths, i->path);
    cancel_lookup(i);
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

static void update_button(GListModel *list, guint at, guint removed, guint added, GtkWidget *button)
{
    gtk_widget_set_visible(button, g_list_model_get_n_items(list) > 0);
}

static void set_state(DownloadItem *i, char *state)
{
    g_free(i->state);
    i->state = state;
    g_signal_emit(i, item_changed, 0);
}

typedef struct {
    DownloadItem *item;
    GCancellable *lookup;
    guint64 epoch;
    char *suggested;
} DestinationRequest;

static void destination_request_free(DestinationRequest *request)
{
    g_object_unref(request->lookup);
    g_free(request->suggested);
    g_object_unref(request->item);
    g_free(request);
}

static void find_destination(DestinationRequest *request);

static void on_destination_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    DestinationRequest *request = data;
    DownloadItem *i = request->item;
    g_autofree char *path = address_download_path_finish(result, NULL);
    if (!i->active || request->lookup != i->lookup) {
        destination_request_free(request);
        return;
    }
    if (!path) {
        g_clear_object(&i->lookup);
        webkit_download_cancel(i->download);
        destination_request_free(request);
        return;
    }
    GHashTable *taken = reserved();
    guint bucket = g_str_hash(path) % G_N_ELEMENTS(last_choice);
    if (g_hash_table_contains(taken, path) || last_choice[bucket] > request->epoch) {
        find_destination(request);
        return;
    }
    g_clear_object(&i->lookup);
    if (i->path)
        g_hash_table_remove(taken, i->path);
    g_free(i->path);
    i->path = g_steal_pointer(&path);
    g_hash_table_add(taken, g_strdup(i->path));
    last_choice[bucket] = ++choice_epoch;
    webkit_download_set_allow_overwrite(i->download, FALSE);
    webkit_download_set_destination(i->download, i->path);
    g_signal_emit(i, item_changed, 0);
    destination_request_free(request);
}

static void find_destination(DestinationRequest *request)
{
    request->epoch = choice_epoch;
    address_download_path_async(NULL, request->suggested, reserved(), request->lookup,
                                on_destination_ready, request);
}

static gboolean on_destination(WebKitDownload *d, const char *suggested, DownloadItem *i)
{
    if (!i->active || i->cancelling)
        return TRUE;
    webkit_download_set_allow_overwrite(d, FALSE);
    cancel_lookup(i);
    i->lookup = g_cancellable_new();
    DestinationRequest *request = g_new0(DestinationRequest, 1);
    request->item = g_object_ref(i);
    request->lookup = g_object_ref(i->lookup);
    request->suggested = g_strdup(suggested);
    /* Defer WebKit's destination without doing home-directory I/O on GTK. */
    find_destination(request);
    return TRUE;
}

static void on_data(WebKitDownload *d, guint64 length, DownloadItem *i)
{
    WebKitURIResponse *r = webkit_download_get_response(d);
    guint64 total = r ? webkit_uri_response_get_content_length(r) : 0, got = webkit_download_get_received_data_length(d);
    double elapsed = webkit_download_get_elapsed_time(d);
    /* A server's stated length can be smaller than the decoded response. */
    if (got > total)
        total = 0;
    i->done = total ? (double)got / total : -1;
    g_autofree char *a = g_format_size(got), *b = total ? g_format_size(total) : NULL;
    gint64 left = total && got && elapsed > 1 ? (gint64)(elapsed * (total - got) / got) : 0;
    g_autofree char *time = left > 60 ? andesite_format_duration(left) : left ? g_strdup_printf("%d s", (int)left) : NULL;
    set_state(i, time ? g_strdup_printf("%s of %s, %s left", a, b, time) : b ? g_strdup_printf("%s of %s", a, b) : g_strdup(a));
}

static void notify_finished(DownloadItem *i, const char *why)
{
    g_autoptr(GNotification) n = g_notification_new(i->ok ? "Download finished" : "Download failed");
    if (i->private) {
        g_notification_set_body(n, "Private browsing");
    } else {
        g_autofree char *name = i->path ? g_path_get_basename(i->path) : g_strdup("File");
        g_autofree char *body = i->ok ? g_strdup(name) : g_strdup_printf("%s: %s", name, why);
        g_notification_set_body(n, body);
        if (i->ok) {
            g_notification_set_default_action_and_target(n, "app.open-file", "s", i->path);
            g_notification_add_button_with_target(n, "Open", "app.open-file", "s", i->path);
            g_notification_add_button_with_target(n, "Show in folder", "app.show-file", "s", i->path);
            g_autoptr(GFile) file = g_file_new_for_path(i->path);
            g_autofree char *uri = g_file_get_uri(file);
            gtk_recent_manager_add_item(gtk_recent_manager_get_default(), uri);
        }
    }
    g_autofree char *id = g_strdup_printf("download-%p", (void *)i);
    g_application_send_notification(G_APPLICATION(browser_app()), id, n);
}

static void finish(DownloadItem *i, gboolean ok, const char *why)
{
    /* WebKit also emits finished after failed, including cancellation. */
    if (!i->active)
        return;
    i->active = FALSE;
    cancel_lookup(i);
    i->ok = ok;
    if (reserved_paths && i->path)
        g_hash_table_remove(reserved_paths, i->path);
    set_state(i, ok ? g_format_size(webkit_download_get_received_data_length(i->download)) : g_strdup(why ? why : "Cancelled"));
    if (ok || why)
        notify_finished(i, why);
    g_clear_object(&i->download);
    g_application_release(G_APPLICATION(browser_app()));
    g_object_unref(i); /* the active download's reference */
}

static void on_failed(WebKitDownload *d, GError *error, DownloadItem *i)
{
    gboolean cancelled = g_error_matches(error, WEBKIT_DOWNLOAD_ERROR, WEBKIT_DOWNLOAD_ERROR_CANCELLED_BY_USER);
    finish(i, FALSE, cancelled ? NULL : error->message);
}

static void on_finished(WebKitDownload *d, DownloadItem *i) { finish(i, TRUE, NULL); }

static void on_started(WebKitNetworkSession *s, WebKitDownload *d, gpointer data)
{
    /* Keep it alive even if the last window goes away before completion. */
    DownloadItem *i = g_object_new(DOWNLOAD_TYPE_ITEM, NULL);
    i->private = webkit_network_session_is_ephemeral(s);
    i->download = g_object_ref(d);
    i->active = TRUE;
    i->done = -1;
    i->state = g_strdup("Starting");
    g_application_hold(G_APPLICATION(browser_app())); /* goes on when the last window closes */
    g_signal_connect_object(d, "decide-destination", G_CALLBACK(on_destination), i, 0);
    g_signal_connect_object(d, "received-data", G_CALLBACK(on_data), i, 0);
    g_signal_connect_object(d, "failed", G_CALLBACK(on_failed), i, 0);
    g_signal_connect_object(d, "finished", G_CALLBACK(on_finished), i, 0);
    g_list_store_insert(G_LIST_STORE(data), 0, i);
    WebKitWebView *view = webkit_download_get_web_view(d);
    if (view)
        andesite_toast(GTK_WIDGET(view), "Download started");
}

/* --- The list ------------------------------------------------------------- */

static void on_open(GtkButton *b, DownloadItem *i) { g_action_group_activate_action(G_ACTION_GROUP(browser_app()), "open-file", g_variant_new_string(i->path)); }
static void on_show(GtkButton *b, DownloadItem *i) { g_action_group_activate_action(G_ACTION_GROUP(browser_app()), "show-file", g_variant_new_string(i->path)); }
static void on_cancel(GtkButton *b, DownloadItem *i)
{
    if (!i->active || i->cancelling)
        return;
    i->cancelling = TRUE;
    /* WebKit can deliver failed after the button handler returns. Stop any
     * pending name lookup now, so it cannot hand off a destination meanwhile. */
    cancel_lookup(i);
    webkit_download_cancel(i->download);
}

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

void downloads_bind(GtkMenuButton *menu, WebKitNetworkSession *session)
{
    GtkWidget *button = GTK_WIDGET(menu), *popover = gtk_popover_new(), *scroll = gtk_scrolled_window_new(), *box = gtk_list_box_new();
    GListModel *list = g_object_get_data(G_OBJECT(session), "downloads");
    gtk_menu_button_set_icon_name(menu, "folder-download-symbolic");
    gtk_widget_set_tooltip_text(button, "Downloads");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(box), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(box, "suggestions");
    gtk_list_box_bind_model(GTK_LIST_BOX(box), list, make_row, NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 420);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), box);
    gtk_widget_set_size_request(scroll, 370, -1);
    gtk_popover_set_child(GTK_POPOVER(popover), scroll);
    gtk_menu_button_set_popover(menu, popover);
    g_signal_connect_object(list, "items-changed", G_CALLBACK(update_button), button, 0);
    gtk_widget_set_visible(button, g_list_model_get_n_items(list) > 0);
}

void downloads_watch(WebKitNetworkSession *session)
{
    GListStore *list = g_list_store_new(DOWNLOAD_TYPE_ITEM);
    g_object_set_data_full(G_OBJECT(session), "downloads", list, g_object_unref);
    g_signal_connect(session, "download-started", G_CALLBACK(on_started), list);
}
