/* Icons of programs that go on without a window, such as Flameshot: StatusNotifierItem.
 *
 * Names, pictures and menus come from other programs. So each has a limit, no answer is waited for,
 * and what comes too late is thrown away. Without such a program nothing runs and nothing is shown.
 *
 * An item is the connection that has it and the path there. A program may register a name that
 * belongs to another of its connections (KDE's do), so the bus is asked whose it is. */
#include "shell.h"
#include <string.h>

#define ITEM "org.kde.StatusNotifierItem"
#define WATCHER "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define MENU "com.canonical.dbusmenu"

enum {
    MAX_ITEMS = 32, MAX_NAME = 128, MAX_ICON = 256, MAX_ANSWER = 4 << 20, /* bytes of one answer */
    MAX_ENTRIES = 200, MAX_DEPTH = 3,                                    /* of a menu, with those that are not shown */
    TIMEOUT = 1500, REST = 100,                                          /* ms: for an answer, and between two questions */
};

typedef struct {
    char *owner, *path, *name; /* `name` as it was registered */
    char *title, *icon, *menu;
    GdkTexture *picture;
    gboolean shown, attention, only_menu, asking;
    guint signals, properties, rest;
    GCancellable *cancel;      /* everything that it was asked */
    GCancellable *opening;     /* its menu */
} Item;

typedef struct { GtkWidget *box; int size; } Tray; /* one on each bar; the buttons are in the order of the items */

static GPtrArray *items, *trays;
static guint resolving;

static void item_free(gpointer data)
{
    Item *i = data;
    g_cancellable_cancel(i->cancel);
    g_object_unref(i->cancel);
    if (i->opening)
        g_cancellable_cancel(i->opening);
    g_clear_object(&i->opening);
    g_dbus_connection_signal_unsubscribe(shell_bus(), i->signals);
    g_dbus_connection_signal_unsubscribe(shell_bus(), i->properties);
    g_clear_handle_id(&i->rest, g_source_remove);
    g_clear_object(&i->picture);
    g_free(i->owner);
    g_free(i->path);
    g_free(i->name);
    g_free(i->title);
    g_free(i->icon);
    g_free(i->menu);
    g_free(i);
}

static void call(const Item *i, const char *path, const char *iface, const char *method, GVariant *params, GCancellable *cancel,
                 GAsyncReadyCallback done, gpointer data)
{
    g_dbus_connection_call(shell_bus(), i->owner, path, iface, method, params, NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, TIMEOUT, cancel, done, data);
}

/* The answer, if there is a use for it; *gone says that the item or the menu is not there any more. */
static GVariant *answer(GObject *source, GAsyncResult *result, const char *type, gboolean *gone, GError **error)
{
    g_autoptr(GError) e = NULL;
    g_autoptr(GVariant) v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &e);
    *gone = g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    if (e && error)
        *error = g_steal_pointer(&e);
    return v && g_variant_is_of_type(v, G_VARIANT_TYPE(type)) && g_variant_get_size(v) <= MAX_ANSWER ? g_steal_pointer(&v) : NULL;
}

/* One line of text, or NULL. */
static char *text_of(GVariant *dict, const char *key)
{
    g_autoptr(GVariant) v = g_variant_lookup_value(dict, key, G_VARIANT_TYPE_STRING);
    const char *s = v ? g_variant_get_string(v, NULL) : "";
    g_autofree char *text = g_utf8_substring(s, 0, MIN(g_utf8_strlen(s, 4 * MAX_NAME), MAX_NAME));
    for (char *c = text; *c; c++)
        if ((guchar)*c < ' ' || *c == 0x7f)
            *c = ' ';
    g_strstrip(text);
    return *text ? g_steal_pointer(&text) : NULL;
}

/* The smallest picture that is large enough, or the largest. Their bytes are alpha, red, green, blue. */
static GdkTexture *picture_of(GVariant *dict, int wanted)
{
    g_autoptr(GVariant) list = g_variant_lookup_value(dict, "IconPixmap", G_VARIANT_TYPE("a(iiay)"));
    g_autoptr(GVariant) best = NULL;
    int size = 0;
    for (gsize n = 0; list && n < MIN(g_variant_n_children(list), 32); n++) {
        g_autoptr(GVariant) entry = g_variant_get_child_value(list, n);
        g_autoptr(GVariant) bytes = g_variant_get_child_value(entry, 2);
        int w, h;
        g_variant_get(entry, "(iiay)", &w, &h, NULL);
        if (w < 1 || h < 1 || w > MAX_ICON || h > MAX_ICON || g_variant_get_size(bytes) != (gsize)w * h * 4)
            continue;
        if (!best || (size < wanted ? w > size : w >= wanted && w < size)) {
            g_clear_pointer(&best, g_variant_unref);
            best = g_steal_pointer(&entry);
            size = w;
        }
    }
    if (!best)
        return NULL;
    int w, h;
    g_autoptr(GVariant) bytes = g_variant_get_child_value(best, 2);
    g_variant_get(best, "(iiay)", &w, &h, NULL);
    g_autoptr(GBytes) data = g_bytes_new(g_variant_get_data(bytes), g_variant_get_size(bytes));
    return gdk_memory_texture_new(w, h, GDK_MEMORY_A8R8G8B8, data, (gsize)w * 4);
}

