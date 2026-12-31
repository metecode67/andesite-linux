/* Layer-shell windows, and the cards that open from the taskbar. */
#include "shell.h"

/* --- Watcher lists -------------------------------------------------------- */

typedef struct { Watchers *list; gpointer lifetime; AndesiteFunc fn; gpointer data; } Watcher;

static void watcher_gone(gpointer data, GObject *where)
{
    Watcher *w = data;
    w->list->items = g_slist_remove(w->list->items, w);
    g_free(w);
}

void watchers_add(Watchers *list, gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    Watcher *w = g_new0(Watcher, 1);
    *w = (Watcher){ list, lifetime, fn, data };
    list->items = g_slist_append(list->items, w);
    if (lifetime)
        g_object_weak_ref(G_OBJECT(lifetime), watcher_gone, w);
    fn(data);
}

static gboolean watchers_run(gpointer data)
{
    Watchers *list = data;
    list->idle = 0;
    /* A callback may destroy the owner of any watcher, so look each one up again. */
    g_autoptr(GSList) copy = g_slist_copy(list->items);
    for (GSList *l = copy; l; l = l->next)
        if (g_slist_find(list->items, l->data)) {
            Watcher *w = l->data;
            w->fn(w->data);
        }
    return G_SOURCE_REMOVE;
}

void watchers_notify(Watchers *list)
{
    if (!list->idle)
        list->idle = g_idle_add(watchers_run, list);
}

/* --- Monitors ------------------------------------------------------------- */

static GSList *monitor_funcs;

static void on_monitors(GListModel *monitors, guint at, guint removed, guint added, gpointer data)
{
    for (guint i = at; i < at + added; i++) {
        g_autoptr(GdkMonitor) m = g_list_model_get_item(monitors, i);
        for (GSList *l = monitor_funcs; l; l = l->next)
            ((MonitorFunc)l->data)(m);
    }
}

void monitors_each(MonitorFunc fn)
{
    GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
    if (!monitor_funcs)
        g_signal_connect(monitors, "items-changed", G_CALLBACK(on_monitors), NULL);
    monitor_funcs = g_slist_append(monitor_funcs, fn);
    for (guint i = 0; i < g_list_model_get_n_items(monitors); i++) {
        g_autoptr(GdkMonitor) m = g_list_model_get_item(monitors, i);
        fn(m);
    }
}

static void on_monitor_gone(GdkMonitor *monitor, GtkWindow *window) { gtk_window_destroy(window); }

GtkWindow *layer_window_new(const char *name, const char *title, GtkLayerShellLayer layer, GdkMonitor *monitor)
{
    /* The title is on no screen, but screen readers say it. */
    GtkWindow *w = GTK_WINDOW(g_object_new(GTK_TYPE_WINDOW, "application", shell_app(), "decorated", FALSE, "title", title, NULL));
    g_autofree char *namespace = g_strconcat("andesite-", name, NULL);
    gtk_layer_init_for_window(w);
    gtk_layer_set_namespace(w, namespace);
    gtk_layer_set_layer(w, layer);
    gtk_widget_add_css_class(GTK_WIDGET(w), "shell-surface");
    gtk_widget_add_css_class(GTK_WIDGET(w), name);
    if (monitor) {
        gtk_layer_set_monitor(w, monitor);
        g_signal_connect_object(monitor, "invalidate", G_CALLBACK(on_monitor_gone), w, 0);
    }
    return w;
}

/* --- Menus ---------------------------------------------------------------- */

static gboolean unparent(gpointer w)
{
    gtk_widget_unparent(w);
    return G_SOURCE_REMOVE;
}

static GtkWidget *open_menu;

static void on_menu_closed(GtkPopover *p, gpointer data)
{
    if (open_menu == GTK_WIDGET(p))
        open_menu = NULL;
    g_idle_add(unparent, p);
}

