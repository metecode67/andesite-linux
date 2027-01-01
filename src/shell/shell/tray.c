/* Tray icons of other programs: the StatusNotifierItem watcher and host.
 *
 * Items belong to other programs, so every name, picture and menu they give us
 * is bounded, read asynchronously, and never waited for on the main loop. */
#include "shell.h"
#include <string.h>

enum {
    MAX_ITEMS = 64,
    MAX_STRING = 256,
    MAX_PIXMAP = 128,
    MAX_PIXMAPS = 32,
    MAX_MENU_ITEMS = 64,
    MAX_MENU_LABEL = 128,
    MAX_MENU_DEPTH = 4,
    CALL_TIMEOUT = 1500,
    ABOUT_TIMEOUT = 500,
};

typedef struct TrayItem TrayItem;

typedef struct {
    GtkWidget *box;
    int size;
    GHashTable *buttons; /* TrayItem* -> GtkWidget* */
} TrayBox;

struct TrayItem {
    gint refs;
    gboolean alive;
    char *service, *path, *sender, *registered;
    char *id, *title, *icon_name, *status, *menu_path;
    GdkTexture *texture;
    GCancellable *cancel;
    gboolean fetching, refresh_again;
    guint signal_id, sni_signal_id;
};

typedef struct {
    TrayItem *item;
    GWeakRef button;
} MenuRequest;

static GDBusConnection *bus;
static GPtrArray *items;
static GPtrArray *boxes;
static guint owner_sub;
static guint watcher_owner;

static void set_class(GtkWidget *w, const char *class, gboolean on)
{
    if (on) gtk_widget_add_css_class(w, class);
    else gtk_widget_remove_css_class(w, class);
}

/* --- Items, bounded ------------------------------------------------------- */

static TrayItem *item_ref(TrayItem *item)
{
    g_atomic_int_inc(&item->refs);
    return item;
}

static void item_unref(gpointer data)
{
    TrayItem *item = data;
    if (!g_atomic_int_dec_and_test(&item->refs))
        return;
    g_clear_object(&item->texture);
    g_clear_object(&item->cancel);
    g_free(item->service);
    g_free(item->path);
    g_free(item->sender);
    g_free(item->registered);
    g_free(item->id);
    g_free(item->title);
    g_free(item->icon_name);
    g_free(item->status);
    g_free(item->menu_path);
    g_free(item);
}

static void item_unref_closure(gpointer data, GClosure *closure) { item_unref(data); }

/* A string of at most max bytes, valid UTF-8, without control characters. */
static char *bounded_text(const char *text, gsize len, gsize max)
{
    if (!text || !len)
        return NULL;
    gsize n = MIN(len, max);
    if (n < len)
        while (n > 0 && ((const guchar *)text)[n] && (((const guchar *)text)[n] & 0xC0) == 0x80)
            n--;
    if (!n || !g_utf8_validate(text, n, NULL))
        return NULL;
    char *out = g_strndup(text, n);
    for (gsize i = 0; i < n; i++)
        if ((guchar)out[i] < 0x20 || out[i] == 0x7f)
            out[i] = ' ';
    g_strstrip(out);
    if (!*out) {
        g_free(out);
        return NULL;
    }
    return out;
}

static char *lookup_text(GVariant *props, const char *key, gsize max)
{
    g_autoptr(GVariant) v = g_variant_lookup_value(props, key, G_VARIANT_TYPE_STRING);
    if (!v)
        return NULL;
    gsize len = 0;
    const char *s = g_variant_get_string(v, &len);
    return bounded_text(s, len, max);
}

/* SNI says ARGB32 network byte order ([A,R,G,B]); some toolkits send native
 * QImage bytes ([B,G,R,A]). One of the end bytes is the alpha channel; use
 * whichever end behaves like alpha more often. Opaque icons follow the spec. */
static GdkMemoryFormat pixmap_format(const guint8 *pixels, gsize count)
{
    gsize first = 0, last = 0, step = count > 4096 ? count / 4096 : 1;
    for (gsize i = 0; i < count; i += step) {
        if (pixels[i * 4] == 0 || pixels[i * 4] == 255) first++;
        if (pixels[i * 4 + 3] == 0 || pixels[i * 4 + 3] == 255) last++;
    }
    return last > first ? GDK_MEMORY_B8G8R8A8 : GDK_MEMORY_A8R8G8B8;
}

