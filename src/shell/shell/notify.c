/* The notification server (org.freedesktop.Notifications): pop-ups and history. */
#include "shell.h"
#include "notify-timeout.h"

enum { MAX_POPUPS = 4, MAX_HISTORY = 100, PICTURE = 56 /* pixels of a picture on a card */ };

struct _ShellNotification {
    GObject parent;
    guint id;
    char *app_name, *app_id, *icon, *summary, *body, *tag, *sender;
    char **actions;               /* id, label, ... */
    GdkTexture *image;
    GCancellable *loading;        /* while a thread reads the image */
    GDateTime *time;
    gboolean urgent, transient, resident, read;
    NotifyFunc fn;                /* for our own notifications */
    gpointer data;
    GDestroyNotify destroy;
    GtkWidget *popup;             /* card on the screen, or NULL */
    gboolean popup_pending;       /* waiting for the next idle to be shown */
    guint expire_id;
    int timeout;                  /* ms; 0 stays */
};
G_DEFINE_FINAL_TYPE(ShellNotification, shell_notification, G_TYPE_OBJECT)

static GListStore *history;
static GtkWindow *window;
static GtkWidget *popups;
static Watchers watchers;
static GDBusConnection *bus;
static guint next_id = 1, popup_id;
static guint picture_signal;

static void shell_notification_finalize(GObject *object)
{
    ShellNotification *n = SHELL_NOTIFICATION(object);
    if (n->destroy)
        n->destroy(n->data);
    g_free(n->app_name); g_free(n->app_id); g_free(n->icon); g_free(n->summary);
    g_free(n->body); g_free(n->tag); g_free(n->sender);
    g_strfreev(n->actions);
    g_clear_object(&n->image);
    g_clear_object(&n->loading);
    g_clear_pointer(&n->time, g_date_time_unref);
    G_OBJECT_CLASS(shell_notification_parent_class)->finalize(object);
}
static void shell_notification_class_init(ShellNotificationClass *class)
{
    G_OBJECT_CLASS(class)->finalize = shell_notification_finalize;
    picture_signal = g_signal_new("picture", SHELL_TYPE_NOTIFICATION, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}
static void shell_notification_init(ShellNotification *n) { n->time = g_date_time_new_now_local(); }

GListModel *notify_history(void) { return G_LIST_MODEL(history); }
void notify_watch(gpointer lifetime, AndesiteFunc fn, gpointer data) { watchers_add(&watchers, lifetime, fn, data); }

guint notify_unread(void)
{
    guint count = 0;
    for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(history)); i++) {
        g_autoptr(ShellNotification) n = g_list_model_get_item(G_LIST_MODEL(history), i);
        count += !n->read;
    }
    return count;
}

void notify_mark_read(void)
{
    for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(history)); i++) {
        g_autoptr(ShellNotification) n = g_list_model_get_item(G_LIST_MODEL(history), i);
        n->read = TRUE;
    }
    watchers_notify(&watchers);
}

GPtrArray *notify_lock_summary(void)
{
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    g_autoptr(GHashTable) counts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    if (!g_settings_get_boolean(andesite_settings(), "lock-screen-notifications"))
        return out;
    for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(history)); i++) {
        g_autoptr(ShellNotification) n = g_list_model_get_item(G_LIST_MODEL(history), i);
        if (!n->read)
            g_hash_table_replace(counts, g_strdup(n->app_name),
                                 GUINT_TO_POINTER(GPOINTER_TO_UINT(g_hash_table_lookup(counts, n->app_name)) + 1));
    }
    GHashTableIter it;
    gpointer name, count;
    g_hash_table_iter_init(&it, counts);
    while (g_hash_table_iter_next(&it, &name, &count)) {
        guint c = GPOINTER_TO_UINT(count);
        g_ptr_array_add(out, c == 1 ? g_strdup_printf("%s: 1 notification", (char *)name) : g_strdup_printf("%s: %u notifications", (char *)name, c));
    }
    return out;
}

/* --- Closing -------------------------------------------------------------- */

static void emit(ShellNotification *n, const char *signal, GVariant *params)
{
    if (bus && n->sender)
        g_dbus_connection_emit_signal(bus, n->sender, "/org/freedesktop/Notifications", "org.freedesktop.Notifications", signal, params, NULL);
    else
        g_variant_unref(g_variant_ref_sink(params));
}

