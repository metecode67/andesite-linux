/* Andesite Calculator. */
#include "andesite.h"
#include "calc.h"
#include <string.h>

typedef struct {
  GtkWidget *window, *entry, *result, *history, *history_scroll, *functions;
  GtkWidget *deg;
  long double ans;
  gboolean fresh;   /* the entry shows a result: typing a digit starts anew */
  gboolean setting;
  GTask *preview_task;   /* at most one preview parse runs off the main thread */
  GCancellable *preview_cancel;
  char *preview_next_text;  /* latest edit while the worker is busy */
  gboolean preview_next_degrees;
  long double preview_next_ans;
  gboolean preview_has_next;
  guint64 preview_gen;
} Calc;

typedef struct {
  char *text;
  gboolean degrees;
  long double ans;
  guint64 gen;
} PreviewJob;

static gboolean degrees(Calc *c) { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->deg)); }

static void preview_job_free(gpointer data)
{
  PreviewJob *job = data;
  g_free(job->text);
  g_free(job);
}

static void preview_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  (void)source;
  (void)cancel;
  PreviewJob *job = data;
  if (g_task_return_error_if_cancelled(task))
    return;
  long double value = 0;
  gboolean ok = calc_eval(job->text, job->degrees, job->ans, &value, NULL);
  if (g_task_return_error_if_cancelled(task))
    return;
  g_task_return_pointer(task, ok ? calc_format(value, TRUE) : NULL, g_free);
}

static void on_preview_done(GObject *source, GAsyncResult *result, gpointer data);

static void start_preview(Calc *c, char *text, gboolean degrees, long double ans, guint64 gen)
{
  PreviewJob *job = g_new0(PreviewJob, 1);
  job->text = text;
  job->degrees = degrees;
  job->ans = ans;
  job->gen = gen;
  GWeakRef *owner = g_new0(GWeakRef, 1);
  g_weak_ref_init(owner, c->window);
  g_clear_object(&c->preview_cancel);
  c->preview_cancel = g_cancellable_new();
  GTask *task = g_task_new(NULL, c->preview_cancel, on_preview_done, owner);
  g_task_set_task_data(task, job, preview_job_free);
  c->preview_task = g_object_ref(task);
  g_task_run_in_thread(task, preview_worker);
  g_object_unref(task);
}

static void on_preview_done(GObject *source, GAsyncResult *result, gpointer data)
{
  (void)source;
  GTask *task = G_TASK(result);
  g_autofree char *shown = g_task_propagate_pointer(task, NULL);
  GWeakRef *owner = data;
  g_autoptr(GObject) window = g_weak_ref_get(owner);
  g_weak_ref_clear(owner);
  g_free(owner);
  if (!window)
    return;
  Calc *c = g_object_get_data(window, "calc");
  if (!c || c->preview_task != task)
    return;
  PreviewJob *job = g_task_get_task_data(task);
  g_clear_object(&c->preview_task);
  g_clear_object(&c->preview_cancel);
  if (job && job->gen == c->preview_gen)
    gtk_label_set_label(GTK_LABEL(c->result), shown ? shown : "");
  if (c->preview_has_next) {
    char *text = g_steal_pointer(&c->preview_next_text);
    gboolean next_degrees = c->preview_next_degrees;
    long double next_ans = c->preview_next_ans;
    c->preview_has_next = FALSE;
    start_preview(c, text, next_degrees, next_ans, c->preview_gen);
  }
}

static void cancel_preview(Calc *c)
{
  c->preview_gen++;
  g_clear_pointer(&c->preview_next_text, g_free);
  c->preview_has_next = FALSE;
  if (c->preview_cancel)
    g_cancellable_cancel(c->preview_cancel);
}

