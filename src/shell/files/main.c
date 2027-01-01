/* Andesite Files. */
#include "andesite.h"
#include "view.h"
#include "window.h"
#include <string.h>

/* org.freedesktop.FileManager1: "Show in folder" of browsers and other programs. */
static const char manager_xml[] =
  "<node><interface name='org.freedesktop.FileManager1'>"
  "<method name='ShowFolders'><arg type='as' name='uris' direction='in'/><arg type='s' name='startup_id' direction='in'/></method>"
  "<method name='ShowItems'><arg type='as' name='uris' direction='in'/><arg type='s' name='startup_id' direction='in'/></method>"
  "<method name='ShowItemProperties'><arg type='as' name='uris' direction='in'/><arg type='s' name='startup_id' direction='in'/></method>"
  "</interface></node>";

typedef struct { char *location, *select; gboolean not_local; } OpenLocation;

typedef struct _OpenRequest OpenRequest;

static const char pending_windows[] = "files-windows-to-open";

typedef struct {
  OpenRequest *request;
  GFile *file;
  char *path, *uri;
  gboolean show_item, is_dir;
} OpenItem;

struct _OpenRequest {
  GtkApplication *app;
  GPtrArray *items;       /* OpenItem */
  guint pending;
  GArray *locations;
  guint next_window;
};

static void open_item_free(OpenItem *item)
{
  g_clear_object(&item->file);
  g_free(item->path);
  g_free(item->uri);
  g_free(item);
}

static void open_request_free(OpenRequest *r)
{
  g_array_unref(r->locations);
  g_application_release(G_APPLICATION(r->app));
  g_object_unref(r->app);
  g_free(r);
}

/* Present one window, then let input, drawing and other open requests run.
 * Share one idle across requests: concurrent ShowItems calls must not make
 * one window each in the same main-context dispatch. */
static gboolean present_next(gpointer data)
{
  GtkApplication *app = data;
  GQueue *queue = g_object_get_data(G_OBJECT(app), pending_windows);
  OpenRequest *r = g_queue_peek_head(queue);
  OpenLocation *o = &g_array_index(r->locations, OpenLocation, r->next_window++);
  FilesWindow *w = files_window_new(app);
  files_window_open(w, o->location, o->select);
  if (o->not_local)
    andesite_toast(GTK_WIDGET(w), "Files can only show folders of this computer");
  gtk_window_present(GTK_WINDOW(w));
  g_free(o->location);
  g_free(o->select);
  if (r->next_window == r->locations->len)
    open_request_free(g_queue_pop_head(queue));
  if (!g_queue_is_empty(queue))
    return G_SOURCE_CONTINUE;
  g_object_set_data(G_OBJECT(app), pending_windows, NULL);
  return G_SOURCE_REMOVE;
}

static void finish_open(OpenRequest *r)
{
  GArray *open = g_array_new(FALSE, FALSE, sizeof(OpenLocation));
  for (guint i = 0; i < r->items->len; i++) {
    OpenItem *item = r->items->pdata[i];
    g_autofree char *dir = NULL;
    const char *location;
    const char *select = NULL;
    gboolean not_local = FALSE;
    if (!item->path) {
      gboolean trash = g_str_has_prefix(item->uri, "trash:");
      location = trash ? FILES_TRASH : g_get_home_dir();
      not_local = !trash;
    } else if (!item->show_item && item->is_dir) {
      location = item->path;
    } else {
      dir = g_path_get_dirname(item->path);
      location = dir;
      select = item->path;
    }
    /* One window per folder: showing several files or repeating a folder must not
     * build the same view and its monitor once for every URI. */
    gboolean merged = FALSE;
    for (guint j = 0; j < open->len; j++) {
      OpenLocation *o = &g_array_index(open, OpenLocation, j);
      if (strcmp(o->location, location))
        continue;
      if (!o->select && select)
        o->select = g_strdup(select);
      o->not_local |= not_local;
      merged = TRUE;
      break;
    }
    if (!merged) {
      OpenLocation o = { g_strdup(location), g_strdup(select), not_local };
      g_array_append_val(open, o);
    }
  }
  g_clear_pointer(&r->items, g_ptr_array_unref);
  r->locations = open;
  if (!open->len) {
    open_request_free(r);
    return;
  }
  GQueue *queue = g_object_get_data(G_OBJECT(r->app), pending_windows);
  if (!queue) {
    queue = g_queue_new();
    g_object_set_data_full(G_OBJECT(r->app), pending_windows, queue, (GDestroyNotify)g_queue_free);
    /* Input must run first; sharing GTK's redraw priority lets both pending
     * frames and explicit window requests run before background idle work. */
    g_idle_add_full(GDK_PRIORITY_REDRAW, present_next, g_object_ref(r->app), g_object_unref);
  }
  g_queue_push_tail(queue, r);
}

