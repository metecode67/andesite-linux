/* Andesite System Monitor. */
#include "andesite.h"
#include "procs.h"
#include <errno.h>
#include <math.h>
#include <pwd.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#define HISTORY 60   /* recent samples, not elapsed seconds */
static const char history_note[] = "Recent samples; time while this window is hidden or suspended is omitted.";

/* --- One row of the list ------------------------------------------------- */

#define TYPE_ITEM (item_get_type())
G_DECLARE_FINAL_TYPE(Item, item, MONITOR, ITEM, GObject)
struct _Item {
  GObject parent_instance;
  int pid;
  guint64 start, ticks;
  char *name, *command, *user, *title;   /* title: name of the app, if it is one */
  GIcon *icon;
  gboolean kernel, own;
  char state;
  double cpu;
  guint64 memory;
  guint seen;
};
G_DEFINE_FINAL_TYPE(Item, item, G_TYPE_OBJECT)
static guint item_changed, item_info_changed;
static void item_finalize(GObject *o)
{
  Item *i = MONITOR_ITEM(o);
  g_free(i->name);
  g_free(i->command);
  g_free(i->user);
  g_free(i->title);
  g_clear_object(&i->icon);
  G_OBJECT_CLASS(item_parent_class)->finalize(o);
}
static void item_class_init(ItemClass *c)
{
  G_OBJECT_CLASS(c)->finalize = item_finalize;
  item_changed = g_signal_new("changed", TYPE_ITEM, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  /* The name, icon and tooltip change independently of CPU or memory. */
  item_info_changed = g_signal_new("info-changed", TYPE_ITEM, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}
static void item_init(Item *i) {}
static const char *item_title(Item *i) { return i->title ? i->title : i->name; }

/* --- Graphs -------------------------------------------------------------- */

typedef struct {
  GtkWidget *area, *value, *detail;
  double a[HISTORY], b[HISTORY];
  gboolean two, fixed;            /* fixed: 0 to 100 percent */
} Graph;

typedef struct {
  GtkWidget *window, *stack, *list, *search, *end;
  GListStore *store;
  GtkFilter *filter;
  GtkSorter *sorter;
  GtkSingleSelection *selection;
  GHashTable *items;              /* pid -> Item, owned by the store */
  GHashTable *apps;               /* executable name -> AppLabel, NULL until ready */
  GCancellable *apps_cancel;      /* one optional catalogue worker per window */
  GHashTable *users;              /* uid -> name */
  guint64 old_total;              /* machine CPU ticks at the last process list update */
  Machine last;
  gint64 last_time;
  Graph cpu, memory, disk, net;
  GtkWidget *cores_box;
  double cores[256];
  guint timer, initial;
  gboolean active;
  gboolean sample_pending;
  GTask *sample_task;
  GCancellable *sample_cancel;
  gboolean all_users, at_top;
  char *search_text, *search_folded;  /* one query, never a second copy of each command */
  gint64 search_pid;                 /* G_MININT64 if not a canonical PID */
  guint gen;
  GtkColumnViewColumn *columns[5];
} Monitor;

static void accent(GtkWidget *w, GdkRGBA *c)
{
  if (!gdk_rgba_parse(c, andesite_accent_hex()))
    gtk_widget_get_color(w, c);
}

static void draw_line(cairo_t *cr, const double *v, double max, int w, int h, const GdkRGBA *c, gboolean fill, gboolean dash)
{
  double dx = (double)w / (HISTORY - 1);
  cairo_new_path(cr);
  for (int i = 0; i < HISTORY; i++)
    cairo_line_to(cr, i * dx, h - 1 - CLAMP(v[i] / max, 0, 1) * (h - 3));
  cairo_path_t *line = cairo_copy_path(cr);
  if (fill) {
    cairo_line_to(cr, w, h);
    cairo_line_to(cr, 0, h);
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, c->red, c->green, c->blue, 0.22);
    cairo_fill(cr);
    cairo_append_path(cr, line);
  }
  cairo_path_destroy(line);
  const double dashes[] = { 4, 3 };
  cairo_set_dash(cr, dashes, dash ? 2 : 0, 0);
  cairo_set_line_width(cr, 1.8);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_set_source_rgba(cr, c->red, c->green, c->blue, dash ? 0.75 : 1);
  cairo_stroke(cr);
}

static double nice_max(const Graph *g)
{
  if (g->fixed)
    return 100;
  double m = 64 * 1024;
  for (int i = 0; i < HISTORY; i++)
    m = MAX(m, MAX(g->a[i], g->b[i]));
  double p = 64 * 1024;
  while (p < m)
    p *= 2;
  return p;
}

static void draw_graph(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
  Graph *g = data;
  GdkRGBA c, text;
  accent(GTK_WIDGET(area), &c);
  gtk_widget_get_color(GTK_WIDGET(area), &text);
  cairo_set_source_rgba(cr, text.red, text.green, text.blue, 0.09);
  cairo_set_line_width(cr, 1);
  for (int i = 0; i <= 4; i++) {
    cairo_move_to(cr, 0, floor((h - 1) * i / 4.0) + 0.5);
    cairo_line_to(cr, w, floor((h - 1) * i / 4.0) + 0.5);
  }
  cairo_stroke(cr);
  double max = nice_max(g);
  draw_line(cr, g->a, max, w, h, &c, TRUE, FALSE);
  if (g->two)
    draw_line(cr, g->b, max, w, h, &text, FALSE, TRUE);
}

static void push(Graph *g, double a, double b)
{
  memmove(g->a, g->a + 1, sizeof g->a - sizeof *g->a);
  memmove(g->b, g->b + 1, sizeof g->b - sizeof *g->b);
  g->a[HISTORY - 1] = a;
  g->b[HISTORY - 1] = b;
  gtk_widget_queue_draw(g->area);
}

static GtkWidget *graph_card(Graph *g, const char *title)
{
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *l = gtk_label_new(title);
  gtk_widget_add_css_class(l, "heading");
  g->value = gtk_label_new("");
  gtk_widget_add_css_class(g->value, "numeric");
  gtk_label_set_xalign(GTK_LABEL(g->value), 1);
  gtk_label_set_ellipsize(GTK_LABEL(g->value), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(g->value, TRUE);
  gtk_box_append(GTK_BOX(top), l);
  gtk_box_append(GTK_BOX(top), g->value);
  g->area = gtk_drawing_area_new();
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(g->area), 110);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(g->area), draw_graph, g, NULL);
  gtk_widget_set_tooltip_text(g->area, history_note);
  gtk_accessible_update_property(GTK_ACCESSIBLE(g->area), GTK_ACCESSIBLE_PROPERTY_LABEL, title,
                                 GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, history_note, -1);
  g->detail = gtk_label_new("");
  gtk_label_set_xalign(GTK_LABEL(g->detail), 0);
  gtk_label_set_wrap(GTK_LABEL(g->detail), TRUE);
  gtk_widget_add_css_class(g->detail, "caption");
  gtk_widget_add_css_class(g->detail, "dim-label");
  gtk_widget_add_css_class(g->detail, "numeric");
  gtk_box_append(GTK_BOX(box), top);
  gtk_box_append(GTK_BOX(box), g->area);
  gtk_box_append(GTK_BOX(box), g->detail);
  gtk_widget_add_css_class(box, "card");
  gtk_widget_add_css_class(box, "monitor-card");
  return box;
}