static void popup_remove(ShellNotification *n)
{
    n->popup_pending = FALSE;
    g_clear_handle_id(&n->expire_id, g_source_remove);
    if (n->popup) {
        GtkWidget *card = g_steal_pointer(&n->popup);
        gtk_box_remove(GTK_BOX(popups), card);
        if (!gtk_widget_get_first_child(popups))
            gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
    }
}

/* reason: 1 expired, 2 dismissed, 3 closed by the program */
static void close_notification(ShellNotification *n, guint reason)
{
    guint at;
    g_object_ref(n);
    popup_remove(n);
    if (g_list_store_find(history, n, &at))
        g_list_store_remove(history, at);
    emit(n, "NotificationClosed", g_variant_new("(uu)", n->id, reason));
    g_object_unref(n);
    watchers_notify(&watchers);
}

/* A transient notification is never kept in the history once its pop-up is gone. */
static void popup_discard(ShellNotification *n)
{
    if (n->transient)
        close_notification(n, 1);
    else
        popup_remove(n);
}

void notify_clear(void)
{
    while (g_list_model_get_n_items(G_LIST_MODEL(history))) {
        g_autoptr(ShellNotification) n = g_list_model_get_item(G_LIST_MODEL(history), 0);
        close_notification(n, 2);
    }
}

static gboolean on_expire(gpointer data)
{
    ShellNotification *n = data;
    n->expire_id = 0;
    g_object_ref(n);
    popup_remove(n);
    if (n->transient)
        close_notification(n, 1);
    g_object_unref(n);
    return G_SOURCE_REMOVE;
}

static void activate(ShellNotification *n, const char *action)
{
    g_object_ref(n);
    if (n->fn) {
        n->fn(action, n->data);
    } else if (n->sender) {
        g_autoptr(GdkAppLaunchContext) context = gdk_display_get_app_launch_context(gdk_display_get_default());
        g_autofree char *token = g_app_launch_context_get_startup_notify_id(G_APP_LAUNCH_CONTEXT(context), NULL, NULL);
        if (token)
            emit(n, "ActivationToken", g_variant_new("(us)", n->id, token));
        emit(n, "ActionInvoked", g_variant_new("(us)", n->id, action));
    }
    panels_close_all();
    if (n->resident)
        popup_remove(n);
    else
        close_notification(n, 2);
    g_object_unref(n);
}

/* --- Pictures ------------------------------------------------------------- */

typedef struct { GdkTexture *texture; char *files[2]; int size; } Picture; /* the pixels, or the files to try */

static void picture_free(gpointer data)
{
    Picture *p = data;
    g_clear_object(&p->texture);
    g_free(p->files[0]);
    g_free(p->files[1]);
    g_free(p);
}

static void picture_thread(GTask *task, gpointer source, gpointer data, GCancellable *c)
{
    Picture *p = data;
    for (int i = 0; i < 2 && !p->texture; i++)
        p->texture = p->files[i] ? gdk_texture_new_from_filename(p->files[i], NULL) : NULL;
    g_task_return_pointer(task, p->texture ? texture_shrink(p->texture, p->size) : NULL, g_object_unref);
}

static void on_picture(GObject *source, GAsyncResult *result, gpointer data)
{
    ShellNotification *n = SHELL_NOTIFICATION(source);
    g_autoptr(GError) error = NULL;
    GdkTexture *t = g_task_propagate_pointer(G_TASK(result), &error);
    if (error)
        return; /* replaced meanwhile */
    g_clear_object(&n->loading);
    n->image = t;
    g_signal_emit(n, picture_signal, 0);
}

/* The card shows at once; its picture follows. Programs send photos of any size, and the history keeps a
 * hundred notifications: keep only what the card shows. */
static void load_picture(ShellNotification *n, GdkTexture *texture, const char *file, const char *other)
{
    int size = PICTURE * gtk_widget_get_scale_factor(GTK_WIDGET(window));
    if (n->loading)
        g_cancellable_cancel(n->loading);
    g_clear_object(&n->loading);
    g_clear_object(&n->image);
    if (texture && gdk_texture_get_width(texture) <= size && gdk_texture_get_height(texture) <= size) {
        n->image = g_object_ref(texture);
        return;
    }
    if (!texture && !file && !other)
        return;
    Picture *p = g_new0(Picture, 1);
    *p = (Picture){ texture ? g_object_ref(texture) : NULL, { g_strdup(file), g_strdup(other) }, size };
    n->loading = g_cancellable_new();
    g_autoptr(GTask) task = g_task_new(n, n->loading, on_picture, NULL);
    g_task_set_task_data(task, p, picture_free);
    g_task_run_in_thread(task, picture_thread);
}