static void open_item_queried(GObject *source, GAsyncResult *res, gpointer data)
{
  OpenItem *item = data;
  g_autoptr(GFileInfo) info = g_file_query_info_finish(G_FILE(source), res, NULL);
  if (info)
    item->is_dir = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
  OpenRequest *r = item->request;
  if (--r->pending == 0)
    finish_open(r);
}

static void open_files(GtkApplication *app, GFile **files, int n, gboolean show_item)
{
  OpenRequest *r = g_new0(OpenRequest, 1);
  r->app = g_object_ref(app);
  r->items = g_ptr_array_new_with_free_func((GDestroyNotify)open_item_free);
  g_application_hold(G_APPLICATION(app));
  for (int i = 0; i < n; i++) {
    OpenItem *item = g_new0(OpenItem, 1);
    item->request = r;
    item->file = g_object_ref(files[i]);
    item->path = g_file_get_path(files[i]);
    item->uri = g_file_get_uri(files[i]);
    item->show_item = show_item;
    g_ptr_array_add(r->items, item);
    if (item->path && !show_item)
      r->pending++;
  }
  if (!r->pending) {
    finish_open(r);
    return;
  }
  for (guint i = 0; i < r->items->len; i++) {
    OpenItem *item = r->items->pdata[i];
    if (item->path && !show_item)
      g_file_query_info_async(item->file, G_FILE_ATTRIBUTE_STANDARD_TYPE, G_FILE_QUERY_INFO_NONE, G_PRIORITY_DEFAULT,
                              NULL, open_item_queried, item);
  }
}

static void on_open(GApplication *app, GFile **files, int n, const char *hint, gpointer data)
{
  open_files(GTK_APPLICATION(app), files, n, FALSE);
}

static void on_activate(GApplication *app, gpointer data)
{
  FilesWindow *w = files_window_new(GTK_APPLICATION(app));
  files_window_open(w, g_get_home_dir(), NULL);
  gtk_window_present(GTK_WINDOW(w));
}

static void on_manager_call(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method,
                            GVariant *params, GDBusMethodInvocation *inv, gpointer app)
{
  g_autofree const char **uris = NULL;
  g_variant_get(params, "(^a&s&s)", &uris, NULL);
  g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_object_unref);
  for (int i = 0; uris[i] && i < 10; i++)
    g_ptr_array_add(files, g_file_new_for_uri(uris[i]));
  open_files(GTK_APPLICATION(app), (GFile **)files->pdata, files->len, strcmp(method, "ShowFolders") != 0);
  g_dbus_method_invocation_return_value(inv, NULL);
}

static void on_startup(GApplication *app, gpointer data)
{
  static const struct { const char *action, *keys[3]; } accels[] = {
    { "win.back", { "<Alt>Left" } }, { "win.forward", { "<Alt>Right" } }, { "win.up", { "<Alt>Up" } }, { "win.home", { "<Alt>Home" } },
    { "win.reload", { "F5", "<Ctrl>r" } }, { "win.new-tab", { "<Ctrl>t" } }, { "win.close-tab", { "<Ctrl>w" } },
    { "win.new-window", { "<Ctrl>n" } }, { "win.location", { "<Ctrl>l" } }, { "win.search", { "<Ctrl>f" } },
    { "win.icons", { "<Ctrl>1" } }, { "win.details", { "<Ctrl>2" } }, { "win.hidden", { "<Ctrl>h" } },
    { "win.zoom-in", { "<Ctrl>plus", "<Ctrl>equal" } }, { "win.zoom-out", { "<Ctrl>minus" } }, { "win.bookmark", { "<Ctrl>d" } },
  };
  static const char css[] = ".files-grid { padding: 8px; } .files-grid > child { border-radius: 10px; padding: 3px; }"
                            ".files-cell { padding: 6px 2px; } .files-list { background: transparent; }";
  static const GDBusInterfaceVTable vtable = { on_manager_call, NULL, NULL, { 0 } };
  for (guint i = 0; i < G_N_ELEMENTS(accels); i++)
    gtk_application_set_accels_for_action(GTK_APPLICATION(app), accels[i].action, accels[i].keys);
  g_autoptr(GtkCssProvider) provider = gtk_css_provider_new();
  gtk_css_provider_load_from_string(provider, css);
  gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  GDBusConnection *c = g_application_get_dbus_connection(app);
  if (c) {
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(manager_xml, NULL);
    g_dbus_connection_register_object(c, "/org/freedesktop/FileManager1", info->interfaces[0], &vtable, app, NULL, NULL);
    g_bus_own_name_on_connection(c, "org.freedesktop.FileManager1", G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL, NULL);
    g_dbus_node_info_unref(info);
  }
}

int main(int argc, char **argv)
{
  andesite_early_init();
  g_autoptr(AdwApplication) app = andesite_application_new("org.andesite.Files", G_APPLICATION_HANDLES_OPEN);
  g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
  g_signal_connect(app, "open", G_CALLBACK(on_open), NULL);
  g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
  return g_application_run(G_APPLICATION(app), argc, argv);
}