/* --- Data ---------------------------------------------------------------- */

/* uid-to-name lookups happen in the sample worker; the GUI thread only reads
 * the cache filled from its result. */
static const char *user_name(Monitor *m, guint uid)
{
  return g_hash_table_lookup(m->users, GUINT_TO_POINTER(uid));
}

typedef struct {
  char *title;
  GIcon *icon;
} AppLabel;

static void app_label_free(gpointer data)
{
  AppLabel *label = data;
  g_free(label->title);
  g_clear_object(&label->icon);
  g_free(label);
}

/* Copy only the visible title and icon, not every complete desktop entry.
 * All discovery and file-backed getters run off the GTK thread. */
static void read_apps(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  if (g_task_return_error_if_cancelled(task))
    return;
  g_autoptr(GHashTable) apps = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, app_label_free);
  GList *all = g_app_info_get_all();
  for (GList *l = all; l && !g_cancellable_is_cancelled(cancel); l = l->next) {
    const char *exe = g_app_info_get_executable(l->data);
    if (!exe || !g_app_info_should_show(l->data))
      continue;
    g_autofree char *base = g_path_get_basename(exe);
    if (!strcmp(base, "sh") || !strcmp(base, "env") || !strcmp(base, "bash") || g_str_has_prefix(base, "python") ||
        !strcmp(base, "andesite-session")) /* starts programs, but is the session itself */
      continue;
    AppLabel *label = g_new0(AppLabel, 1);
    label->title = g_strdup(g_app_info_get_display_name(l->data));
    GIcon *icon = g_app_info_get_icon(l->data);
    label->icon = icon ? g_object_ref(icon) : NULL;
    g_hash_table_insert(apps, g_steal_pointer(&base), label);
  }
  g_list_free_full(all, g_object_unref);
  if (!g_task_return_error_if_cancelled(task))
    g_task_return_pointer(task, g_steal_pointer(&apps), (GDestroyNotify)g_hash_table_unref);
}

/* A matching label is applied once, on insertion or when the catalogue arrives. */
static gboolean apply_app_label(Monitor *m, Item *it)
{
  AppLabel *label = m->apps ? g_hash_table_lookup(m->apps, it->name) : NULL;
  if (!label)
    return FALSE;
  it->title = g_strdup(label->title);
  it->icon = label->icon ? g_object_ref(label->icon) : NULL;
  return TRUE;
}

static void start_apps(Monitor *m);

static void on_apps_ready(GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = G_TASK(result);
  g_autoptr(GHashTable) apps = g_task_propagate_pointer(task, NULL);
  g_autoptr(GObject) owner = g_weak_ref_get(data);
  g_weak_ref_clear(data);
  g_free(data);
  if (!owner)
    return;
  Monitor *m = g_object_get_data(owner, "monitor");
  if (!m || m->apps_cancel != g_task_get_cancellable(task))
    return;
  g_clear_object(&m->apps_cancel);
  if (!apps) {
    /* The window may already have remapped during the cancelled scan. */
    if (m->active)
      start_apps(m);
    return;
  }
  m->apps = g_steal_pointer(&apps);
  GHashTableIter iter;
  gpointer value;
  gboolean changed = FALSE;
  g_hash_table_iter_init(&iter, m->items);
  while (g_hash_table_iter_next(&iter, NULL, &value)) {
    if (apply_app_label(m, value)) {
      g_signal_emit(value, item_info_changed, 0);
      changed = TRUE;
    }
  }
  if (changed) {
    if (*gtk_editable_get_text(GTK_EDITABLE(m->search)))
      gtk_filter_changed(m->filter, GTK_FILTER_CHANGE_DIFFERENT);
    gtk_sorter_changed(gtk_column_view_column_get_sorter(m->columns[0]), GTK_SORTER_CHANGE_DIFFERENT);
  }
}

static void start_apps(Monitor *m)
{
  if (m->apps || m->apps_cancel || !m->active)
    return;
  GWeakRef *owner = g_new0(GWeakRef, 1);
  g_weak_ref_init(owner, m->window);
  m->apps_cancel = g_cancellable_new();
  g_autoptr(GTask) task = g_task_new(NULL, m->apps_cancel, on_apps_ready, owner);
  g_task_set_priority(task, G_PRIORITY_LOW);
  g_task_run_in_thread(task, read_apps);
}

static int compare(gconstpointer a, gconstpointer b, gpointer column);
static gboolean order_is_sorted(Monitor *m);

static gboolean list_should_follow_top(const Monitor *m, GtkAdjustment *a, gboolean first_list)
{
  return !a || gtk_adjustment_get_value(a) < 1 || first_list || m->at_top;
}

