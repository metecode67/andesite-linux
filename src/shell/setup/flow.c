#include "setup.h"
#include <glib/gi18n.h>
#include "resources.h"

void flow_alert(Flow *f, const char *title, const char *text)
{
	AdwDialog *d = adw_alert_dialog_new(title, text);
	adw_alert_dialog_add_response(ADW_ALERT_DIALOG(d), "ok", _("OK"));
	adw_dialog_present(d, GTK_WIDGET(f->window));
}

void flow_set_ready(Flow *f, gboolean ready) { gtk_widget_set_sensitive(f->next, ready); }

void flow_go(Flow *f, guint page)
{
	if (page >= f->n)
		return;
	const FlowPage *p = &f->pages[page];
	gboolean forward = page >= f->at;
	f->at = page;
	gtk_stack_set_transition_type(GTK_STACK(f->stack),
				      forward ? GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT : GTK_STACK_TRANSITION_TYPE_SLIDE_RIGHT);
	if (!gtk_stack_get_child_by_name(GTK_STACK(f->stack), p->id))
		gtk_stack_add_named(GTK_STACK(f->stack), p->build(f), p->id);
	gtk_label_set_text(GTK_LABEL(f->title), _(p->title));
	gtk_label_set_text(GTK_LABEL(f->lead), p->lead ? _(p->lead) : "");
	gtk_widget_set_visible(f->lead, p->lead != NULL);
	gtk_widget_set_visible(f->image, p->icon != NULL);
	if (p->icon)
		gtk_image_set_from_icon_name(GTK_IMAGE(f->image), p->icon);
	gtk_stack_set_visible_child_name(GTK_STACK(f->stack), p->id);
	gtk_button_set_label(GTK_BUTTON(f->next), p->next ? _(p->next) : _("Next"));
	gtk_widget_set_visible(f->buttons, !p->next || *p->next);
	gtk_widget_set_visible(f->back, page > 0 && !p->no_back);
	gtk_widget_remove_css_class(f->next, p->destructive ? "suggested-action" : "destructive-action");
	gtk_widget_add_css_class(f->next, p->destructive ? "destructive-action" : "suggested-action");
	guint i = 0;
	for (GtkWidget *d = gtk_widget_get_first_child(f->dots); d; d = gtk_widget_get_next_sibling(d), i++) {
		if (i <= page)
			gtk_widget_add_css_class(d, "done");
		else
			gtk_widget_remove_css_class(d, "done");
	}
	flow_set_ready(f, TRUE);
	if (p->enter)
		p->enter(f);
	/* The focus stays on the button, so nothing else tells that the page has changed. */
	g_autofree char *spoken = g_strjoin(". ", _(p->title), p->lead ? _(p->lead) : NULL, NULL);
	andesite_say(f->window, spoken);
}

void flow_next(Flow *f)
{
	const FlowPage *p = &f->pages[f->at];
	if (p->leave && !p->leave(f))
		return;
	flow_go(f, f->at + 1);
}

static void back(Flow *f)
{
	if (f->at)
		flow_go(f, f->at - 1);
}

gboolean flow_close_request(GtkWindow *w, Flow *f)
{
	/* Not while the disk is being written, and never on the first start. */
	return f->assistant || f->pages[f->at].block_close;
}

static void destroyed(GtkWidget *w, Flow *f) { g_cancellable_cancel(f->cancel); }

/* Decode the full-screen background in a worker: a slow or blocked picture
 * must not hold up flow_new() or the window map. The card stays visible on
 * the empty GtkPicture until the texture arrives. */
typedef struct {
	char *path;
	GWeakRef picture;
} BackgroundLoad;

static void background_load_free(gpointer p)
{
	BackgroundLoad *load = p;
	g_weak_ref_clear(&load->picture);
	g_free(load->path);
	g_free(load);
}

static void background_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
	BackgroundLoad *load = data;
	if (g_task_return_error_if_cancelled(task))
		return;
	g_autoptr(GError) error = NULL;
	GdkTexture *texture = gdk_texture_new_from_filename(load->path, &error);
	if (texture)
		g_task_return_pointer(task, texture, g_object_unref);
	else
		g_task_return_error(task, g_steal_pointer(&error));
}

static void background_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
	GTask *task = G_TASK(result);
	BackgroundLoad *load = g_task_get_task_data(task);
	g_autoptr(GError) error = NULL;
	g_autoptr(GdkTexture) texture = g_task_propagate_pointer(task, &error);
	g_autoptr(GObject) picture = g_weak_ref_get(&load->picture);
	if (texture && picture && GTK_IS_PICTURE(picture))
		gtk_picture_set_paintable(GTK_PICTURE(picture), GDK_PAINTABLE(texture));
}

static const char *background_path(void)
{
	const char *files[] = { g_getenv("ANDESITE_BACKGROUND"), "/usr/share/andesite/greeter/background.png" };
	for (guint i = 0; i < G_N_ELEMENTS(files); i++)
		if (files[i] && g_file_test(files[i], G_FILE_TEST_EXISTS))
			return files[i];
	return NULL;
}

static void background_start(Flow *f, GtkWidget *picture)
{
	const char *path = background_path();
	if (!path)
		return;
	BackgroundLoad *load = g_new0(BackgroundLoad, 1);
	load->path = g_strdup(path);
	g_weak_ref_init(&load->picture, G_OBJECT(picture));
	g_autoptr(GTask) task = g_task_new(NULL, f->cancel, background_loaded, NULL);
	g_task_set_task_data(task, load, background_load_free);
	g_task_run_in_thread(task, background_thread);
}