/* --- Cards ---------------------------------------------------------------- */

static gboolean has_action(ShellNotification *n, const char *id)
{
    for (char **a = n->actions; a && a[0] && a[1]; a += 2)
        if (g_str_equal(a[0], id))
            return TRUE;
    return FALSE;
}

static void on_action(GtkButton *b, ShellNotification *n) { activate(n, g_object_get_data(G_OBJECT(b), "action")); }
static void on_dismiss(GtkButton *b, ShellNotification *n) { close_notification(n, 2); }

static void on_card(GtkGestureClick *g, int count, double x, double y, ShellNotification *n)
{
    GtkWidget *card = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    GtkWidget *hit = gtk_widget_pick(card, x, y, GTK_PICK_DEFAULT);
    if (hit && gtk_widget_get_ancestor(hit, GTK_TYPE_BUTTON))
        return;
    if (n->fn || has_action(n, "default")) {
        activate(n, "default");
        return;
    }
    /* No action of its own: bring its program to the front. */
    GListModel *list = windows_list();
    GDesktopAppInfo *app = apps_for_window(n->app_id);
    for (guint i = 0; app && i < g_list_model_get_n_items(list); i++) {
        g_autoptr(ShellWindow) w = g_list_model_get_item(list, i);
        if (apps_for_window(shell_window_app_id(w)) == app) {
            shell_window_activate(w);
            break;
        }
    }
    popup_remove(n);
}

static void on_hover(GtkEventControllerMotion *c, double x, double y, ShellNotification *n) { g_clear_handle_id(&n->expire_id, g_source_remove); }

static void on_unhover(GtkEventControllerMotion *c, ShellNotification *n)
{
    if (n->popup && n->timeout && !n->expire_id)
        n->expire_id = g_timeout_add(2500, on_expire, n);
}

static char *when(GDateTime *time)
{
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    gint64 minutes = g_date_time_difference(now, time) / G_TIME_SPAN_MINUTE;
    if (minutes < 1) return g_strdup("now");
    if (minutes < 60) return g_strdup_printf("%d min", (int)minutes);
    if (g_date_time_get_day_of_year(now) == g_date_time_get_day_of_year(time) && minutes < 24 * 60)
        return g_date_time_format(time, g_settings_get_boolean(andesite_settings(), "clock-24h") ? "%H:%M" : "%-I:%M %p");
    return g_date_time_format(time, "%-d %b");
}

static void set_picture(GtkImage *image, ShellNotification *n)
{
    if (n->image || n->loading) {
        gtk_image_set_from_paintable(image, n->image ? GDK_PAINTABLE(n->image) : NULL);
        gtk_image_set_pixel_size(image, PICTURE);
        return;
    }
    GDesktopAppInfo *app = apps_for_window(n->app_id);
    GtkIconTheme *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
    gboolean own = n->icon && *n->icon && gtk_icon_theme_has_icon(theme, n->icon);
    if (own) gtk_image_set_from_icon_name(image, n->icon);
    else if (app) apps_set_image(image, app);
    else gtk_image_set_from_icon_name(image, "preferences-system-notifications-symbolic");
    gboolean symbolic = own && g_str_has_suffix(n->icon, "-symbolic");
    gtk_image_set_pixel_size(image, symbolic || (!own && !app) ? 22 : 36);
    if (symbolic || (!own && !app))
        gtk_widget_add_css_class(GTK_WIDGET(image), "round-icon");
}

void notify_card_refresh(GtkWidget *card, ShellNotification *n)
{
    g_autofree char *time = when(n->time);
    gtk_label_set_text(g_object_get_data(G_OBJECT(card), "clock"), time);
}