static GdkTexture *parse_pixmaps(GVariant *pixmaps)
{
    if (!pixmaps || !g_variant_is_of_type(pixmaps, G_VARIANT_TYPE("a(iiay)")))
        return NULL;
    GVariantIter iter;
    g_variant_iter_init(&iter, pixmaps);
    GdkTexture *best = NULL;
    gsize best_pixels = 0;
    gint w, h;
    GVariant *data;
    guint seen = 0;
    while (seen++ < MAX_PIXMAPS && g_variant_iter_next(&iter, "(ii@ay)", &w, &h, &data)) {
        gsize n = 0;
        const guint8 *pixels = g_variant_get_fixed_array(data, &n, sizeof(guint8));
        if (w >= 1 && h >= 1 && w <= MAX_PIXMAP && h <= MAX_PIXMAP && n >= (gsize)w * h * 4) {
            gsize count = (gsize)w * h;
            if (count > best_pixels) {
                gsize bytes = count * 4;
                g_autoptr(GBytes) raw = g_bytes_new(pixels, bytes);
                GdkTexture *texture = gdk_memory_texture_new(w, h, pixmap_format(pixels, count), raw, w * 4);
                if (texture) {
                    g_clear_object(&best);
                    best = texture;
                    best_pixels = count;
                }
            }
        }
        g_variant_unref(data);
    }
    return best;
}

static void tray_item_update_buttons(TrayItem *item);
static void tray_item_parse(TrayItem *item, GVariant *props)
{
    char *title = lookup_text(props, "Title", MAX_STRING);
    char *id = lookup_text(props, "Id", MAX_STRING);
    char *status = lookup_text(props, "Status", 32);
    char *icon_name = lookup_text(props, "IconName", MAX_STRING);
    if (icon_name && strchr(icon_name, '/')) {
        g_free(icon_name);
        icon_name = NULL;
    }
    g_autoptr(GVariant) pixmaps = g_variant_lookup_value(props, "IconPixmap", G_VARIANT_TYPE("a(iiay)"));
    g_autoptr(GdkTexture) texture = parse_pixmaps(pixmaps);
    char *menu_path = NULL;
    g_autoptr(GVariant) menu = g_variant_lookup_value(props, "Menu", G_VARIANT_TYPE_OBJECT_PATH);
    if (menu) {
        const char *p = g_variant_get_string(menu, NULL);
        if (g_variant_is_object_path(p) && strlen(p) <= MAX_STRING)
            menu_path = g_strdup(p);
    }
    g_free(item->title); item->title = title;
    g_free(item->id); item->id = id;
    g_free(item->status); item->status = status;
    g_free(item->icon_name); item->icon_name = icon_name;
    g_free(item->menu_path); item->menu_path = menu_path;
    g_clear_object(&item->texture);
    item->texture = g_steal_pointer(&texture);
    tray_item_update_buttons(item);
}

/* --- D-Bus calls to items ------------------------------------------------- */

static void ignore_reply(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    (void)reply;
}

static void call_item(TrayItem *item, const char *method, GVariant *params)
{
    if (!bus || !item->alive)
        return;
    g_dbus_connection_call(bus, item->service, item->path, "org.kde.StatusNotifierItem", method, params, NULL,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_TIMEOUT, NULL, ignore_reply, NULL);
}

static void item_refresh(TrayItem *item);
static void on_item_properties(GObject *source, GAsyncResult *result, gpointer data)
{
    TrayItem *item = data;
    item->fetching = FALSE;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    if (item->alive && reply) {
        g_autoptr(GVariant) props = g_variant_get_child_value(reply, 0);
        if (g_variant_is_of_type(props, G_VARIANT_TYPE("a{sv}")))
            tray_item_parse(item, props);
        if (item->refresh_again) {
            item->refresh_again = FALSE;
            item_refresh(item);
        }
    }
    if (!item->alive || error)
        item->refresh_again = FALSE;
    item_unref(item);
}