/* --- buttons --- */

static GtkWidget *button_of(Tray *t, guint at)
{
    GtkWidget *b = gtk_widget_get_first_child(t->box);
    while (b && at--)
        b = gtk_widget_get_next_sibling(b);
    return b;
}

static Item *item_of(GtkWidget *button)
{
    guint at = 0;
    while ((button = gtk_widget_get_prev_sibling(button)))
        at++;
    return at < items->len ? items->pdata[at] : NULL;
}

static void show_item(Item *i)
{
    guint at = 0;
    gboolean any = FALSE;
    GtkIconTheme *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
    gboolean named = i->icon && *i->icon != '/' && gtk_icon_theme_has_icon(theme, i->icon);
    const char *title = i->title ? i->title : "Program without a window";
    g_ptr_array_find(items, i, &at);
    for (guint n = 0; n < items->len; n++)
        any |= ((Item *)items->pdata[n])->shown;
    for (guint n = 0; n < trays->len; n++) {
        Tray *t = trays->pdata[n];
        GtkWidget *b = button_of(t, at);
        GtkImage *image = GTK_IMAGE(gtk_button_get_child(GTK_BUTTON(b)));
        if (i->picture && !named)
            gtk_image_set_from_paintable(image, GDK_PAINTABLE(i->picture));
        else
            gtk_image_set_from_icon_name(image, named ? i->icon : "application-x-executable");
        gtk_widget_set_tooltip_text(b, title);
        andesite_label(b, title);
        (i->attention ? gtk_widget_add_css_class : gtk_widget_remove_css_class)(b, "attention");
        gtk_widget_set_visible(b, i->shown);
        gtk_widget_set_visible(t->box, any);
    }
}

/* --- menus --- */

/* A press on a button that waits for an answer. `item` is there as long as the call is not cancelled, and
 * `menu` is the one of that moment: numbers from one menu mean nothing in another. */
typedef struct { GWeakRef button; Item *item; char *menu; } Opening;

static Opening *opening_new(Item *i, GtkWidget *button)
{
    Opening *o = g_new0(Opening, 1);
    g_weak_ref_init(&o->button, button);
    o->item = i;
    o->menu = g_strdup(i->menu);
    return o;
}

static void opening_free(Opening *o)
{
    g_weak_ref_clear(&o->button);
    g_free(o->menu);
    g_free(o);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Opening, opening_free)

static GMenuModel *menu_of(GVariant *node, int depth, guint *left)
{
    GMenu *menu = g_menu_new(), *section = g_menu_new();
    g_autoptr(GVariant) children = g_variant_get_child_value(node, 2);
    for (gsize n = 0; n < g_variant_n_children(children) && *left; n++) {
        --*left;
        g_autoptr(GVariant) boxed = g_variant_get_child_value(children, n), child = g_variant_get_variant(boxed);
        if (!g_variant_is_of_type(child, G_VARIANT_TYPE("(ia{sv}av)")))
            continue;
        g_autoptr(GVariant) props = g_variant_get_child_value(child, 1);
        g_autofree char *label = text_of(props, "label"), *type = text_of(props, "type"), *below = text_of(props, "children-display");
        gboolean visible = TRUE, enabled = TRUE;
        int id, on = 0;
        g_variant_get_child(child, 0, "i", &id);
        g_variant_lookup(props, "visible", "b", &visible);
        g_variant_lookup(props, "enabled", "b", &enabled);
        g_variant_lookup(props, "toggle-state", "i", &on);
        if (!visible)
            continue;
        if (!g_strcmp0(type, "separator")) {
            g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
            g_object_unref(section);
            section = g_menu_new();
        } else if (label) {
            g_autofree char *marked = on == 1 ? g_strconcat("✓ ", label, NULL) : NULL;
            g_autoptr(GMenuItem) entry = g_menu_item_new(marked ? marked : label, NULL);
            if (!g_strcmp0(below, "submenu") && depth < MAX_DEPTH) {
                g_autoptr(GMenuModel) sub = menu_of(child, depth + 1, left);
                g_menu_item_set_submenu(entry, sub);
            } else {
                g_menu_item_set_action_and_target(entry, enabled ? "tray.press" : "tray.none", "i", id);
            }
            g_menu_append_item(section, entry);
        }
    }
    g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
    g_object_unref(section);
    return G_MENU_MODEL(menu);
}