GtkWidget *notify_card_new(ShellNotification *n, gboolean popup)
{
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3), *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(card, "notification");
    if (n->urgent)
        gtk_widget_add_css_class(card, "urgent");

    GtkWidget *image = gtk_image_new();
    gtk_widget_set_valign(image, GTK_ALIGN_START);
    set_picture(GTK_IMAGE(image), n);
    g_signal_connect_object(n, "picture", G_CALLBACK(set_picture), image, G_CONNECT_SWAPPED);
    gtk_box_append(GTK_BOX(row), image);

    g_autofree char *time = when(n->time);
    GtkWidget *name = gtk_label_new(n->app_name), *clock = gtk_label_new(time);
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(name), 0);
    gtk_widget_set_hexpand(name, TRUE);
    gtk_widget_add_css_class(name, "caption");
    gtk_widget_add_css_class(name, "dim-label");
    gtk_widget_add_css_class(clock, "caption");
    gtk_widget_add_css_class(clock, "dim-label");
    g_object_set_data(G_OBJECT(card), "clock", clock);
    GtkWidget *x = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_add_css_class(x, "flat");
    gtk_widget_add_css_class(x, "circular");
    gtk_widget_add_css_class(x, "small");
    gtk_widget_set_tooltip_text(x, "Dismiss");
    g_signal_connect_object(x, "clicked", G_CALLBACK(on_dismiss), n, 0);
    gtk_box_append(GTK_BOX(head), name);
    gtk_box_append(GTK_BOX(head), clock);
    gtk_box_append(GTK_BOX(head), x);
    gtk_box_append(GTK_BOX(texts), head);

    GtkWidget *title = gtk_label_new(n->summary);
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_label_set_wrap(GTK_LABEL(title), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(title), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_lines(GTK_LABEL(title), 2);
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(title, "heading");
    gtk_box_append(GTK_BOX(texts), title);
    g_autoptr(GString) spoken = g_string_new(NULL);
    g_string_printf(spoken, "%s: %s", n->app_name, n->summary);
    if (n->body && *n->body) {
        GtkWidget *body = gtk_label_new(NULL);
        /* Programs may send a little markup; what does not parse is shown as it is. */
        if (pango_parse_markup(n->body, -1, 0, NULL, NULL, NULL, NULL)) gtk_label_set_markup(GTK_LABEL(body), n->body);
        else gtk_label_set_text(GTK_LABEL(body), n->body);
        gtk_label_set_xalign(GTK_LABEL(body), 0);
        gtk_label_set_wrap(GTK_LABEL(body), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(body), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_lines(GTK_LABEL(body), popup ? 4 : 8);
        gtk_label_set_ellipsize(GTK_LABEL(body), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(body), 40);
        gtk_box_append(GTK_BOX(texts), body);
        g_string_append_printf(spoken, ". %s", gtk_label_get_text(GTK_LABEL(body)));
    }
    g_object_set_data_full(G_OBJECT(card), "spoken", g_strdup(spoken->str), g_free);
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_box_append(GTK_BOX(row), texts);
    gtk_box_append(GTK_BOX(card), row);

    GtkWidget *buttons = NULL;
    for (char **a = n->actions; a && a[0] && a[1]; a += 2) {
        if (g_str_equal(a[0], "default"))
            continue;
        if (!buttons) {
            buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            gtk_box_set_homogeneous(GTK_BOX(buttons), TRUE);
            gtk_box_append(GTK_BOX(card), buttons);
        }
        GtkWidget *b = gtk_button_new_with_label(a[1]);
        g_object_set_data_full(G_OBJECT(b), "action", g_strdup(a[0]), g_free);
        g_signal_connect_object(b, "clicked", G_CALLBACK(on_action), n, 0);
        gtk_box_append(GTK_BOX(buttons), b);
    }

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect_object(click, "released", G_CALLBACK(on_card), n, 0);
    gtk_widget_add_controller(card, GTK_EVENT_CONTROLLER(click));
    if (popup) {
        GtkEventController *motion = gtk_event_controller_motion_new();
        g_signal_connect_object(motion, "enter", G_CALLBACK(on_hover), n, 0);
        g_signal_connect_object(motion, "leave", G_CALLBACK(on_unhover), n, 0);
        gtk_widget_add_controller(card, motion);
    }
    return card;
}

/* --- Showing -------------------------------------------------------------- */

static void show_popup(ShellNotification *n)
{
    n->popup_pending = FALSE;
    int count = 0;
    for (GtkWidget *c = gtk_widget_get_first_child(popups); c; c = gtk_widget_get_next_sibling(c))
        count++;
    if (count >= MAX_POPUPS) /* the oldest is on top */
        popup_discard(g_object_get_data(G_OBJECT(gtk_widget_get_first_child(popups)), "notification"));
    n->popup = notify_card_new(n, TRUE);
    g_object_set_data_full(G_OBJECT(n->popup), "notification", g_object_ref(n), g_object_unref);
    gtk_widget_add_css_class(n->popup, "shell-card");
    gtk_widget_add_css_class(n->popup, "open");
    gtk_box_append(GTK_BOX(popups), n->popup);
    if (!gtk_widget_get_visible(GTK_WIDGET(window))) {
        /* Keep the height of the window at what the cards need. */
        gtk_window_set_default_size(window, 400, 1);
        gtk_window_present(window);
    }
    andesite_say(window, g_object_get_data(G_OBJECT(n->popup), "spoken")); /* it never gets the focus */
    if (n->timeout)
        n->expire_id = g_timeout_add(n->timeout, on_expire, n);
}

/* A burst arrives in one main-loop batch. Build cards only for the newest pop-ups that stay on screen. */
static gboolean show_popups(gpointer data)
{
    popup_id = 0;
    g_autoptr(GPtrArray) pending = g_ptr_array_new_with_free_func(g_object_unref);
    guint count = g_list_model_get_n_items(G_LIST_MODEL(history));
    for (guint i = count; i > 0; i--) {
        ShellNotification *n = g_list_model_get_item(G_LIST_MODEL(history), i - 1);
        if (n->popup_pending)
            g_ptr_array_add(pending, n);
        else
            g_object_unref(n);
    }
    gboolean blocked = center_is_open() || quick_is_open() || lock_is_locked();
    guint skip = blocked ? pending->len : (pending->len > MAX_POPUPS ? pending->len - MAX_POPUPS : 0);
    for (guint i = 0; i < pending->len; i++) {
        ShellNotification *n = pending->pdata[i];
        if (i < skip)
            popup_discard(n);
        else
            show_popup(n);
    }
    return G_SOURCE_REMOVE;
}

static void show(ShellNotification *n)
{
    guint at;
    gboolean quiet = g_settings_get_boolean(andesite_settings(), "do-not-disturb") && !n->urgent;
    g_auto(GStrv) muted = g_settings_get_strv(andesite_settings(), "muted-apps");
    for (char **m = muted; *m && n->app_id; m++) /* with or without ".desktop" */
        quiet |= g_str_has_prefix(*m, n->app_id) && (!(*m)[strlen(n->app_id)] || g_str_equal(*m + strlen(n->app_id), ".desktop")) && !n->urgent;

    popup_remove(n);
    if (g_list_store_find(history, n, &at)) { /* the program replaced it: the history needs a card with the new text */
        g_list_store_remove(history, at);
        g_date_time_unref(n->time);
        n->time = g_date_time_new_now_local();
    }
    g_list_store_insert(history, 0, n);
    while (g_list_model_get_n_items(G_LIST_MODEL(history)) > MAX_HISTORY) {
        g_autoptr(ShellNotification) old = g_list_model_get_item(G_LIST_MODEL(history), MAX_HISTORY);
        close_notification(old, 1);
    }
    n->read = center_is_open();
    watchers_notify(&watchers);
    if (quiet || center_is_open() || quick_is_open() || lock_is_locked()) {
        if (n->transient)
            close_notification(n, 1);
        return;
    }
    n->popup_pending = TRUE;
    if (!popup_id)
        popup_id = g_idle_add(show_popups, NULL);
}

static ShellNotification *find(guint id, const char *tag)
{
    for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(history)); i++) {
        g_autoptr(ShellNotification) n = g_list_model_get_item(G_LIST_MODEL(history), i);
        if ((id && n->id == id) || (tag && g_strcmp0(n->tag, tag) == 0))
            return n; /* the store keeps it */
    }
    return NULL;
}