static void refresh_list(Monitor *m, GPtrArray *now, guint64 ticks)
{
  g_autoptr(GPtrArray) added = g_ptr_array_new_with_free_func(g_object_unref);
  gboolean commands_changed = FALSE;
  /* A rate baseline also resets after a pause; only the first list
   * population should force the initial scroll position. */
  gboolean first_list = !m->gen;
  guint gen = ++m->gen;
  if (!gen)
    gen = ++m->gen;
  for (guint i = 0; i < now->len; i++) {
    Proc *p = now->pdata[i];
    Item *it = g_hash_table_lookup(m->items, GINT_TO_POINTER(p->pid));
    gboolean same = it && it->start == p->start;
    /* An exec may change the name without changing the process or its CPU baseline. */
    double cpu = same && ticks && p->ticks > it->ticks ?
      MIN(100.0 * (p->ticks - it->ticks) / ticks, 100.0) : 0;
    if (it && (!same || strcmp(it->name, p->name))) {
      /* a recycled number, or the process became another program */
      guint pos;
      if (g_list_store_find(m->store, it, &pos))
        g_list_store_remove(m->store, pos);
      g_hash_table_remove(m->items, GINT_TO_POINTER(p->pid));
      it = NULL;
    }
    if (!it) {
      it = g_object_new(TYPE_ITEM, NULL);
      it->pid = p->pid;
      it->start = p->start;
      it->seen = gen;
      it->name = g_steal_pointer(&p->name);
      it->command = g_steal_pointer(&p->command);
      const char *user = user_name(m, p->uid);
      it->user = user ? g_strdup(user) : g_strdup_printf("%u", p->uid);
      it->own = p->uid == getuid();
      it->kernel = p->kernel;
      apply_app_label(m, it);
      it->cpu = cpu;
      it->memory = p->memory;
      it->state = p->state;
      g_hash_table_insert(m->items, GINT_TO_POINTER(p->pid), it);
      g_ptr_array_add(added, it);
    } else {
      it->seen = gen;
      gboolean command_changed = g_strcmp0(it->command, p->command) != 0;
      if (command_changed) {
        g_free(it->command);
        it->command = g_steal_pointer(&p->command);
      }
      gboolean changed = it->cpu != cpu || it->memory != p->memory;
      it->cpu = cpu;
      it->memory = p->memory;
      it->state = p->state;
      if (changed)
        g_signal_emit(it, item_changed, 0);
      if (command_changed) {
        g_signal_emit(it, item_info_changed, 0);
        commands_changed = TRUE;
      }
    }
    it->ticks = p->ticks;
  }
  GHashTableIter it;
  gpointer key, value;
  g_hash_table_iter_init(&it, m->items);
  while (g_hash_table_iter_next(&it, &key, &value)) {
    Item *item = value;
    if (item->seen == gen)
      continue;
    guint pos;
    gboolean found = g_list_store_find(m->store, item, &pos);
    g_hash_table_iter_remove(&it);
    if (found)
      g_list_store_remove(m->store, pos);
  }
  if (added->len)
    g_list_store_splice(m->store, g_list_model_get_n_items(G_LIST_MODEL(m->store)), 0, added->pdata, added->len);
  if (commands_changed && m->filter && m->search &&
      *gtk_editable_get_text(GTK_EDITABLE(m->search)))
    gtk_filter_changed(m->filter, GTK_FILTER_CHANGE_DIFFERENT);
  /* The list view keeps the row at the top in sight when the order changes. Somebody
   * who looks at the top wants to see the busiest, not the row that was there. */
  if (!m->list || !m->sorter || !m->selection)
    return;
  GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(m->list));
  gboolean top = list_should_follow_top(m, a, first_list);
  if (!order_is_sorted(m))
    gtk_sorter_changed(m->sorter, GTK_SORTER_CHANGE_DIFFERENT);
  m->at_top = FALSE;
  if (top && g_list_model_get_n_items(G_LIST_MODEL(m->selection))) {
    gtk_column_view_scroll_to(GTK_COLUMN_VIEW(m->list), 0, NULL, GTK_LIST_SCROLL_NONE, NULL);
    if (a)
      gtk_adjustment_set_value(a, 0);
  }
}

/* The process list is not refreshed while it is hidden. When it becomes visible
 * again, compare the new snapshot with the previous one over the whole time that
 * passed, not over one second, or every busy process looks stuck at 100%. */
static void refresh_processes(Monitor *m, gboolean visible, const Machine *now, GPtrArray *procs)
{
  if ((!visible && m->gen) || !procs)
    return;
  guint64 ticks = m->old_total && now->all_total > m->old_total ? now->all_total - m->old_total : 0;
  refresh_list(m, procs, ticks);
  m->old_total = now->all_total;
}

static char *rate(double bytes)
{
  g_autofree char *s = g_format_size((guint64)bytes);
  return g_strconcat(s, "/s", NULL);
}

static double per_second(guint64 now, guint64 before, double seconds)
{
  return now > before && seconds > 0 ? (now - before) / seconds : 0;
}

static void draw_cores(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
  Monitor *m = data;
  guint n = MAX(m->last.cpus, 1);
  double gap = n > 32 ? 1 : 3, bw = (w - gap * (n - 1)) / n;
  GdkRGBA c;
  accent(GTK_WIDGET(area), &c);
  for (guint i = 0; i < n; i++) {
    double x = i * (bw + gap), v = CLAMP(m->cores[i] / 100, 0, 1) * h;
    cairo_set_source_rgba(cr, c.red, c.green, c.blue, 0.18);
    cairo_rectangle(cr, x, 0, bw, h);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, c.red, c.green, c.blue, 1);
    cairo_rectangle(cr, x, h - v, bw, v);
    cairo_fill(cr);
  }
}