/* The menu may stay open longer than the item, so it has what it needs itself. */
static void on_press(GSimpleAction *action, GVariant *id, gpointer data)
{
    const char *owner = g_object_get_data(G_OBJECT(action), "owner"), *menu = g_object_get_data(G_OBJECT(action), "menu");
    g_dbus_connection_call(shell_bus(), owner, menu, MENU, "Event", g_variant_new("(isvu)", g_variant_get_int32(id), "clicked", g_variant_new_int32(0), 0),
                           NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, TIMEOUT, NULL, NULL, NULL);
}

static void on_layout(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(Opening) o = data;
    gboolean gone;
    g_autoptr(GVariant) v = answer(source, result, "(u(ia{sv}av))", &gone, NULL);
    g_autoptr(GtkWidget) button = g_weak_ref_get(&o->button);
    if (gone || !v || !button)
        return;
    g_autoptr(GVariant) root = g_variant_get_child_value(v, 1);
    guint left = MAX_ENTRIES;
    g_autoptr(GMenuModel) menu = menu_of(root, 1, &left);
    g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new();
    g_autoptr(GSimpleAction) press = g_simple_action_new("press", G_VARIANT_TYPE_INT32);
    g_object_set_data_full(G_OBJECT(press), "owner", g_strdup(o->item->owner), g_free);
    g_object_set_data_full(G_OBJECT(press), "menu", g_strdup(o->menu), g_free);
    g_signal_connect(press, "activate", G_CALLBACK(on_press), NULL);
    g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(press));
    menu_popup(button, menu, "tray", G_ACTION_GROUP(group), 0, 0);
}

static void on_about(GObject *source, GAsyncResult *result, gpointer data)
{
    static const char *const wanted[] = { "label", "enabled", "visible", "type", "children-display", "toggle-state", NULL };
    g_autoptr(Opening) o = data;
    gboolean gone;
    g_autoptr(GVariant) v = answer(source, result, "(b)", &gone, NULL); /* some programs fill their menu now, and others do not know this */
    if (gone)
        return;
    Opening *next = g_steal_pointer(&o);
    call(next->item, next->menu, MENU, "GetLayout", g_variant_new("(ii^as)", 0, MAX_DEPTH, wanted), next->item->opening, on_layout, next);
}

static void open_menu_of(Item *i, GtkWidget *button)
{
    if (!i->menu) {
        call(i, i->path, ITEM, "ContextMenu", g_variant_new("(ii)", 0, 0), i->cancel, NULL, NULL);
        return;
    }
    if (i->opening)
        g_cancellable_cancel(i->opening);
    g_clear_object(&i->opening);
    i->opening = g_cancellable_new();
    Opening *o = opening_new(i, button);
    call(i, i->menu, MENU, "AboutToShow", g_variant_new("(i)", 0), i->opening, on_about, o);
}

/* Programs that have only a menu say so, or do not know the question. */
static void on_activated(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(Opening) o = data;
    g_autoptr(GtkWidget) button = g_weak_ref_get(&o->button);
    g_autoptr(GError) error = NULL;
    gboolean gone;
    g_autoptr(GVariant) v = answer(source, result, "()", &gone, &error);
    if (!gone && button && o->item->menu && (g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD) || g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NOT_SUPPORTED)))
        open_menu_of(o->item, button);
}

static void on_clicked(GtkButton *button, gpointer data)
{
    Item *i = item_of(GTK_WIDGET(button));
    if (!i)
        return;
    if (i->only_menu) {
        open_menu_of(i, GTK_WIDGET(button));
        return;
    }
    call(i, i->path, ITEM, "Activate", g_variant_new("(ii)", 0, 0), i->cancel, on_activated, opening_new(i, GTK_WIDGET(button)));
}

static void on_other_button(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
    GtkWidget *button = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    Item *i = item_of(button);
    guint which = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g));
    if (i && which == GDK_BUTTON_SECONDARY)
        open_menu_of(i, button);
    else if (i && which == GDK_BUTTON_MIDDLE)
        call(i, i->path, ITEM, "SecondaryActivate", g_variant_new("(ii)", 0, 0), i->cancel, NULL, NULL);
}