void notify_send(const char *tag, const char *icon, const char *summary, const char *body,
                 const char *const *actions, gboolean urgent, NotifyFunc fn, gpointer data, GDestroyNotify destroy)
{
    ShellNotification *old = find(0, tag);
    if (old)
        close_notification(old, 3);
    g_autoptr(ShellNotification) n = g_object_new(SHELL_TYPE_NOTIFICATION, NULL);
    n->id = next_id++;
    n->tag = g_strdup(tag);
    n->app_name = g_strdup("Andesite");
    n->icon = g_strdup(icon);
    n->summary = g_strdup(summary);
    n->body = body ? g_markup_escape_text(body, -1) : NULL;
    n->actions = g_strdupv((char **)actions);
    n->urgent = urgent;
    n->timeout = urgent ? 0 : 7000;
    n->fn = fn;
    n->data = data;
    n->destroy = destroy;
    load_picture(n, NULL, icon && g_path_is_absolute(icon) ? icon : NULL, NULL);
    show(n);
}

/* --- D-Bus ---------------------------------------------------------------- */

static GdkTexture *image_from_hint(GVariant *hints, char **file)
{
    static const char *const names[] = { "image-data", "image_data", "icon_data" };
    for (gsize i = 0; i < G_N_ELEMENTS(names); i++) {
        g_autoptr(GVariant) v = g_variant_lookup_value(hints, names[i], G_VARIANT_TYPE("(iiibiiay)"));
        if (!v)
            continue;
        int w, h, stride, bits, channels;
        gboolean alpha;
        g_autoptr(GVariant) data = NULL;
        g_variant_get(v, "(iiibii@ay)", &w, &h, &stride, &alpha, &bits, &channels, &data);
        gsize size = g_variant_get_size(data);
        if (bits != 8 || channels != (alpha ? 4 : 3) || w < 1 || h < 1 || w > 4096 || h > 4096 ||
            stride < w * channels || size < (gsize)stride * (h - 1) + (gsize)w * channels)
            continue;
        g_autoptr(GBytes) bytes = g_variant_get_data_as_bytes(data);
        return gdk_memory_texture_new(w, h, alpha ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8, bytes, stride);
    }
    g_autofree char *path = NULL;
    if (g_variant_lookup(hints, "image-path", "s", &path) || g_variant_lookup(hints, "image_path", "s", &path)) {
        if (g_str_has_prefix(path, "file:")) *file = g_filename_from_uri(path, NULL, NULL);
        else if (g_path_is_absolute(path)) *file = g_steal_pointer(&path);
    }
    return NULL;
}

