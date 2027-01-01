/* Andesite Files. */
#include "andesite.h"
#include "properties.h"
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

typedef struct { char *location, *select; gboolean not_local; GPtrArray *properties; } OpenLocation;

static void add_property(OpenLocation *o, const char *path)
{
  if (!path)
    return;
  if (!o->properties)
    o->properties = g_ptr_array_new_with_free_func(g_free);
  for (guint i = 0; i < o->properties->len; i++)
    if (!strcmp(o->properties->pdata[i], path))
      return;
  g_ptr_array_add(o->properties, g_strdup(path));
}

static void add_file(GArray *open, GFile *f, gboolean show_item, gboolean show_properties)
{
  g_autofree char *path = g_file_get_path(f), *uri = g_file_get_uri(f);
  const char *location;
  g_autofree char *dir = NULL;
  const char *select = NULL;
  gboolean not_local = FALSE;
  if (!path) {
    gboolean trash = g_str_has_prefix(uri, "trash:");
    location = trash ? FILES_TRASH : g_get_home_dir();
    not_local = !trash;
  } else if (!show_item && g_file_test(path, G_FILE_TEST_IS_DIR)) {
    location = path;
  } else {
    dir = g_path_get_dirname(path);
    location = dir;
    select = path;
  }
  /* One window per folder: showing several files or repeating a folder must not
   * build the same view and its monitor once for every URI. */
  for (guint i = 0; i < open->len; i++) {
    OpenLocation *o = &g_array_index(open, OpenLocation, i);
    if (strcmp(o->location, location))
      continue;
    if (!o->select && select)
      o->select = g_strdup(select);
    o->not_local |= not_local;
    if (show_properties && path)
      add_property(o, path);
    return;
  }
  OpenLocation o = { g_strdup(location), g_strdup(select), not_local, NULL };
  if (show_properties && path)
    add_property(&o, path);
  g_array_append_val(open, o);
}

static void show_opens(GtkApplication *app, GArray *open)
{
  for (guint i = 0; i < open->len; i++) {
    OpenLocation *o = &g_array_index(open, OpenLocation, i);
    FilesWindow *w = files_window_new(app);
    files_window_open(w, o->location, o->select);
    if (o->not_local)
      andesite_toast(GTK_WIDGET(w), "Files can only show folders of this computer");
    gtk_window_present(GTK_WINDOW(w));
    if (o->properties && o->properties->len) {
      g_autofree const char **paths = g_new0(const char *, o->properties->len + 1);
      for (guint j = 0; j < o->properties->len; j++)
        paths[j] = o->properties->pdata[j];
      files_properties(GTK_WIDGET(w), paths);
    }
    if (o->properties)
      g_ptr_array_unref(o->properties);
    g_free(o->location);
    g_free(o->select);
  }
  g_array_free(open, TRUE);
}

static void open_files(GtkApplication *app, GFile **files, int n, gboolean show_item, gboolean show_properties)
{
  GArray *open = g_array_new(FALSE, FALSE, sizeof(OpenLocation));
  for (int i = 0; i < n; i++)
    add_file(open, files[i], show_item, show_properties);
  show_opens(app, open);
}

static void on_open(GApplication *app, GFile **files, int n, const char *hint, gpointer data)
{
  open_files(GTK_APPLICATION(app), files, n, FALSE, FALSE);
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
  gboolean folders = !strcmp(method, "ShowFolders");
  gboolean properties = !strcmp(method, "ShowItemProperties");
  GArray *open = g_array_new(FALSE, FALSE, sizeof(OpenLocation));
  for (int i = 0; uris[i] && i < 10; i++) {
    g_autoptr(GFile) f = g_file_new_for_uri(uris[i]);
    add_file(open, f, !folders, properties);
  }
  show_opens(app, open);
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