static void apply_sample(Monitor *m, const Machine *now, GPtrArray *procs, gint64 t)
{
  double secs = m->last_time ? (t - m->last_time) / 1e6 : 0;
  guint64 ticks = now->all_total - m->last.all_total;
  double cpu = m->last_time && ticks ? 100.0 * (now->all_busy - m->last.all_busy) / ticks : 0;
  for (guint i = 0; i < now->cpus; i++) {
    guint64 d = now->total[i] - m->last.total[i];
    m->cores[i] = m->last_time && d ? 100.0 * (now->busy[i] - m->last.busy[i]) / d : 0;
  }
  refresh_processes(m, m->list && gtk_widget_get_mapped(m->list), now, procs);
  if (m->last_time) {
    double rd = per_second(now->disk_read, m->last.disk_read, secs), wr = per_second(now->disk_written, m->last.disk_written, secs);
    double rx = per_second(now->net_received, m->last.net_received, secs), tx = per_second(now->net_sent, m->last.net_sent, secs);
    guint64 used = now->mem_total - MIN(now->mem_available, now->mem_total);
    double mem = now->mem_total ? 100.0 * used / now->mem_total : 0;
    push(&m->cpu, cpu, 0);
    push(&m->memory, mem, now->swap_total ? 100.0 * (now->swap_total - now->swap_free) / now->swap_total : 0);
    push(&m->disk, rd, wr);
    push(&m->net, rx, tx);

    g_autofree char *v = g_strdup_printf("%.0f %%", cpu);
    gtk_label_set_label(GTK_LABEL(m->cpu.value), v);
    g_autoptr(GString) d = g_string_new(NULL);
    g_string_append_printf(d, "%u threads, load %.2f", now->cpus, now->load);
    if (now->mhz > 0)
      g_string_append_printf(d, ", %.1f GHz", now->mhz / 1000);
    if (now->temperature > 0)
      g_string_append_printf(d, ", %.0f °C", now->temperature);
    g_autofree char *up = andesite_format_duration((gint64)now->uptime);
    g_string_append_printf(d, ", running for %s", up);
    gtk_label_set_label(GTK_LABEL(m->cpu.detail), d->str);

    g_autofree char *mu = g_format_size_full(used, G_FORMAT_SIZE_IEC_UNITS), *mt = g_format_size_full(now->mem_total, G_FORMAT_SIZE_IEC_UNITS);
    g_autofree char *mv = g_strdup_printf("%s of %s", mu, mt);
    gtk_label_set_label(GTK_LABEL(m->memory.value), mv);
    if (now->swap_total) {
      g_autofree char *su = g_format_size_full(now->swap_total - now->swap_free, G_FORMAT_SIZE_IEC_UNITS), *st = g_format_size_full(now->swap_total, G_FORMAT_SIZE_IEC_UNITS);
      g_autofree char *sv = g_strdup_printf("%.0f %% used; swap (dashed): %s of %s", mem, su, st);
      gtk_label_set_label(GTK_LABEL(m->memory.detail), sv);
    } else {
      g_autofree char *sv = g_strdup_printf("%.0f %% used; no swap", mem);
      gtk_label_set_label(GTK_LABEL(m->memory.detail), sv);
    }
    g_autofree char *r1 = rate(rd), *w1 = rate(wr), *r2 = rate(rx), *w2 = rate(tx);
    g_autofree char *dv = g_strdup_printf("%s read, %s written", r1, w1), *nv = g_strdup_printf("%s received, %s sent", r2, w2);
    gtk_label_set_label(GTK_LABEL(m->disk.value), dv);
    gtk_label_set_label(GTK_LABEL(m->net.value), nv);
    g_autofree char *dr = g_format_size(now->disk_read), *dw = g_format_size(now->disk_written);
    g_autofree char *nr = g_format_size(now->net_received), *ns = g_format_size(now->net_sent);
    g_autofree char *dd = g_strdup_printf("Since start: %s read, %s written (dashed)", dr, dw);
    g_autofree char *nd = g_strdup_printf("Since start: %s received, %s sent (dashed)", nr, ns);
    gtk_label_set_label(GTK_LABEL(m->disk.detail), dd);
    gtk_label_set_label(GTK_LABEL(m->net.detail), nd);
    gtk_widget_queue_draw(m->cores_box);
  }
  m->last = *now;
  m->last_time = t;
}

/* /proc and sysfs scans can take milliseconds with many processes and storage
 * devices. Keep them out of the GTK main loop, allow only one sample at a time
 * and discard a sample that finishes after the window was hidden. */
typedef struct {
  GWeakRef window;
  Machine machine;
  gint64 sampled_at;
  GPtrArray *procs;
  GHashTable *known_users;    /* uid set snapshot from Monitor.users */
  GHashTable *resolved_users; /* uid -> name, filled by the worker */
  gboolean want_procs;
} Sample;

static void start_sample(Monitor *m);

static void sample_free(gpointer data)
{
  Sample *s = data;
  g_weak_ref_clear(&s->window);
  g_clear_pointer(&s->procs, g_ptr_array_unref);
  g_clear_pointer(&s->known_users, g_hash_table_unref);
  g_clear_pointer(&s->resolved_users, g_hash_table_unref);
  g_free(s);
}

static gboolean resolve_users(GTask *task, Sample *s)
{
  s->resolved_users = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
  for (guint i = 0; i < s->procs->len; i++) {
    guint uid = ((Proc *)s->procs->pdata[i])->uid;
    gpointer key = GUINT_TO_POINTER(uid);
    if (g_hash_table_contains(s->known_users, key) || g_hash_table_contains(s->resolved_users, key))
      continue;
    if (g_task_return_error_if_cancelled(task))
      return FALSE;
    struct passwd *pw = getpwuid(uid);
    if (g_task_return_error_if_cancelled(task))
      return FALSE;
    g_hash_table_insert(s->resolved_users, key,
                        pw && pw->pw_name ? g_strdup(pw->pw_name) : g_strdup_printf("%u", uid));
  }
  return TRUE;
}