static void item_refresh(TrayItem *item)
{
    if (!bus || !item->alive)
        return;
    if (item->fetching) {
        item->refresh_again = TRUE;
        return;
    }
    item->fetching = TRUE;
    item->refresh_again = FALSE;
    g_clear_object(&item->cancel);
    item->cancel = g_cancellable_new();
    g_dbus_connection_call(bus, item->service, item->path, "org.freedesktop.DBus.Properties", "GetAll",
                           g_variant_new("(s)", "org.kde.StatusNotifierItem"), G_VARIANT_TYPE("(a{sv})"),
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_TIMEOUT, item->cancel, on_item_properties, item_ref(item));
}

static void on_item_props_changed(GDBusConnection *connection, const char *sender, const char *path,
                                  const char *interface, const char *signal, GVariant *params, gpointer data)
{
    TrayItem *item = data;
    if (!item->alive)
        return;
    const char *iface = NULL;
    g_autoptr(GVariant) changed = NULL, invalid = NULL;
    g_variant_get(params, "(&s@a{sv}@as)", &iface, &changed, &invalid);
    if (g_strcmp0(iface, "org.kde.StatusNotifierItem") == 0)
        item_refresh(item);
}

/* Qt and other StatusNotifierItem implementations emit interface-specific
 * signals rather than (or in addition to) PropertiesChanged. The item refresh
 * coalesces bursts and fetches the complete current property set. */
static void on_item_signal(GDBusConnection *connection, const char *sender, const char *path,
                           const char *interface, const char *signal, GVariant *params, gpointer data)
{
    TrayItem *item = data;
    if (item->alive && (g_str_equal(signal, "NewTitle") || g_str_equal(signal, "NewIcon") ||
                        g_str_equal(signal, "NewStatus")))
        item_refresh(item);
}

static void item_unsubscribe(TrayItem *item)
{
    if (item->signal_id) {
        g_dbus_connection_signal_unsubscribe(bus, item->signal_id);
        item->signal_id = 0;
    }
    if (item->sni_signal_id) {
        g_dbus_connection_signal_unsubscribe(bus, item->sni_signal_id);
        item->sni_signal_id = 0;
    }
}

static void item_subscribe(TrayItem *item)
{
    item->signal_id = g_dbus_connection_signal_subscribe(bus, item->sender, "org.freedesktop.DBus.Properties",
                                                         "PropertiesChanged", item->path, "org.kde.StatusNotifierItem",
                                                         G_DBUS_SIGNAL_FLAGS_NONE, on_item_props_changed, item, NULL);
    item->sni_signal_id = g_dbus_connection_signal_subscribe(bus, item->sender, "org.kde.StatusNotifierItem",
                                                             NULL, item->path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                             on_item_signal, item, NULL);
}

/* --- Menu from com.canonical.dbusmenu ------------------------------------- */

static void menu_request_free(MenuRequest *request)
{
    g_weak_ref_clear(&request->button);
    item_unref(request->item);
    g_free(request);
}

static void call_menu_event(TrayItem *item, int id, const char *event)
{
    if (!bus || !item->alive || !item->menu_path)
        return;
    g_dbus_connection_call(bus, item->service, item->menu_path, "com.canonical.dbusmenu", "Event",
                           g_variant_new("(isvu)", id, event, g_variant_new_int32(0), (guint32)0), NULL,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_TIMEOUT, NULL, ignore_reply, NULL);
}

static void on_menu_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    call_menu_event(data, g_variant_get_int32(parameter), "clicked");
}