static void update_preview(Calc *c)
{
  const char *text = gtk_editable_get_text(GTK_EDITABLE(c->entry));
  guint64 gen = ++c->preview_gen;
  gtk_widget_remove_css_class(c->result, "error");
  /* A preview while typing; mistakes are only reported by "=".
   * Until this edit's preview arrives, the previous result is not current
   * and must not be offered by the result-copy shortcut. */
  gtk_label_set_label(GTK_LABEL(c->result), "");
  if (!*text) {
    g_clear_pointer(&c->preview_next_text, g_free);
    c->preview_has_next = FALSE;
    if (c->preview_cancel)
      g_cancellable_cancel(c->preview_cancel);
    return;
  }
  if (c->preview_task) {
    /* calc_eval() cannot stop halfway, so cancel the stale result and keep
     * only the latest request until the running parse returns. */
    if (c->preview_cancel)
      g_cancellable_cancel(c->preview_cancel);
    g_free(c->preview_next_text);
    c->preview_next_text = g_strdup(text);
    c->preview_next_degrees = degrees(c);
    c->preview_next_ans = c->ans;
    c->preview_has_next = TRUE;
    return;
  }
  start_preview(c, g_strdup(text), degrees(c), c->ans, gen);
}

static void update(Calc *c)
{
  if (c->setting)
    return;
  c->fresh = FALSE;
  update_preview(c);
}

/* Changing the angle unit must not turn a shown result into an edited one:
 * the next digit still starts a new sum. */
static void on_degrees(GtkToggleButton *button, gpointer data)
{
  Calc *c = data;
  if (!c->setting)
    update_preview(c);
}

static void set_text(Calc *c, const char *text)
{
  c->setting = TRUE;
  gtk_editable_set_text(GTK_EDITABLE(c->entry), text);
  gtk_editable_set_position(GTK_EDITABLE(c->entry), -1);
  c->setting = FALSE;
}

/* Moving the cursor or selecting part of a result means the user is editing
 * it, not starting a new sum with the next digit. */
static void on_entry_cursor(GObject *entry, GParamSpec *pspec, gpointer data)
{
  Calc *c = data;
  c->fresh = FALSE;
}

static gboolean scroll_down(gpointer data)
{
  GtkAdjustment *a = data;
  gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a));
  g_object_unref(a);
  return G_SOURCE_REMOVE;
}

static void on_history(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
  Calc *c = data;
  set_text(c, g_object_get_data(G_OBJECT(row), "value"));
  update(c);
  gtk_widget_grab_focus(c->entry);
  gtk_editable_set_position(GTK_EDITABLE(c->entry), -1);
  /* A recalled value is a shown result: the next digit starts a new sum. */
  c->fresh = TRUE;
}

static void equals(Calc *c)
{
  g_autofree char *text = g_strdup(gtk_editable_get_text(GTK_EDITABLE(c->entry)));
  const char *error;
  long double v;
  if (!*g_strstrip(text))
    return;
  cancel_preview(c);
  if (!calc_eval(text, degrees(c), c->ans, &v, &error)) {
    gtk_label_set_label(GTK_LABEL(c->result), error);
    gtk_widget_add_css_class(c->result, "error");
    andesite_say(c->entry, error);
    return;
  }
  g_autofree char *shown = calc_format(v, TRUE), *plain = calc_format(v, FALSE);
  c->ans = v;
  if (strcmp(text, plain)) {
    GtkWidget *row = gtk_list_box_row_new(), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *a = gtk_label_new(text), *b = gtk_label_new(shown);
    gtk_label_set_xalign(GTK_LABEL(a), 1);
    gtk_label_set_xalign(GTK_LABEL(b), 1);
    gtk_label_set_ellipsize(GTK_LABEL(a), PANGO_ELLIPSIZE_START);
    gtk_widget_add_css_class(a, "dim-label");
    gtk_widget_add_css_class(a, "caption");
    gtk_widget_add_css_class(b, "numeric");
    gtk_box_append(GTK_BOX(box), a);
    gtk_box_append(GTK_BOX(box), b);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    g_autofree char *line = g_strdup_printf("%s = %s", text, shown);
    andesite_label(row, line);
    g_object_set_data_full(G_OBJECT(row), "value", g_strdup(plain), g_free);
    gtk_list_box_append(GTK_LIST_BOX(c->history), row);
    if (gtk_list_box_get_row_at_index(GTK_LIST_BOX(c->history), 100))
      gtk_list_box_remove(GTK_LIST_BOX(c->history), GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(c->history), 0)));
    g_idle_add_full(G_PRIORITY_LOW, scroll_down,
      g_object_ref(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(c->history_scroll))), NULL);
  }
  set_text(c, plain);
  gtk_label_set_label(GTK_LABEL(c->result), shown);
  andesite_say(c->entry, shown);
  c->fresh = TRUE;
}