static void sample_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  (void)source;
  (void)cancel;
  Sample *s = data;
  if (g_task_return_error_if_cancelled(task))
    return;
  /* Rate intervals belong to the counter reads, not to GUI delivery after
   * a variable-length process scan or a delayed main-context callback. */
  s->sampled_at = g_get_monotonic_time();
  machine_read(&s->machine);
  if (g_task_return_error_if_cancelled(task))
    return;
  if (s->want_procs) {
    s->procs = procs_read();
    if (g_task_return_error_if_cancelled(task))
      return;
    if (s->procs && !resolve_users(task, s))
      return;
    if (g_task_return_error_if_cancelled(task))
      return;
  }
  g_task_return_boolean(task, TRUE);
}

static void on_sample_done(GObject *source, GAsyncResult *result, gpointer data)
{
  (void)source;
  (void)data;
  GTask *task = G_TASK(result);
  Sample *s = g_task_get_task_data(task);
  g_autoptr(GError) error = NULL;
  gboolean ok = g_task_propagate_boolean(task, &error);
  g_autoptr(GObject) owner = g_weak_ref_get(&s->window);
  if (!owner)
    return;
  Monitor *m = g_object_get_data(owner, "monitor");
  if (!m || m->sample_task != task)
    return;
  if (ok && m->active && m->sample_cancel && !g_cancellable_is_cancelled(m->sample_cancel)) {
    if (s->resolved_users) {
      GHashTableIter it;
      gpointer key, value;
      g_hash_table_iter_init(&it, s->resolved_users);
      while (g_hash_table_iter_next(&it, &key, &value))
        g_hash_table_replace(m->users, key, g_strdup(value));
    }
    apply_sample(m, &s->machine, s->procs, s->sampled_at);
  }
  gboolean restart = m->active && m->sample_pending;
  m->sample_pending = FALSE;
  g_clear_object(&m->sample_task);
  g_clear_object(&m->sample_cancel);
  if (restart)
    start_sample(m);
}

static void start_sample(Monitor *m)
{
  if (!m->active)
    return;
  if (m->sample_task) {
    m->sample_pending = TRUE;
    return;
  }
  m->sample_pending = FALSE;
  Sample *s = g_new0(Sample, 1);
  g_weak_ref_init(&s->window, m->window);
  s->want_procs = !m->gen || (m->list && gtk_widget_get_mapped(m->list));
  if (s->want_procs) {
    s->known_users = g_hash_table_new(g_direct_hash, g_direct_equal);
    GHashTableIter it;
    gpointer key;
    g_hash_table_iter_init(&it, m->users);
    while (g_hash_table_iter_next(&it, &key, NULL))
      g_hash_table_add(s->known_users, key);
  }
  g_clear_object(&m->sample_cancel);
  m->sample_cancel = g_cancellable_new();
  GTask *task = g_task_new(NULL, m->sample_cancel, on_sample_done, NULL);
  g_task_set_task_data(task, s, sample_free);
  m->sample_task = g_object_ref(task);
  g_task_run_in_thread(task, sample_thread);
  g_object_unref(task);
}

static gboolean refresh(gpointer data)
{
  Monitor *m = data;
  if (!m->sample_task)
    start_sample(m);
  return G_SOURCE_CONTINUE;
}

/* --- Ending processes ---------------------------------------------------- */

static Item *chosen(Monitor *m) { return gtk_single_selection_get_selected_item(m->selection); }

static void send_signal(Monitor *m, Item *it, int sig)
{
  /* The number may belong to somebody else by now. */
  Proc *p = proc_read(it->pid);
  gboolean same = p && p->start == it->start;
  if (p)
    proc_free(p);
  if (!same)
    andesite_toast(m->stack, "“%s” has ended already", item_title(it));
  else if (kill(it->pid, sig))
    andesite_toast(m->stack, errno == EPERM ? "“%s” belongs to the system or another user" : "“%s” cannot be ended", item_title(it));
  else if (sig == SIGTERM)
    andesite_toast(m->stack, "Asked “%s” to end", item_title(it));
}

typedef struct { Monitor *m; Item *item; } Kill;
static void kill_free(gpointer p, GClosure *c)
{
  g_object_unref(((Kill *)p)->item);
  g_free(p);
}
static void on_kill(AdwAlertDialog *d, const char *response, gpointer data)
{
  Kill *k = data;
  if (!strcmp(response, "end"))
    send_signal(k->m, k->item, SIGTERM);
  else if (!strcmp(response, "kill"))
    send_signal(k->m, k->item, SIGKILL);
}

static void act_end(GSimpleAction *a, GVariant *p, gpointer data)
{
  Monitor *m = data;
  Item *it = chosen(m);
  if (!it)
    return;
  AdwDialog *d = adw_alert_dialog_new(NULL, "Work that has not been saved in it is lost. Forcing it ends it at once, also when it does not respond.");
  adw_alert_dialog_format_heading(ADW_ALERT_DIALOG(d), "End “%s”?", item_title(it));
  adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(d), "cancel", "_Cancel", "kill", "_Force", "end", "_End", NULL);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(d), "kill", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(d), "end", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(d), "cancel");
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(d), "cancel");
  Kill *k = g_new0(Kill, 1);
  k->m = m;
  k->item = g_object_ref(it);
  g_signal_connect_data(d, "response", G_CALLBACK(on_kill), k, kill_free, 0);
  adw_dialog_present(d, m->window);
}

/* --- List ---------------------------------------------------------------- */

static void cell_text(GtkWidget *label, int column, Item *it)
{
  g_autofree char *s = NULL;
  switch (column) {
  case 1: s = g_strdup(it->user); break;
  case 2: s = it->cpu < 0.05 ? g_strdup("0") : g_strdup_printf("%.1f", it->cpu); break;
  case 3: s = it->memory ? g_format_size_full(it->memory, G_FORMAT_SIZE_IEC_UNITS) : g_strdup("–"); break;
  case 4: s = g_strdup_printf("%d", it->pid); break;
  }
  gtk_label_set_label(GTK_LABEL(label), s);
  if (column == 2) {
    if (it->cpu >= 50.0)
      gtk_widget_add_css_class(label, "warning");
    else
      gtk_widget_remove_css_class(label, "warning");
  }
}

static void on_item_changed(Item *it, gpointer label) { cell_text(label, GPOINTER_TO_INT(g_object_get_data(label, "column")), it); }