static void button_new(Tray *t)
{
    GtkWidget *b = gtk_button_new(), *image = gtk_image_new();
    GtkGesture *g = gtk_gesture_click_new();
    gtk_image_set_pixel_size(GTK_IMAGE(image), t->size);
    gtk_button_set_child(GTK_BUTTON(b), image);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_add_css_class(b, "tray");
    gtk_widget_set_visible(b, FALSE);
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(g), 0);
    g_signal_connect(g, "pressed", G_CALLBACK(on_other_button), NULL);
    g_signal_connect(b, "clicked", G_CALLBACK(on_clicked), NULL);
    gtk_widget_add_controller(b, GTK_EVENT_CONTROLLER(g));
    gtk_box_append(GTK_BOX(t->box), b);
}

static void on_tray_gone(gpointer data, GObject *box) { g_ptr_array_remove(trays, data); }

GtkWidget *tray_new(int size)
{
    Tray *t = g_new0(Tray, 1);
    t->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    t->size = size;
    gtk_widget_set_visible(t->box, FALSE);
    if (!trays)
        trays = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(trays, t);
    g_object_weak_ref(G_OBJECT(t->box), on_tray_gone, t);
    for (guint n = 0; items && n < items->len; n++)
        button_new(t);
    for (guint n = 0; items && n < items->len; n++)
        show_item(items->pdata[n]);
    return t->box;
}

/* --- items --- */

static void watcher_signal(const char *name, const char *item)
{
    g_dbus_connection_emit_signal(shell_bus(), NULL, WATCHER_PATH, WATCHER, name, g_variant_new("(s)", item), NULL);
}

static void item_remove(Item *i)
{
    guint at;
    if (!g_ptr_array_find(items, i, &at))
        return;
    i->shown = FALSE;
    show_item(i);
    for (guint n = 0; n < trays->len; n++) {
        Tray *t = trays->pdata[n];
        gtk_box_remove(GTK_BOX(t->box), button_of(t, at));
    }
    watcher_signal("StatusNotifierItemUnregistered", i->name);
    g_ptr_array_remove_index(items, at);
}

static void item_ask(Item *i);

static void on_properties(GObject *source, GAsyncResult *result, gpointer data)
{
    gboolean gone;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) v = answer(source, result, "(a{sv})", &gone, &error);
    if (gone)
        return;
    Item *i = data;
    i->asking = FALSE;
    if (g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER) || g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN)) {
        item_remove(i);
        return;
    }
    if (!v)
        return;
    g_autoptr(GVariant) p = g_variant_get_child_value(v, 0);
    g_autoptr(GVariant) menu = g_variant_lookup_value(p, "Menu", G_VARIANT_TYPE_OBJECT_PATH);
    g_autofree char *status = text_of(p, "Status");
    g_free(i->title);
    g_free(i->icon);
    g_free(i->menu);
    i->title = text_of(p, "Title");
    if (!i->title)
        i->title = text_of(p, "Id");
    i->icon = text_of(p, "IconName");
    /* "/NO_DBUSMENU" is how KDE's programs say that they have none */
    i->menu = menu && !g_str_equal(g_variant_get_string(menu, NULL), "/NO_DBUSMENU") ? g_variant_dup_string(menu, NULL) : NULL;
    i->only_menu = FALSE;
    g_variant_lookup(p, "ItemIsMenu", "b", &i->only_menu);
    g_clear_object(&i->picture);
    i->picture = picture_of(p, 32);
    i->shown = g_strcmp0(status, "Passive") != 0;
    i->attention = !g_strcmp0(status, "NeedsAttention");
    show_item(i);
}

static gboolean on_rested(gpointer data)
{
    Item *i = data;
    i->rest = 0;
    item_ask(i);
    return G_SOURCE_REMOVE;
}

/* Programs may change their icon all the time: one question after the other, with a rest between them. */
static void item_ask(Item *i)
{
    if (i->asking) {
        if (!i->rest)
            i->rest = g_timeout_add(REST, on_rested, i);
        return;
    }
    i->asking = TRUE;
    call(i, i->path, "org.freedesktop.DBus.Properties", "GetAll", g_variant_new("(s)", ITEM), i->cancel, on_properties, i);
}

static void on_item_signal(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal, GVariant *params, gpointer data)
{
    Item *i = data;
    if (!i->rest)
        i->rest = g_timeout_add(REST, on_rested, i);
}