static void insert(Calc *c, const char *text)
{
  gunichar u = g_utf8_get_char(text);
  /* After "=", an operator continues with the result; anything else starts a new sum. */
  if (c->fresh && (g_unichar_isdigit(u) || g_unichar_isalpha(u) || u == '.' || u == '(' || !strncmp(text, "√", 3)))
    set_text(c, "");
  c->fresh = FALSE;
  gtk_editable_delete_selection(GTK_EDITABLE(c->entry));
  int pos = gtk_editable_get_position(GTK_EDITABLE(c->entry));
  gtk_editable_insert_text(GTK_EDITABLE(c->entry), text, -1, &pos);
  gtk_editable_set_position(GTK_EDITABLE(c->entry), pos);
  gtk_widget_grab_focus(c->entry);
  gtk_editable_select_region(GTK_EDITABLE(c->entry), pos, pos);
}

static void on_button(GtkButton *b, gpointer data)
{
  Calc *c = data;
  const char *key = g_object_get_data(G_OBJECT(b), "key");
  if (!strcmp(key, "=")) {
    equals(c);
  } else if (!strcmp(key, "C")) {
    set_text(c, "");
    update(c);
  } else if (!strcmp(key, "back")) {
    int pos = gtk_editable_get_position(GTK_EDITABLE(c->entry));
    if (gtk_editable_get_selection_bounds(GTK_EDITABLE(c->entry), NULL, NULL))
      gtk_editable_delete_selection(GTK_EDITABLE(c->entry));
    else if (pos > 0)
      gtk_editable_delete_text(GTK_EDITABLE(c->entry), pos - 1, pos);
  } else {
    insert(c, key);
  }
}

static gboolean on_key(GtkEventControllerKey *k, guint key, guint code, GdkModifierType mods, gpointer data)
{
  Calc *c = data;
  mods &= gtk_accelerator_get_default_mod_mask();
  if (mods & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) {
    if (mods == GDK_CONTROL_MASK && gdk_keyval_to_lower(key) == GDK_KEY_c && !gtk_editable_get_selection_bounds(GTK_EDITABLE(c->entry), NULL, NULL)) {
      const char *r = gtk_label_get_label(GTK_LABEL(c->result));
      long double v;
      if (*r && calc_eval(r, FALSE, 0, &v, NULL)) {
        g_autofree char *plain = calc_format(v, FALSE);
        gdk_clipboard_set_text(gtk_widget_get_clipboard(c->window), plain);
        andesite_toast(c->entry, "Result copied");
        return TRUE;
      }
    }
    return FALSE;
  }
  const char *text = NULL;
  switch (key) {
  case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_equal: case GDK_KEY_KP_Equal: equals(c); return TRUE;
  case GDK_KEY_Escape: set_text(c, ""); update(c); return TRUE;
  case GDK_KEY_asterisk: case GDK_KEY_KP_Multiply: text = "×"; break;
  case GDK_KEY_slash: case GDK_KEY_KP_Divide: text = "÷"; break;
  case GDK_KEY_minus: case GDK_KEY_KP_Subtract: text = "−"; break;
  case GDK_KEY_KP_Separator: case GDK_KEY_KP_Decimal: text = "."; break;
  default: {
    gunichar u = gdk_keyval_to_unicode(key);
    if (!u || !g_unichar_isprint(u))
      return FALSE;
    char buf[8] = "";
    buf[g_unichar_to_utf8(u, buf)] = 0;
    insert(c, buf);
    return TRUE;
  }
  }
  insert(c, text);
  return TRUE;
}