static guint notify_received(const char *sender, GVariant *params)
{
    const char *app_name, *icon, *summary, *body;
    guint replaces;
    int timeout;
    g_auto(GStrv) actions = NULL;
    g_autoptr(GVariant) hints = NULL;
    g_variant_get(params, "(&su&s&s&s^as@a{sv}i)", &app_name, &replaces, &icon, &summary, &body, &actions, &hints, &timeout);

    ShellNotification *old = replaces ? find(replaces, NULL) : NULL;
    if (old && g_strcmp0(old->sender, sender) != 0)
        old = NULL; /* nobody replaces another program's notification */
    g_autoptr(ShellNotification) n = old ? g_object_ref(old) : g_object_new(SHELL_TYPE_NOTIFICATION, NULL);
    if (!old)
        n->id = next_id++;
    guchar urgency = 1;
    g_variant_lookup(hints, "urgency", "y", &urgency);
    g_free(n->app_id);
    n->app_id = NULL;
    g_variant_lookup(hints, "desktop-entry", "s", &n->app_id);
    GDesktopAppInfo *app = apps_for_window(n->app_id ? n->app_id : app_name);
    if (!n->app_id && app) {
        n->app_id = g_strdup(g_app_info_get_id(G_APP_INFO(app)));
        if (g_str_has_suffix(n->app_id, ".desktop"))
            n->app_id[strlen(n->app_id) - 8] = 0;
    }
    g_set_str(&n->sender, sender);
    g_set_str(&n->app_name, app ? g_app_info_get_display_name(G_APP_INFO(app)) : *app_name ? app_name : "Notification");
    g_set_str(&n->icon, icon);
    g_set_str(&n->summary, summary);
    g_set_str(&n->body, body);
    g_strfreev(n->actions);
    n->actions = g_steal_pointer(&actions);
    n->urgent = urgency == 2;
    n->transient = n->resident = FALSE;
    g_variant_lookup(hints, "transient", "b", &n->transient);
    g_variant_lookup(hints, "resident", "b", &n->resident);
    n->timeout = notify_timeout_ms(n->urgent, timeout, urgency);
    g_autofree char *file = NULL;
    g_autoptr(GdkTexture) image = image_from_hint(hints, &file);
    load_picture(n, image, file, g_path_is_absolute(icon) ? icon : NULL);
    show(n);
    return n->id;
}