static void show_item_row(GtkWidget *w, Item *it)
{
  GtkWidget *image = gtk_widget_get_first_child(w);
  if (it->icon)
    gtk_image_set_from_gicon(GTK_IMAGE(image), it->icon);
  else
    gtk_image_set_from_icon_name(GTK_IMAGE(image), "application-x-executable-symbolic");
  gtk_label_set_label(GTK_LABEL(gtk_widget_get_next_sibling(image)), item_title(it));
  g_autofree char *tip = g_utf8_substring(it->command, 0, MIN(g_utf8_strlen(it->command, -1), 400));
  gtk_widget_set_tooltip_text(w, tip);
}

static void on_item_row_changed(Item *it, gpointer w) { show_item_row(w, it); }

static void on_setup(GtkSignalListItemFactory *f, GtkListItem *li, gpointer column)
{
  int c = GPOINTER_TO_INT(column);
  GtkWidget *label = gtk_label_new(NULL);
  gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
  gtk_label_set_xalign(GTK_LABEL(label), c >= 2 ? 1 : 0);
  gtk_widget_set_hexpand(label, TRUE);
  if (c) {
    gtk_widget_add_css_class(label, "numeric");
    g_object_set_data(G_OBJECT(label), "column", column);
    gtk_list_item_set_child(li, label);
    return;
  }
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10), *image = gtk_image_new();
  gtk_image_set_pixel_size(GTK_IMAGE(image), 20);
  gtk_box_append(GTK_BOX(box), image);
  gtk_box_append(GTK_BOX(box), label);
  gtk_list_item_set_child(li, box);
}

static void on_bind(GtkSignalListItemFactory *f, GtkListItem *li, gpointer column)
{
  Item *it = gtk_list_item_get_item(li);
  GtkWidget *w = gtk_list_item_get_child(li);
  int c = GPOINTER_TO_INT(column);
  gulong handler = 0;
  if (c) {
    cell_text(w, c, it);
    if (c == 2 || c == 3)
      handler = g_signal_connect(it, "changed", G_CALLBACK(on_item_changed), w);
  } else {
    show_item_row(w, it);
    handler = g_signal_connect(it, "info-changed", G_CALLBACK(on_item_row_changed), w);
  }
  g_object_set_data(G_OBJECT(w), "handler", GSIZE_TO_POINTER(handler));
}

static void on_unbind(GtkSignalListItemFactory *f, GtkListItem *li, gpointer column)
{
  GtkWidget *w = gtk_list_item_get_child(li);
  gulong id = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(w), "handler"));
  if (id)
    g_signal_handler_disconnect(gtk_list_item_get_item(li), id);
  g_object_set_data(G_OBJECT(w), "handler", NULL);
}

static int compare(gconstpointer a, gconstpointer b, gpointer column)
{
  const Item *x = a, *y = b;
  switch (GPOINTER_TO_INT(column)) {
  case 0: return g_utf8_collate(item_title((Item *)x), item_title((Item *)y));
  case 1: return strcmp(x->user, y->user);
  case 2: return x->cpu < y->cpu ? -1 : x->cpu > y->cpu;
  case 3: return x->memory < y->memory ? -1 : x->memory > y->memory;
  default: return x->pid - y->pid;
  }
}

/* Values can change without changing the order. Sorting 500 items through the
 * GTK model chain every second is much more expensive than checking that the
 * existing order is still sorted under the new values. */
static gboolean order_is_sorted(Monitor *m)
{
  if (!m->sorter || !m->selection)
    return TRUE;
  GtkColumnViewColumn *col = gtk_column_view_sorter_get_primary_sort_column(GTK_COLUMN_VIEW_SORTER(m->sorter));
  int index = -1;
  for (int i = 0; i < 5; i++)
    if (m->columns[i] == col) {
      index = i;
      break;
    }
  if (index < 0)
    return FALSE;
  gboolean desc = gtk_column_view_sorter_get_primary_sort_order(GTK_COLUMN_VIEW_SORTER(m->sorter)) == GTK_SORT_DESCENDING;
  GListModel *model = G_LIST_MODEL(m->selection);
  guint n = g_list_model_get_n_items(model);
  if (n < 2)
    return TRUE;
  g_autoptr(Item) prev = g_list_model_get_item(model, 0);
  for (guint i = 1; i < n; i++) {
    g_autoptr(Item) cur = g_list_model_get_item(model, i);
    int c = compare(prev, cur, GINT_TO_POINTER(index));
    if (desc ? c < 0 : c > 0)
      return FALSE;
    g_clear_object(&prev);
    prev = g_steal_pointer(&cur);
  }
  return TRUE;
}

static gboolean item_matches(Monitor *m, Item *it, const char *text)
{
  if (!*text && m->search_text) {
    g_clear_pointer(&m->search_text, g_free);
    g_clear_pointer(&m->search_folded, g_free);
  }
  if (!m->all_users && (!it->own || it->kernel))
    return FALSE;
  if (!*text)
    return TRUE;
  /* The filter can run before GtkSearchEntry's delayed search-changed signal
   * when a row is inserted. Always key the cache on its current text. */
  if (g_strcmp0(m->search_text, text)) {
    g_free(m->search_text);
    g_free(m->search_folded);
    m->search_text = g_strdup(text);
    m->search_folded = g_utf8_casefold(text, -1);
    m->search_pid = G_MININT64;
    /* A PID match is still the exact displayed decimal string, not a prefix
     * or a numeric conversion that accepts an extra zero or a sign. */
    gint64 pid;
    if ((g_ascii_isdigit(*text) || *text == '-') &&
        g_ascii_string_to_signed(text, 10, G_MININT, G_MAXINT, &pid, NULL)) {
      char decimal[32];
      g_snprintf(decimal, sizeof decimal, "%d", (int)pid);
      if (!strcmp(decimal, text))
        m->search_pid = pid;
    }
  }
  if (m->search_pid == it->pid)
    return TRUE;
  g_autofree char *name = g_utf8_casefold(item_title(it), -1);
  if (strstr(name, m->search_folded))
    return TRUE;
  /* Up to 4096 bytes per command: do not normalize it if the name matched. */
  g_autofree char *cmd = g_utf8_casefold(it->command, -1);
  return strstr(cmd, m->search_folded) != NULL;
}