typedef struct { const char *label, *key, *css, *tip; } Key;

static GtkWidget *keypad(Calc *c, const Key *keys, int n, int columns)
{
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
  gtk_grid_set_row_homogeneous(GTK_GRID(grid), TRUE);
  gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
  for (int i = 0; i < n; i++) {
    GtkWidget *b = !strcmp(keys[i].key, "back") ? gtk_button_new_from_icon_name("edit-clear-symbolic") : gtk_button_new_with_label(keys[i].label);
    gtk_widget_set_hexpand(b, TRUE);
    gtk_widget_set_vexpand(b, TRUE);
    gtk_widget_set_focus_on_click(b, FALSE);
    if (keys[i].css)
      gtk_widget_add_css_class(b, keys[i].css);
    if (keys[i].tip)
      gtk_widget_set_tooltip_text(b, keys[i].tip);
    g_object_set_data(G_OBJECT(b), "key", (gpointer)keys[i].key);
    g_signal_connect(b, "clicked", G_CALLBACK(on_button), c);
    gtk_grid_attach(GTK_GRID(grid), b, i % columns, i / columns, 1, 1);
  }
  return grid;
}

static void calc_free(gpointer data)
{
  Calc *c = data;
  cancel_preview(c);
  g_clear_object(&c->preview_cancel);
  g_clear_object(&c->preview_task);
  g_free(c);
}