static void parse_menu(GMenu *menu, GVariant *children, int depth, guint *count)
{
    if (depth > MAX_MENU_DEPTH || *count >= MAX_MENU_ITEMS)
        return;
    GVariantIter iter;
    g_variant_iter_init(&iter, children);
    GVariant *wrapped;
    while (*count < MAX_MENU_ITEMS && (wrapped = g_variant_iter_next_value(&iter))) {
        g_autoptr(GVariant) node = g_variant_get_variant(wrapped);
        g_variant_unref(wrapped);
        if (!node || !g_variant_is_of_type(node, G_VARIANT_TYPE("(ia{sv}av)")))
            continue;
        g_autoptr(GVariant) id_v = g_variant_get_child_value(node, 0);
        int id = g_variant_get_int32(id_v);
        g_autoptr(GVariant) props = g_variant_get_child_value(node, 1);
        g_autoptr(GVariant) nested = g_variant_get_child_value(node, 2);
        gboolean visible = TRUE, enabled = TRUE;
        g_variant_lookup(props, "visible", "b", &visible);
        g_variant_lookup(props, "enabled", "b", &enabled);
        char *label = lookup_text(props, "label", MAX_MENU_LABEL);
        char *type = lookup_text(props, "type", 32);
        gboolean separator = type && g_str_equal(type, "separator");
        g_free(type);
        if (!visible) {
            g_free(label);
            continue;
        }
        if (g_variant_n_children(nested) > 0) {
            GMenu *sub = g_menu_new();
            guint before = *count;
            parse_menu(sub, nested, depth + 1, count);
            if (label && *count > before) {
                g_menu_append_submenu(menu, label, G_MENU_MODEL(sub));
                (*count)++;
            }
            g_object_unref(sub);
        } else if (separator) {
            g_menu_append(menu, NULL, NULL);
            (*count)++;
        } else if (label) {
            g_autoptr(GMenuItem) entry = g_menu_item_new(label, NULL);
            if (enabled)
                g_menu_item_set_action_and_target_value(entry, "tray.item", g_variant_new_int32(id));
            g_menu_append_item(menu, entry);
            (*count)++;
        }
        g_free(label);
    }
}

static void on_menu_layout(GObject *source, GAsyncResult *result, gpointer data)
{
    MenuRequest *request = data;
    TrayItem *item = request->item;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    GtkWidget *button = g_weak_ref_get(&request->button);
    if (reply && button && item->alive) {
        g_autoptr(GVariant) layout = g_variant_get_child_value(reply, 1);
        g_autoptr(GMenu) menu = g_menu_new();
        guint count = 0;
        if (g_variant_is_of_type(layout, G_VARIANT_TYPE("(ia{sv}av)"))) {
            g_autoptr(GVariant) children = g_variant_get_child_value(layout, 2);
            parse_menu(menu, children, 0, &count);
        }
        if (count) {
            GSimpleActionGroup *actions = g_simple_action_group_new();
            GSimpleAction *action = g_simple_action_new("item", G_VARIANT_TYPE_INT32);
            g_signal_connect_data(action, "activate", G_CALLBACK(on_menu_action), item_ref(item), item_unref_closure, 0);
            g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(action));
            g_object_unref(action);
            menu_popup(button, G_MENU_MODEL(menu), "tray", G_ACTION_GROUP(actions), 0, 0);
            g_object_unref(actions);
        } else if (item->alive) {
            call_item(item, "ContextMenu", g_variant_new("(ii)", 0, 0));
        }
    } else if (button && item->alive) {
        call_item(item, "ContextMenu", g_variant_new("(ii)", 0, 0));
    }
    g_clear_object(&button);
    menu_request_free(request);
}

static void open_menu_layout(MenuRequest *request)
{
    TrayItem *item = request->item;
    if (!bus || !item->alive || !item->menu_path) {
        menu_request_free(request);
        return;
    }
    static const char *const properties[] = { "label", "enabled", "visible", "type", NULL };
    g_dbus_connection_call(bus, item->service, item->menu_path, "com.canonical.dbusmenu", "GetLayout",
                           g_variant_new("(ii@as)", 0, -1, g_variant_new_strv(properties, -1)),
                           G_VARIANT_TYPE("(u(ia{sv}av))"), G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_TIMEOUT, NULL,
                           on_menu_layout, request);
}

static void on_about_to_show(GObject *source, GAsyncResult *result, gpointer data)
{
    MenuRequest *request = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    (void)reply;
    if (request->item->alive && request->item->menu_path)
        open_menu_layout(request);
    else
        menu_request_free(request);
}

/* --- Buttons -------------------------------------------------------------- */

static const char *item_label(TrayItem *item)
{
    if (item->title && *item->title)
        return item->title;
    if (item->id && *item->id)
        return item->id;
    return "Tray icon";
}