static void item_add(const char *owner, const char *path, const char *name)
{
    for (guint n = 0; n < items->len; n++) {
        Item *i = items->pdata[n];
        if (g_str_equal(i->owner, owner) && g_str_equal(i->path, path)) {
            item_ask(i);
            return;
        }
    }
    if (items->len >= MAX_ITEMS)
        return;
    Item *i = g_new0(Item, 1);
    i->owner = g_strdup(owner);
    i->path = g_strdup(path);
    i->name = g_strdup(name);
    i->cancel = g_cancellable_new();
    i->signals = g_dbus_connection_signal_subscribe(shell_bus(), owner, ITEM, NULL, path, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_item_signal, i, NULL);
    i->properties = g_dbus_connection_signal_subscribe(shell_bus(), owner, "org.freedesktop.DBus.Properties", "PropertiesChanged", path, ITEM,
                                                       G_DBUS_SIGNAL_FLAGS_NONE, on_item_signal, i, NULL);
    g_ptr_array_add(items, i);
    for (guint n = 0; n < trays->len; n++)
        button_new(trays->pdata[n]);
    watcher_signal("StatusNotifierItemRegistered", name);
    item_ask(i);
}

static void on_owner_changed(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal, GVariant *params, gpointer data)
{
    const char *name, *owner;
    g_variant_get(params, "(&s&s&s)", &name, NULL, &owner);
    for (guint n = *name == ':' && !*owner ? items->len : 0; n; n--)
        if (g_str_equal(((Item *)items->pdata[n - 1])->owner, name))
            item_remove(items->pdata[n - 1]);
}

/* --- where programs register --- */

static void on_resolved(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autofree char *name = data;
    gboolean gone;
    g_autoptr(GVariant) v = answer(source, result, "(s)", &gone, NULL);
    const char *owner;
    resolving--;
    if (!v)
        return;
    g_variant_get(v, "(&s)", &owner);
    item_add(owner, "/StatusNotifierItem", name);
}

static void on_register(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method, GVariant *params,
                        GDBusMethodInvocation *inv, gpointer data)
{
    const char *what;
    g_variant_get(params, "(&s)", &what);
    if (g_str_equal(method, "RegisterStatusNotifierItem")) {
        if (strlen(what) > 255 || !(g_variant_is_object_path(what) || g_dbus_is_name(what)) || items->len + resolving >= MAX_ITEMS) {
            g_dbus_method_invocation_return_dbus_error(inv, "org.freedesktop.DBus.Error.InvalidArgs", "Not an item, or too many");
            return;
        }
        if (*what == '/') {
            g_autofree char *name = g_strconcat(sender, what, NULL);
            item_add(sender, what, name);
        } else if (*what == ':') {
            item_add(what, "/StatusNotifierItem", what);
        } else {
            resolving++;
            g_dbus_connection_call(c, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner", g_variant_new("(s)", what),
                                   NULL, G_DBUS_CALL_FLAGS_NONE, TIMEOUT, NULL, on_resolved, g_strdup(what));
        }
    }
    g_dbus_method_invocation_return_value(inv, NULL);
}

static GVariant *on_get(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *prop, GError **error, gpointer data)
{
    if (g_str_equal(prop, "IsStatusNotifierHostRegistered"))
        return g_variant_new_boolean(TRUE);
    if (g_str_equal(prop, "ProtocolVersion"))
        return g_variant_new_int32(0);
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("as"));
    for (guint n = 0; n < items->len; n++)
        g_variant_builder_add(&b, "s", ((Item *)items->pdata[n])->name);
    return g_variant_builder_end(&b);
}

static const char xml[] =
    "<node><interface name='" WATCHER "'>"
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
    static const GDBusInterfaceVTable vtable = { on_register, on_get, NULL, { 0 } };
    GDBusConnection *bus = shell_bus();
    items = g_ptr_array_new_with_free_func(item_free);
    if (!trays)
        trays = g_ptr_array_new_with_free_func(g_free);
    if (!bus)
        return;
    g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(xml, NULL);
    g_dbus_connection_register_object(bus, WATCHER_PATH, node->interfaces[0], &vtable, NULL, NULL, NULL);
    g_dbus_connection_signal_subscribe(bus, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged", "/org/freedesktop/DBus", NULL,
                                       G_DBUS_SIGNAL_FLAGS_NONE, on_owner_changed, NULL, NULL);
    g_bus_own_name_on_connection(bus, WATCHER, G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL, NULL);
}