static gboolean show_item(gpointer item, gpointer data)
{
  Monitor *m = data;
  return item_matches(m, item, gtk_editable_get_text(GTK_EDITABLE(m->search)));
}

static void filter_changed(Monitor *m) { gtk_filter_changed(m->filter, GTK_FILTER_CHANGE_DIFFERENT); }

static void toggle_all(GSimpleAction *a, GVariant *v, gpointer data)
{
  Monitor *m = data;
  m->all_users = g_variant_get_boolean(v);
  g_simple_action_set_state(a, v);
  filter_changed(m);
}

static void on_selected(Monitor *m)
{
  Item *it = chosen(m);
  gboolean can = it && !it->kernel && it->pid != 1;
  g_simple_action_set_enabled(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(m->window), "end")), can);
}

static GtkWidget *process_page(Monitor *m)
{
  static const struct { const char *title; int width; } columns[] = { { "Name", 0 }, { "User", 100 }, { "CPU %", 85 }, { "Memory", 110 }, { "ID", 80 } };
  GtkWidget *view = gtk_column_view_new(NULL);
  GtkColumnViewColumn *cpu = NULL;
  for (int i = 0; i < 5; i++) {
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", G_CALLBACK(on_setup), GINT_TO_POINTER(i));
    g_signal_connect(f, "bind", G_CALLBACK(on_bind), GINT_TO_POINTER(i));
    g_signal_connect(f, "unbind", G_CALLBACK(on_unbind), GINT_TO_POINTER(i));
    g_autoptr(GtkColumnViewColumn) c = gtk_column_view_column_new(columns[i].title, f);
    g_autoptr(GtkSorter) s = GTK_SORTER(gtk_custom_sorter_new(compare, GINT_TO_POINTER(i), NULL));
    gtk_column_view_column_set_sorter(c, s);
    if (columns[i].width)
      gtk_column_view_column_set_fixed_width(c, columns[i].width);
    else
      gtk_column_view_column_set_expand(c, TRUE);
    gtk_column_view_append_column(GTK_COLUMN_VIEW(view), c);
    m->columns[i] = c;
    if (i == 2)
      cpu = c;
  }
  m->sorter = gtk_column_view_get_sorter(GTK_COLUMN_VIEW(view));
  m->filter = GTK_FILTER(gtk_custom_filter_new(show_item, m, NULL));
  GtkFilterListModel *filtered = gtk_filter_list_model_new(G_LIST_MODEL(g_object_ref(m->store)), m->filter);
  GtkSortListModel *sorted = gtk_sort_list_model_new(G_LIST_MODEL(filtered), g_object_ref(m->sorter));
  m->selection = gtk_single_selection_new(G_LIST_MODEL(sorted));
  gtk_single_selection_set_autoselect(m->selection, FALSE);
  gtk_single_selection_set_can_unselect(m->selection, TRUE);
  g_signal_connect_swapped(m->selection, "notify::selected-item", G_CALLBACK(on_selected), m);
  gtk_column_view_set_model(GTK_COLUMN_VIEW(view), GTK_SELECTION_MODEL(m->selection));
  g_object_unref(m->selection);
  gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(view), cpu, GTK_SORT_DESCENDING);
  gtk_widget_add_css_class(view, "data-table");
  m->list = view;
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
  gtk_widget_set_vexpand(scroll, TRUE);

  m->search = gtk_search_entry_new();
  gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(m->search), "Search by name, command or ID");
  andesite_label(m->search, "Search by name, command or ID");
  gtk_widget_set_hexpand(m->search, TRUE);
  g_signal_connect_swapped(m->search, "search-changed", G_CALLBACK(filter_changed), m);
  GtkWidget *all = gtk_check_button_new_with_mnemonic("_All users");
  gtk_actionable_set_action_name(GTK_ACTIONABLE(all), "win.all-users");
  m->end = gtk_button_new_with_mnemonic("_End…");
  gtk_actionable_set_action_name(GTK_ACTIONABLE(m->end), "win.end");
  gtk_widget_add_css_class(m->end, "destructive-action");
  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class(bar, "toolbar");
  gtk_box_append(GTK_BOX(bar), m->search);
  gtk_box_append(GTK_BOX(bar), all);
  gtk_box_append(GTK_BOX(bar), m->end);
  gtk_box_append(GTK_BOX(box), bar);
  gtk_box_append(GTK_BOX(box), scroll);
  return box;
}

static GtkWidget *resource_page(Monitor *m)
{
  GtkWidget *grid = gtk_flow_box_new(), *scroll = gtk_scrolled_window_new(), *clamp = adw_clamp_new();
  m->cpu.fixed = m->memory.fixed = TRUE;
  m->memory.two = m->disk.two = m->net.two = TRUE;
  GtkWidget *cpu = graph_card(&m->cpu, "Processor");
  m->cores_box = gtk_drawing_area_new();
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(m->cores_box), 22);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(m->cores_box), draw_cores, m, NULL);
  gtk_widget_set_tooltip_text(m->cores_box, "Each processor thread");
  gtk_box_insert_child_after(GTK_BOX(cpu), m->cores_box, m->cpu.area);
  GtkWidget *cards[] = { cpu, graph_card(&m->memory, "Memory"), graph_card(&m->disk, "Drives"), graph_card(&m->net, "Network") };
  gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(grid), GTK_SELECTION_NONE);
  gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(grid), 2);
  gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(grid), TRUE);
  gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(grid), 12);
  gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(grid), 12);
  gtk_widget_set_valign(grid, GTK_ALIGN_START);
  for (int i = 0; i < 4; i++) {
    gtk_widget_set_size_request(cards[i], 330, -1);
    gtk_flow_box_append(GTK_FLOW_BOX(grid), cards[i]);
    gtk_widget_set_focusable(gtk_widget_get_parent(cards[i]), FALSE);
  }
  adw_clamp_set_maximum_size(ADW_CLAMP(clamp), 1100);
  adw_clamp_set_child(ADW_CLAMP(clamp), grid);
  gtk_widget_set_margin_top(clamp, 12);
  gtk_widget_set_margin_bottom(clamp, 12);
  gtk_widget_set_margin_start(clamp, 12);
  gtk_widget_set_margin_end(clamp, 12);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), clamp);
  return scroll;
}