static void tray_item_update_button(TrayItem *item, GtkWidget *button)
{
    GtkWidget *image = gtk_button_get_child(GTK_BUTTON(button));
    if (item->texture) {
        gtk_image_set_from_paintable(GTK_IMAGE(image), GDK_PAINTABLE(item->texture));
    } else {
        const char *name = item->icon_name && *item->icon_name ? item->icon_name : "image-missing";
        GtkIconTheme *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
        if (!gtk_icon_theme_has_icon(theme, name))
            name = "image-missing";
        gtk_image_set_from_icon_name(GTK_IMAGE(image), name);
    }
    const char *label = item_label(item);
    const char *old = g_object_get_data(G_OBJECT(button), "tray-label");
    if (g_strcmp0(old, label) != 0) {
        g_object_set_data_full(G_OBJECT(button), "tray-label", g_strdup(label), g_free);
        gtk_widget_set_tooltip_text(button, label);
        andesite_label(button, label);
    }
    set_class(button, "attention", g_strcmp0(item->status, "NeedsAttention") == 0);
}

static void tray_item_update_buttons(TrayItem *item)
{
    if (!boxes)
        return;
    for (guint i = 0; i < boxes->len; i++) {
        TrayBox *box = boxes->pdata[i];
        GtkWidget *button = g_hash_table_lookup(box->buttons, item);
        if (button)
            tray_item_update_button(item, button);
    }
}

static void add_click(GtkWidget *w, guint which, GCallback fn, gpointer data)
{
    GtkGesture *g = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(g), which);
    g_signal_connect(g, "pressed", fn, data);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(g));
}

static void on_tray_clicked(GtkButton *button, TrayItem *item)
{
    call_item(item, "Activate", g_variant_new("(ii)", 0, 0));
}

static void on_tray_middle(GtkGestureClick *gesture, int n, double x, double y, TrayItem *item)
{
    call_item(item, "SecondaryActivate", g_variant_new("(ii)", 0, 0));
}

static void on_tray_menu(GtkGestureClick *gesture, int n, double x, double y, TrayItem *item)
{
    GtkWidget *button = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    if (!item->menu_path) {
        call_item(item, "ContextMenu", g_variant_new("(ii)", 0, 0));
        return;
    }
    MenuRequest *request = g_new0(MenuRequest, 1);
    request->item = item_ref(item);
    g_weak_ref_init(&request->button, button);
    g_dbus_connection_call(bus, item->service, item->menu_path, "com.canonical.dbusmenu", "AboutToShow",
                           g_variant_new("(i)", 0), G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
                           ABOUT_TIMEOUT, NULL, on_about_to_show, request);
}

static GtkWidget *tray_button_new(TrayBox *box, TrayItem *item)
{
    GtkWidget *button = gtk_button_new(), *image = gtk_image_new();
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_add_css_class(button, "tray-item");
    gtk_image_set_pixel_size(GTK_IMAGE(image), box->size);
    gtk_button_set_child(GTK_BUTTON(button), image);
    g_signal_connect(button, "clicked", G_CALLBACK(on_tray_clicked), item);
    add_click(button, GDK_BUTTON_MIDDLE, G_CALLBACK(on_tray_middle), item);
    add_click(button, GDK_BUTTON_SECONDARY, G_CALLBACK(on_tray_menu), item);
    gtk_box_append(GTK_BOX(box->box), button);
    g_hash_table_insert(box->buttons, item, button);
    tray_item_update_button(item, button);
    return button;
}

static void sync_box_visibility(void)
{
    if (!boxes)
        return;
    gboolean show = items && items->len > 0;
    for (guint i = 0; i < boxes->len; i++)
        gtk_widget_set_visible(((TrayBox *)boxes->pdata[i])->box, show);
}

static void on_box_destroy(GtkWidget *widget, TrayBox *box)
{
    if (boxes)
        g_ptr_array_remove(boxes, box);
    g_hash_table_unref(box->buttons);
    g_free(box);
}

GtkWidget *tray_new(int size)
{
    TrayBox *box = g_new0(TrayBox, 1);
    box->size = size;
    box->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    box->buttons = g_hash_table_new(g_direct_hash, g_direct_equal);
    gtk_widget_add_css_class(box->box, "tray");
    if (items)
        for (guint i = 0; i < items->len; i++)
            tray_button_new(box, items->pdata[i]);
    gtk_widget_set_visible(box->box, items && items->len > 0);
    if (!boxes)
        boxes = g_ptr_array_new();
    g_ptr_array_add(boxes, box);
    g_signal_connect(box->box, "destroy", G_CALLBACK(on_box_destroy), box);
    return box->box;
}