static const char introspection[] =
    "<node><interface name='org.freedesktop.Notifications'>"
    "<method name='GetCapabilities'><arg type='as' direction='out'/></method>"
    "<method name='Notify'><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='s' direction='in'/>"
    "<arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='as' direction='in'/><arg type='a{sv}' direction='in'/>"
    "<arg type='i' direction='in'/><arg type='u' direction='out'/></method>"
    "<method name='CloseNotification'><arg type='u' direction='in'/></method>"
    "<method name='GetServerInformation'><arg type='s' direction='out'/><arg type='s' direction='out'/><arg type='s' direction='out'/><arg type='s' direction='out'/></method>"
    "<signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal>"
    "<signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal>"
    "<signal name='ActivationToken'><arg type='u'/><arg type='s'/></signal>"
    "</interface></node>";

static void on_call(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method,
                    GVariant *params, GDBusMethodInvocation *call, gpointer data)
{
    if (g_str_equal(method, "Notify")) {
        g_dbus_method_invocation_return_value(call, g_variant_new("(u)", notify_received(sender, params)));
    } else if (g_str_equal(method, "CloseNotification")) {
        guint id;
        g_variant_get(params, "(u)", &id);
        ShellNotification *n = find(id, NULL);
        if (n && g_strcmp0(n->sender, sender) == 0)
            close_notification(n, 3);
        g_dbus_method_invocation_return_value(call, NULL);
    } else if (g_str_equal(method, "GetCapabilities")) {
        static const char *const caps[] = { "actions", "body", "body-markup", "icon-static", "persistence", NULL };
        g_dbus_method_invocation_return_value(call, g_variant_new("(^as)", caps));
    } else {
        g_dbus_method_invocation_return_value(call, g_variant_new("(ssss)", "andesite-shell", "Andesite", ANDESITE_VERSION, "1.2"));
    }
}

static void on_bus(GDBusConnection *connection, const char *name, gpointer data)
{
    static const GDBusInterfaceVTable vtable = { on_call, NULL, NULL };
    g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(introspection, NULL);
    bus = connection;
    g_dbus_connection_register_object(connection, "/org/freedesktop/Notifications", node->interfaces[0], &vtable, NULL, NULL, NULL);
}

static void on_lost(GDBusConnection *connection, const char *name, gpointer data)
{
    g_message("another program owns %s", name);
}

/* The card of a panel takes the place of the pop-ups; they stay in the history. */
static void make_room(gpointer data)
{
    GtkWidget *c;
    while ((quick_is_open() || center_is_open()) && (c = gtk_widget_get_first_child(popups)))
        popup_discard(g_object_get_data(G_OBJECT(c), "notification"));
    /* On a small screen Start reaches the corner: keep off its buttons */
    gboolean top = start_is_open() || andesite_is_dock_style();
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_TOP, top);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_BOTTOM, !top);
    gtk_widget_set_valign(popups, top ? GTK_ALIGN_START : GTK_ALIGN_END);
    if (top) gtk_widget_add_css_class(GTK_WIDGET(window), "from-top");
    else gtk_widget_remove_css_class(GTK_WIDGET(window), "from-top");
}

static void on_style(GSettings *s, const char *key, gpointer data) { make_room(NULL); }

void notify_init(void)
{
    history = g_list_store_new(SHELL_TYPE_NOTIFICATION);
    window = layer_window_new("popups", "Notifications", GTK_LAYER_SHELL_LAYER_OVERLAY, NULL);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_keyboard_mode(window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    popups = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(popups, 400, -1);
    gtk_widget_set_valign(popups, GTK_ALIGN_END);
    gtk_window_set_child(window, popups);
    g_bus_own_name(G_BUS_TYPE_SESSION, "org.freedesktop.Notifications", G_BUS_NAME_OWNER_FLAGS_REPLACE, on_bus, NULL, on_lost, NULL, NULL);
    panels_watch(NULL, make_room, NULL);
    g_signal_connect(andesite_settings(), "changed::desktop-style", G_CALLBACK(on_style), NULL);
}