static void on_activate(GApplication *app, gpointer data)
{
  static const Key main_keys[] = {
    { "C", "C", "calc-op", "Clear (Escape)" }, { "( ", "(", "calc-op" }, { " )", ")", "calc-op" }, { "÷", "÷", "calc-op" },
    { "7", "7" }, { "8", "8" }, { "9", "9" }, { "×", "×", "calc-op" },
    { "4", "4" }, { "5", "5" }, { "6", "6" }, { "−", "−", "calc-op" },
    { "1", "1" }, { "2", "2" }, { "3", "3" }, { "+", "+", "calc-op" },
    { "0", "0" }, { ".", "." }, { "", "back", NULL, "Delete the last character" }, { "=", "=", "suggested-action" },
  };
  static const Key fn_keys[] = {
    { "sin", "sin(" }, { "cos", "cos(" }, { "tan", "tan(" }, { "π", "π" }, { "e", "e" },
    { "ln", "ln(" }, { "log", "log(" }, { "√", "√", NULL, "Square root" }, { "xʸ", "^", NULL, "Power" }, { "x²", "²", NULL, "Square" },
    { "%", "%", NULL, "Percent; between two numbers the remainder" }, { "x!", "!", NULL, "Factorial" }, { "1/x", "^−1" },
    { "|x|", "abs(", NULL, "Absolute value" }, { "Ans", "ans", NULL, "The last result" },
  };
  static const char css[] =
    ".calc-entry { font-size: 15pt; background: none; box-shadow: none; outline: none; opacity: .8; }"
    ".calc-result { font-size: 27pt; font-weight: 600; } .calc-result.error { font-size: 12pt; font-weight: 400; }"
    ".calc-keys button { font-size: 14pt; border-radius: 12px; min-height: 34px; } .calc-fn button { font-size: 11pt; min-height: 26px; padding: 2px; }"
    "button.calc-op { color: @accent_color; }";
  GtkWindow *old = gtk_application_get_active_window(GTK_APPLICATION(app));
  if (old) {
    gtk_window_present(old);
    return;
  }
  g_autoptr(GtkCssProvider) p = gtk_css_provider_new();
  gtk_css_provider_load_from_string(p, css);
  gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

  Calc *c = g_new0(Calc, 1);
  c->window = adw_application_window_new(GTK_APPLICATION(app));
  gtk_window_set_title(GTK_WINDOW(c->window), "Calculator");
  gtk_window_set_icon_name(GTK_WINDOW(c->window), "org.andesite.Calculator");
  gtk_window_set_default_size(GTK_WINDOW(c->window), 340, 600);
  gtk_widget_set_size_request(c->window, 300, 480);
  g_object_set_data_full(G_OBJECT(c->window), "calc", c, calc_free);

  c->history = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(c->history), GTK_SELECTION_NONE);
  gtk_widget_add_css_class(c->history, "background");
  gtk_widget_set_valign(c->history, GTK_ALIGN_END);
  g_signal_connect(c->history, "row-activated", G_CALLBACK(on_history), c);
  c->history_scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(c->history_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(c->history_scroll), c->history);
  gtk_widget_set_vexpand(c->history_scroll, TRUE);

  c->entry = gtk_entry_new();
  gtk_editable_set_alignment(GTK_EDITABLE(c->entry), 1);
  gtk_widget_add_css_class(c->entry, "calc-entry");
  gtk_accessible_update_property(GTK_ACCESSIBLE(c->entry), GTK_ACCESSIBLE_PROPERTY_LABEL, "Calculation", -1);
  g_signal_connect_swapped(c->entry, "changed", G_CALLBACK(update), c);
  g_signal_connect(c->entry, "notify::cursor-position", G_CALLBACK(on_entry_cursor), c);
  g_signal_connect(c->entry, "notify::selection-bound", G_CALLBACK(on_entry_cursor), c);
  GtkEventController *k = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
  g_signal_connect(k, "key-pressed", G_CALLBACK(on_key), c);
  gtk_widget_add_controller(c->entry, k);
  c->result = gtk_label_new("");
  gtk_label_set_xalign(GTK_LABEL(c->result), 1);
  gtk_label_set_selectable(GTK_LABEL(c->result), FALSE);
  gtk_label_set_ellipsize(GTK_LABEL(c->result), PANGO_ELLIPSIZE_START);
  gtk_widget_add_css_class(c->result, "calc-result");
  gtk_widget_add_css_class(c->result, "numeric");
  gtk_widget_set_margin_end(c->result, 8);

  GtkWidget *keys = keypad(c, main_keys, G_N_ELEMENTS(main_keys), 4);
  gtk_widget_add_css_class(keys, "calc-keys");
  c->functions = keypad(c, fn_keys, G_N_ELEMENTS(fn_keys), 5);
  gtk_widget_add_css_class(c->functions, "calc-fn");
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_start(box, 12);
  gtk_widget_set_margin_end(box, 12);
  gtk_widget_set_margin_bottom(box, 12);
  gtk_box_append(GTK_BOX(box), c->history_scroll);
  gtk_box_append(GTK_BOX(box), c->entry);
  gtk_box_append(GTK_BOX(box), c->result);
  gtk_box_append(GTK_BOX(box), c->functions);
  gtk_box_append(GTK_BOX(box), keys);

  GtkWidget *header = adw_header_bar_new(), *view = adw_toolbar_view_new(), *overlay = adw_toast_overlay_new();
  c->deg = gtk_toggle_button_new_with_label("Deg");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c->deg), TRUE);
  gtk_widget_set_tooltip_text(c->deg, "Angles in degrees; off: in radians");
  gtk_widget_set_focus_on_click(c->deg, FALSE);
  g_signal_connect(c->deg, "toggled", G_CALLBACK(on_degrees), c);
  adw_header_bar_pack_start(ADW_HEADER_BAR(header), c->deg);
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), box);
  adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(overlay), view);
  adw_application_window_set_content(ADW_APPLICATION_WINDOW(c->window), overlay);
  gtk_window_present(GTK_WINDOW(c->window));
  gtk_widget_grab_focus(c->entry);
}

int main(int argc, char **argv)
{
  andesite_early_init();
  g_autoptr(AdwApplication) app = andesite_application_new("org.andesite.Calculator", G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
  return g_application_run(G_APPLICATION(app), argc, argv);
}