/* --- Watcher -------------------------------------------------------------- */

static TrayItem *find_item(const char *service, const char *path)
{
    if (!items)
        return NULL;
    for (guint i = 0; i < items->len; i++) {
        TrayItem *item = items->pdata[i];
        if (g_str_equal(item->service, service) && g_str_equal(item->path, path))
            return item;
    }
    return NULL;
}

static void emit_watcher(const char *signal, GVariant *params)
{
    if (bus)
        g_dbus_connection_emit_signal(bus, NULL, "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher",
                                      signal, params, NULL);
}

static void remove_item(TrayItem *item)
{
    if (!item || !item->alive)
        return;
    item->alive = FALSE;
    item_unsubscribe(item);
    if (item->cancel)
        g_cancellable_cancel(item->cancel);
    g_ptr_array_remove(items, item);
    if (boxes) {
        for (guint i = 0; i < boxes->len; i++) {
            TrayBox *box = boxes->pdata[i];
            GtkWidget *button = g_hash_table_lookup(box->buttons, item);
            if (button) {
                g_hash_table_remove(box->buttons, item);
                gtk_box_remove(GTK_BOX(box->box), button);
            }
        }
    }
    emit_watcher("StatusNotifierItemUnregistered", g_variant_new("(s)", item->registered));
    sync_box_visibility();
    item_unref(item);
}

static void remove_all_items(void)
{
    while (items && items->len)
        remove_item(items->pdata[items->len - 1]);
}

static void on_name_owner_changed(GDBusConnection *connection, const char *sender, const char *path,
                                  const char *interface, const char *signal, GVariant *params, gpointer data)
{
    const char *name, *old_owner, *new_owner;
    g_variant_get(params, "(&s&s&s)", &name, &old_owner, &new_owner);
    for (guint i = items->len; i > 0; i--) {
        TrayItem *item = items->pdata[i - 1];
        if ((g_str_equal(item->service, name) && !*new_owner) ||
            (g_str_equal(item->sender, name) && !*new_owner) ||
            (g_str_equal(item->service, name) && !g_str_equal(old_owner, new_owner)))
            remove_item(item);
    }
}

static void add_item(const char *service, const char *path, const char *sender)
{
    TrayItem *item = find_item(service, path);
    if (item) {
        if (!g_str_equal(item->sender, sender)) {
            item_unsubscribe(item);
            g_free(item->sender);
            item->sender = g_strdup(sender);
            item_subscribe(item);
        }
        item_refresh(item);
        return;
    }
    item = g_new0(TrayItem, 1);
    item->refs = 1;
    item->alive = TRUE;
    item->service = g_strdup(service);
    item->path = g_strdup(path);
    item->sender = g_strdup(sender);
    item->registered = g_str_equal(path, "/StatusNotifierItem") ? g_strdup(service) : g_strdup_printf("%s%s", service, path);
    g_ptr_array_add(items, item);
    item_subscribe(item);
    if (boxes)
        for (guint i = 0; i < boxes->len; i++)
            tray_button_new(boxes->pdata[i], item);
    sync_box_visibility();
    emit_watcher("StatusNotifierItemRegistered", g_variant_new("(s)", item->registered));
    item_refresh(item);
}

static gboolean valid_name(const char *s)
{
    return s && *s && strlen(s) <= 255 && (g_dbus_is_name(s) || g_dbus_is_unique_name(s));
}