/* GTK names the entries of its menus after a label that screen readers do not see, so they have no name. */
static void name_entries(GtkWidget *w)
{
    if (g_str_equal(G_OBJECT_TYPE_NAME(w), "GtkModelButton")) {
        g_autofree char *text = NULL;
        g_object_get(w, "text", &text, NULL);
        if (text && *text) {
            gtk_accessible_reset_relation(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_RELATION_LABELLED_BY);
            andesite_label(w, text);
        }
    }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c))
        name_entries(c);
}

/* At a point of the widget, or with x < 0 below its left edge. */
GtkWidget *menu_popup(GtkWidget *widget, GMenuModel *menu, const char *prefix, GActionGroup *actions, double x, double y)
{
    GtkWidget *popover = gtk_popover_menu_new_from_model(menu);
    gtk_widget_insert_action_group(popover, prefix, actions);
    gtk_widget_set_parent(popover, widget);
    gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
    if (x < 0) {
        gtk_widget_set_halign(popover, GTK_ALIGN_START);
        gtk_popover_set_position(GTK_POPOVER(popover), GTK_POS_BOTTOM);
    } else {
        gtk_popover_set_pointing_to(GTK_POPOVER(popover), &(GdkRectangle){ (int)x, (int)y, 1, 1 });
    }
    g_signal_connect(popover, "closed", G_CALLBACK(on_menu_closed), NULL);
    if (open_menu)
        gtk_popover_popdown(GTK_POPOVER(open_menu));
    open_menu = popover;
    gtk_popover_popup(GTK_POPOVER(popover));
    name_entries(popover);
    return popover;
}

/* --- Panels --------------------------------------------------------------- */

struct Panel {
    GtkWindow *window;
    GtkWidget *card, *content;
    AndesiteFunc opened, closed;
    char *name, *title;
    GtkAlign halign, valign;
    gboolean open;
    guint hide_id;
};

static GSList *panels;
static Watchers panel_watchers;

static void on_outside(GtkGestureClick *g, int n, double x, double y, Panel *p)
{
    GtkWidget *root = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    GtkWidget *hit = gtk_widget_pick(root, x, y, GTK_PICK_DEFAULT);
    /* A card as large as the screen closes on a click beside its buttons. */
    if (gtk_widget_get_halign(p->card) == GTK_ALIGN_FILL)
        while (hit && hit != p->card && !GTK_IS_BUTTON(hit) && !GTK_IS_EDITABLE(hit) && !GTK_IS_RANGE(hit))
            hit = gtk_widget_get_parent(hit) == p->card ? NULL : gtk_widget_get_parent(hit);
    if (!hit || !(hit == p->card || gtk_widget_is_ancestor(hit, p->card)))
        panel_close(p);
}

static gboolean on_key(GtkEventControllerKey *c, guint key, guint code, GdkModifierType mods, Panel *p)
{
    if (key != GDK_KEY_Escape)
        return FALSE;
    panel_close(p);
    return TRUE;
}

Panel *panel_new(const char *name, const char *title, GtkWidget *content, GtkAlign halign, GtkAlign valign, AndesiteFunc opened, AndesiteFunc closed)
{
    Panel *p = g_new0(Panel, 1);
    p->name = g_strdup(name);
    p->title = g_strdup(title);
    p->opened = opened;
    p->closed = closed;
    p->halign = halign;
    p->valign = valign;
    p->content = g_object_ref_sink(content);
    panels = g_slist_prepend(panels, p);
    return p;
}

/* Its monitor was unplugged while the card was open: without this it would count as open for ever,
 * and the next click on its button would close what nobody sees. */
static void on_window_destroy(GtkWidget *window, Panel *p)
{
    if (!p->open)
        return;
    p->open = FALSE;
    if (p->closed)
        p->closed(p);
    watchers_notify(&panel_watchers);
}