Flow *flow_new(GtkApplication *app, const FlowPage *pages, guint n, gboolean assistant)
{
	Flow *f = g_new0(Flow, 1);
	f->pages = pages, f->n = n, f->assistant = assistant;
	f->cancel = g_cancellable_new();
	f->a.language = g_strdup("en_US.UTF-8");
	f->a.scheme = g_strdup("dark"), f->a.accent = g_strdup("ember");
	f->a.style = g_settings_get_string(andesite_settings(), "desktop-style");
	f->window = GTK_WINDOW(adw_application_window_new(app));
	gtk_window_set_default_size(f->window, 880, 680);
	g_signal_connect(f->window, "close-request", G_CALLBACK(flow_close_request), f);
	g_signal_connect(f->window, "destroy", G_CALLBACK(destroyed), f);

	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	f->head = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_widget_set_margin_top(f->head, assistant ? 36 : 8);
	f->image = gtk_image_new();
	gtk_image_set_pixel_size(GTK_IMAGE(f->image), 56);
	f->title = gtk_label_new(NULL);
	gtk_widget_add_css_class(f->title, "andesite-hero");
	f->lead = gtk_label_new(NULL);
	gtk_widget_add_css_class(f->lead, "andesite-lead");
	gtk_label_set_wrap(GTK_LABEL(f->lead), TRUE);
	gtk_label_set_justify(GTK_LABEL(f->lead), GTK_JUSTIFY_CENTER);
	gtk_label_set_max_width_chars(GTK_LABEL(f->lead), 70);
	gtk_box_append(GTK_BOX(f->head), f->image);
	gtk_box_append(GTK_BOX(f->head), f->title);
	gtk_box_append(GTK_BOX(f->head), f->lead);

	f->stack = gtk_stack_new();
	gtk_widget_set_vexpand(f->stack, TRUE);
	gtk_stack_set_vhomogeneous(GTK_STACK(f->stack), TRUE);
	gtk_stack_set_hhomogeneous(GTK_STACK(f->stack), TRUE);
	GtkWidget *clamp = adw_clamp_new();
	adw_clamp_set_maximum_size(ADW_CLAMP(clamp), 560);
	adw_clamp_set_child(ADW_CLAMP(clamp), f->stack);
	gtk_widget_set_margin_top(clamp, 20);
	gtk_widget_set_margin_start(clamp, 24);
	gtk_widget_set_margin_end(clamp, 24);

	f->buttons = gtk_center_box_new();
	gtk_widget_set_margin_top(f->buttons, 18);
	gtk_widget_set_margin_bottom(f->buttons, 24);
	gtk_widget_set_margin_start(f->buttons, 28);
	gtk_widget_set_margin_end(f->buttons, 28);
	f->back = gtk_button_new_with_label(_("Back"));
	f->next = gtk_button_new_with_label("");
	gtk_widget_add_css_class(f->back, "pill");
	gtk_widget_add_css_class(f->next, "pill");
	f->dots = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	gtk_widget_set_valign(f->dots, GTK_ALIGN_CENTER);
	for (guint i = 0; i < n; i++) {
		GtkWidget *d = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		gtk_widget_add_css_class(d, "step-dot");
		gtk_box_append(GTK_BOX(f->dots), d);
	}
	gtk_center_box_set_start_widget(GTK_CENTER_BOX(f->buttons), f->back);
	gtk_center_box_set_center_widget(GTK_CENTER_BOX(f->buttons), f->dots);
	gtk_center_box_set_end_widget(GTK_CENTER_BOX(f->buttons), f->next);
	g_signal_connect_swapped(f->next, "clicked", G_CALLBACK(flow_next), f);
	g_signal_connect_swapped(f->back, "clicked", G_CALLBACK(back), f);

	if (assistant) {
		GtkWidget *over = gtk_overlay_new(), *card = box;
		GtkWidget *p = gtk_picture_new();
		gtk_picture_set_content_fit(GTK_PICTURE(p), GTK_CONTENT_FIT_COVER);
		gtk_overlay_set_child(GTK_OVERLAY(over), p);
		gtk_widget_add_css_class(card, "setup-card");
		gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
		gtk_widget_set_valign(card, GTK_ALIGN_CENTER);
		gtk_widget_set_size_request(card, 820, 660);
		gtk_overlay_add_overlay(GTK_OVERLAY(over), card);
		adw_application_window_set_content(ADW_APPLICATION_WINDOW(f->window), over);
		gtk_window_set_decorated(f->window, FALSE);
		gtk_window_fullscreen(f->window);
		background_start(f, p);
	} else {
		GtkWidget *view = adw_toolbar_view_new(), *bar = adw_header_bar_new();
		adw_header_bar_set_show_title(ADW_HEADER_BAR(bar), FALSE);
		adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), bar);
		adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), box);
		adw_application_window_set_content(ADW_APPLICATION_WINDOW(f->window), view);
	}
	gtk_box_append(GTK_BOX(box), f->head);
	gtk_box_append(GTK_BOX(box), clamp);
	gtk_box_append(GTK_BOX(box), f->buttons);
	gtk_window_set_default_widget(f->window, f->next);
	/* For screenshots and tests: start at a page. */
	const char *start = g_getenv("ANDESITE_SETUP_PAGE");
	guint at = 0;
	for (guint i = 0; start && i < n; i++)
		if (g_str_equal(pages[i].id, start))
			at = i;
	flow_go(f, at);
	return f;
}

void setup_init_style(void)
{
	g_autoptr(GtkCssProvider) css = gtk_css_provider_new();
	g_resources_register(setup_get_resource());
	gtk_css_provider_load_from_resource(css, "/org/andesite/setup/setup.css");
	gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
						   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}