static gboolean watcher_method(const char *method, const char *sender, GVariant *params, GDBusMethodInvocation *call)
{
    if (g_str_equal(method, "RegisterStatusNotifierHost")) {
        g_dbus_method_invocation_return_value(call, NULL);
        return TRUE;
    }
    if (!g_str_equal(method, "RegisterStatusNotifierItem")) {
        g_dbus_method_invocation_return_error_literal(call, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "Unknown method");
        return TRUE;
    }
    const char *arg = NULL;
    g_variant_get(params, "(&s)", &arg);
    if (!arg || !sender || !*sender) {
        g_dbus_method_invocation_return_error_literal(call, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "A service is needed");
        return TRUE;
    }
    char *service = NULL, *path = NULL;
    const char *slash = strchr(arg, '/');
    if (slash == arg) {
        service = g_strdup(sender);
        path = g_strdup(arg);
    } else if (slash) {
        service = g_strndup(arg, slash - arg);
        path = g_strdup(slash);
    } else {
        service = g_strdup(arg);
        path = g_strdup("/StatusNotifierItem");
    }
    if (!valid_name(service) || !valid_name(sender) || !path || strlen(path) > MAX_STRING || !g_variant_is_object_path(path)) {
        g_free(service);
        g_free(path);
        g_dbus_method_invocation_return_error_literal(call, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "Bad item address");
        return TRUE;
    }
    TrayItem *existing = find_item(service, path);
    if (!existing && items->len >= MAX_ITEMS) {
        g_free(service);
        g_free(path);
        g_dbus_method_invocation_return_error_literal(call, G_DBUS_ERROR, G_DBUS_ERROR_LIMITS_EXCEEDED, "Too many tray items");
        return TRUE;
    }
    add_item(service, path, sender);
    g_free(service);
    g_free(path);
    g_dbus_method_invocation_return_value(call, NULL);
    return TRUE;
}

static void watcher_call(GDBusConnection *connection, const char *sender, const char *path, const char *interface,
                         const char *method, GVariant *params, GDBusMethodInvocation *call, gpointer data)
{
    watcher_method(method, sender, params, call);
}

static GVariant *watcher_get(GDBusConnection *connection, const char *sender, const char *path, const char *interface,
                             const char *property, GError **error, gpointer data)
{
    if (g_str_equal(property, "RegisteredStatusNotifierItems")) {
        const char **list = g_new0(const char *, items->len + 1);
        for (guint i = 0; i < items->len; i++)
            list[i] = ((TrayItem *)items->pdata[i])->registered;
        GVariant *value = g_variant_new_strv((const char *const *)list, items->len);
        g_free(list);
        return value;
    }
    if (g_str_equal(property, "IsStatusNotifierHostRegistered"))
        return g_variant_new_boolean(TRUE);
    if (g_str_equal(property, "ProtocolVersion"))
        return g_variant_new_int32(0);
    g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "Unknown property %s", property);
    return NULL;
}

static void on_watcher_acquired(GDBusConnection *connection, const char *name, gpointer data)
{
    g_dbus_connection_emit_signal(connection, NULL, "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher",
                                  "StatusNotifierHostRegistered", NULL, NULL);
}

static void on_watcher_lost(GDBusConnection *connection, const char *name, gpointer data)
{
    remove_all_items();
}

static const char watcher_xml[] =
    "<node><interface name='org.kde.StatusNotifierWatcher'>"
    "<method name='RegisterStatusNotifierItem'><arg type='s' direction='in'/></method>"
    "<method name='RegisterStatusNotifierHost'><arg type='s' direction='in'/></method>"
    "<property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
    "<property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
    "<property name='ProtocolVersion' type='i' access='read'/>"
    "<signal name='StatusNotifierItemRegistered'><arg type='s'/></signal>"
    "<signal name='StatusNotifierItemUnregistered'><arg type='s'/></signal>"
    "<signal name='StatusNotifierHostRegistered'/>"
    "</interface></node>";

void tray_init(void)
{
    static gboolean started;
    if (started)
        return;
    started = TRUE;
    items = g_ptr_array_new();
    boxes = g_ptr_array_new();
    bus = shell_bus();
    if (!bus)
        return;
    g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(watcher_xml, NULL);
    static const GDBusInterfaceVTable vtable = { watcher_call, watcher_get, NULL };
    g_dbus_connection_register_object(bus, "/StatusNotifierWatcher", node->interfaces[0], &vtable, NULL, NULL, NULL);
    owner_sub = g_dbus_connection_signal_subscribe(bus, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
                                                   "/org/freedesktop/DBus", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                   on_name_owner_changed, NULL, NULL);
    (void)owner_sub;
    watcher_owner = g_bus_own_name_on_connection(bus, "org.kde.StatusNotifierWatcher", G_BUS_NAME_OWNER_FLAGS_NONE,
                                                 on_watcher_acquired, on_watcher_lost, NULL, NULL);
    (void)watcher_owner;
}