/* The window covers the free part of the screen, so that a click anywhere closes the card. */
static void panel_build(Panel *p, GdkMonitor *monitor)
{
    p->window = layer_window_new(p->name, p->title, GTK_LAYER_SHELL_LAYER_TOP, monitor);
    g_object_add_weak_pointer(G_OBJECT(p->window), (gpointer *)&p->window);
    g_signal_connect(p->window, "destroy", G_CALLBACK(on_window_destroy), p);
    gtk_widget_add_css_class(GTK_WIDGET(p->window), "panel");
    for (int e = 0; e < GTK_LAYER_SHELL_EDGE_ENTRY_NUMBER; e++)
        gtk_layer_set_anchor(p->window, e, TRUE);
    gtk_layer_set_keyboard_mode(p->window, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);

    p->card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(p->card, "shell-card");
    gtk_widget_set_halign(p->card, p->halign);
    /* Quick settings and the calendar hang from the menu bar when there is one. */
    gboolean top = p->valign == GTK_ALIGN_END && andesite_is_dock_style();
    gtk_widget_set_valign(p->card, top ? GTK_ALIGN_START : p->valign);
    if (top)
        gtk_widget_add_css_class(p->card, "from-top");
    gtk_widget_set_overflow(p->card, GTK_OVERFLOW_HIDDEN);
    gtk_box_append(GTK_BOX(p->card), p->content);
    gtk_window_set_child(p->window, p->card);

    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
    g_signal_connect(click, "pressed", G_CALLBACK(on_outside), p);
    gtk_widget_add_controller(GTK_WIDGET(p->window), GTK_EVENT_CONTROLLER(click));
    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_key), p);
    gtk_widget_add_controller(GTK_WIDGET(p->window), key);
}

static gboolean show_card(gpointer data)
{
    Panel *p = data;
    if (p->window && p->open)
        gtk_widget_add_css_class(p->card, "open");
    return G_SOURCE_REMOVE;
}

void panel_open(Panel *p, GdkMonitor *monitor)
{
    if (p->open)
        return;
    panels_close_all();
    if (open_menu)
        gtk_popover_popdown(GTK_POPOVER(open_menu));
    g_clear_handle_id(&p->hide_id, g_source_remove);
    if (p->window) {
        gtk_box_remove(GTK_BOX(p->card), p->content);
        gtk_window_destroy(p->window);
        p->window = NULL;
    }
    panel_build(p, monitor);
    p->open = TRUE;
    if (p->opened)
        p->opened(p);
    gtk_window_present(p->window);
    g_timeout_add(16, show_card, p);
    watchers_notify(&panel_watchers);
}

static gboolean hide_window(gpointer data)
{
    Panel *p = data;
    p->hide_id = 0;
    if (p->window)
        gtk_widget_set_visible(GTK_WIDGET(p->window), FALSE);
    if (p->closed)
        p->closed(p);
    return G_SOURCE_REMOVE;
}

void panel_close(Panel *p)
{
    if (!p->open)
        return;
    p->open = FALSE;
    if (p->window) {
        gtk_widget_remove_css_class(p->card, "open");
        /* Give the keyboard back at once; only the picture fades. */
        gtk_layer_set_keyboard_mode(p->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    }
    gboolean fade = g_settings_get_boolean(andesite_settings(), "animations");
    p->hide_id = g_timeout_add(fade ? 130 : 0, hide_window, p);
    watchers_notify(&panel_watchers);
}

void panel_toggle(Panel *p, GdkMonitor *monitor) { p->open ? panel_close(p) : panel_open(p, monitor); }
gboolean panel_is_open(Panel *p) { return p->open; }
GtkWindow *panel_window(Panel *p) { return p->window; }
void panels_watch(gpointer lifetime, AndesiteFunc fn, gpointer data) { watchers_add(&panel_watchers, lifetime, fn, data); }

void panels_close_all(void)
{
    for (GSList *l = panels; l; l = l->next)
        panel_close(l->data);
}