static void pause_sampling(Monitor *m)
{
  g_clear_handle_id(&m->initial, g_source_remove);
  g_clear_handle_id(&m->timer, g_source_remove);
  if (m->sample_cancel)
    g_cancellable_cancel(m->sample_cancel);
  if (m->apps_cancel)
    g_cancellable_cancel(m->apps_cancel);
  m->active = FALSE;
  m->sample_pending = FALSE;
  /* Never turn time spent hidden into a one-second throughput sample. */
  m->last_time = 0;
  m->old_total = 0;
}

static void monitor_free(gpointer data)
{
  Monitor *m = data;
  pause_sampling(m);
  g_clear_object(&m->sample_task);
  g_clear_object(&m->sample_cancel);
  g_hash_table_unref(m->items);
  g_clear_object(&m->apps_cancel);
  g_clear_pointer(&m->apps, g_hash_table_unref);
  g_hash_table_unref(m->users);
  g_object_unref(m->store);
  g_free(m->search_text);
  g_free(m->search_folded);
  g_free(m);
}

static void act_find(GSimpleAction *a, GVariant *p, gpointer data)
{
  Monitor *m = data;
  adw_view_stack_set_visible_child_name(ADW_VIEW_STACK(m->stack), "processes");
  gtk_widget_grab_focus(m->search);
}

static gboolean initial_refresh(gpointer data)
{
  Monitor *m = data;
  m->initial = 0;
  m->timer = g_timeout_add_seconds(1, refresh, m);
  start_sample(m);
  start_apps(m);
  return G_SOURCE_REMOVE;
}

/* A mapped window can also be suspended on an inactive workspace. Neither
 * case needs /proc scans, sensor reads or graph updates. Resume from idle so
 * the window can be shown before taking its first fresh sample. */
static void set_sampling(Monitor *m, gboolean active)
{
  if (!active)
    pause_sampling(m);
  else {
    m->active = TRUE;
    if (!m->initial && !m->timer)
      m->initial = g_idle_add(initial_refresh, m);
  }
}

static void sync_sampling(Monitor *m)
{
  set_sampling(m, gtk_widget_get_mapped(m->window) && !gtk_window_is_suspended(GTK_WINDOW(m->window)));
}

static void on_activate(GApplication *app, gpointer data)
{
  static const char css[] = ".monitor-card { padding: 14px; }";
  static const GActionEntry actions[] = { { "end", act_end }, { "find", act_find }, { "all-users", NULL, NULL, "false", toggle_all } };
  GtkWindow *old = gtk_application_get_active_window(GTK_APPLICATION(app));
  if (old) {
    gtk_window_present(old);
    return;
  }
  g_autoptr(GtkCssProvider) p = gtk_css_provider_new();
  gtk_css_provider_load_from_string(p, css);
  gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

  Monitor *m = g_new0(Monitor, 1);
  m->items = g_hash_table_new(NULL, NULL);
  m->users = g_hash_table_new_full(NULL, NULL, NULL, g_free);
  m->store = g_list_store_new(TYPE_ITEM);
  m->window = adw_application_window_new(GTK_APPLICATION(app));
  g_object_set_data_full(G_OBJECT(m->window), "monitor", m, monitor_free);
  gtk_window_set_title(GTK_WINDOW(m->window), "System Monitor");
  gtk_window_set_icon_name(GTK_WINDOW(m->window), "org.andesite.Monitor");
  gtk_window_set_default_size(GTK_WINDOW(m->window), 860, 620);
  gtk_widget_set_size_request(m->window, 420, 360);
  g_action_map_add_action_entries(G_ACTION_MAP(m->window), actions, G_N_ELEMENTS(actions), m);
  g_signal_connect_swapped(m->window, "destroy", G_CALLBACK(pause_sampling), m);
  g_signal_connect_swapped(m->window, "unmap", G_CALLBACK(pause_sampling), m);
  g_signal_connect_swapped(m->window, "map", G_CALLBACK(sync_sampling), m);
  g_signal_connect_swapped(m->window, "notify::suspended", G_CALLBACK(sync_sampling), m);

  m->stack = adw_view_stack_new();
  adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(m->stack), process_page(m), "processes", "Processes", "view-list-symbolic");
  adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(m->stack), resource_page(m), "resources", "Resources", "power-profile-performance-symbolic");
  GtkWidget *switcher = adw_view_switcher_new(), *header = adw_header_bar_new(), *view = adw_toolbar_view_new(), *overlay = adw_toast_overlay_new();
  adw_view_switcher_set_stack(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_STACK(m->stack));
  adw_view_switcher_set_policy(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_SWITCHER_POLICY_WIDE);
  adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), switcher);
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), m->stack);
  adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(overlay), view);
  adw_application_window_set_content(ADW_APPLICATION_WINDOW(m->window), overlay);
  on_selected(m);
  gtk_window_present(GTK_WINDOW(m->window));
  gtk_widget_grab_focus(m->list);
}

int main(int argc, char **argv)
{
  andesite_early_init();
  g_autoptr(AdwApplication) app = andesite_application_new("org.andesite.Monitor", G_APPLICATION_DEFAULT_FLAGS);
  gtk_application_set_accels_for_action(GTK_APPLICATION(app), "win.find", (const char *[]){ "<Ctrl>f", NULL });
  gtk_application_set_accels_for_action(GTK_APPLICATION(app), "win.end", (const char *[]){ "<Ctrl>e", NULL });
  g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
  return g_application_run(G_APPLICATION(app), argc, argv);
}
