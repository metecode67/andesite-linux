/* andesite-welcome: the first window of the live session. */
#include "setup.h"
#include <glib/gi18n.h>

static void try_it(GtkButton *b, GtkWindow *w) { gtk_window_destroy(w); }

static gboolean focus_try_it(gpointer data)
{
	GtkWidget *button = data;
	GtkRoot *root = gtk_widget_get_root(button);
	if (root && GTK_IS_WINDOW(root) && gtk_widget_grab_focus(button))
		gtk_window_set_focus_visible(GTK_WINDOW(root), TRUE);
	return G_SOURCE_REMOVE;
}

static void mapped(GtkWindow *w, GtkWidget *button)
{
	/* Wait until the window is mapped and the card is focusable. */
	g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, focus_try_it, g_object_ref(button), g_object_unref);
}

static void install(GtkButton *b, GtkWindow *w)
{
	if (andesite_launch("org.andesite.Installer.desktop", NULL))
		gtk_window_destroy(w);
	else
		andesite_toast(GTK_WIDGET(b), _("The installer is missing"));
}

static GtkWidget *card(const char *icon, const char *title, const char *text, GCallback cb, GtkWindow *w)
{
	GtkWidget *b = gtk_button_new(), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *i = gtk_image_new_from_icon_name(icon);
	GtkWidget *t = gtk_label_new(title), *d = gtk_label_new(text);
	gtk_image_set_pixel_size(GTK_IMAGE(i), 44);
	gtk_widget_add_css_class(t, "title-2");
	gtk_label_set_wrap(GTK_LABEL(d), TRUE);
	gtk_label_set_justify(GTK_LABEL(d), GTK_JUSTIFY_CENTER);
	gtk_label_set_max_width_chars(GTK_LABEL(d), 26);
	gtk_label_set_width_chars(GTK_LABEL(d), 26);
	gtk_widget_add_css_class(d, "dim-label");
	gtk_box_append(GTK_BOX(v), i);
	gtk_box_append(GTK_BOX(v), t);
	gtk_box_append(GTK_BOX(v), d);
	gtk_button_set_child(GTK_BUTTON(b), v);
	gtk_widget_add_css_class(b, "card");
	gtk_widget_add_css_class(b, "welcome-card");
	g_signal_connect(b, "clicked", cb, w);
	return b;
}

static void activate(GApplication *app, gpointer data)
{
	GtkWindow *w = gtk_application_get_active_window(GTK_APPLICATION(app));
	if (w) {
		gtk_window_present(w);
		return;
	}
	setup_init_style();
	w = GTK_WINDOW(adw_application_window_new(GTK_APPLICATION(app)));
	gtk_window_set_title(w, _("Welcome"));
	gtk_window_set_default_size(w, 760, 560);
	gtk_window_set_resizable(w, FALSE);
	GtkWidget *view = adw_toolbar_view_new(), *bar = adw_header_bar_new(), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	adw_header_bar_set_show_title(ADW_HEADER_BAR(bar), FALSE);
	GtkWidget *logo = gtk_image_new_from_icon_name("andesite-logo"), *t = gtk_label_new(_("Welcome to Andesite"));
	GtkWidget *l = gtk_label_new(_("Look around first, or put it on this computer right away."));
	GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 20);
	gtk_image_set_pixel_size(GTK_IMAGE(logo), 112);
	gtk_widget_add_css_class(t, "andesite-hero");
	gtk_widget_add_css_class(l, "andesite-lead");
	gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_top(row, 26);
	GtkWidget *try_card = card("applications-graphics-symbolic", _("Try it"),
				   _("Nothing on this computer is changed. Your work is gone after a restart."), G_CALLBACK(try_it), w);
	gtk_box_append(GTK_BOX(row), try_card);
	gtk_box_append(GTK_BOX(row), card("drive-harddisk-symbolic", _("Install"),
					  _("A few questions, a few minutes. It needs no internet connection."), G_CALLBACK(install), w));
	gtk_box_append(GTK_BOX(box), logo);
	gtk_box_append(GTK_BOX(box), t);
	gtk_box_append(GTK_BOX(box), l);
	gtk_box_append(GTK_BOX(box), row);
	gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_bottom(box, 36);
	GtkWidget *toasts = adw_toast_overlay_new();
	adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toasts), box);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), bar);
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), toasts);
	adw_application_window_set_content(ADW_APPLICATION_WINDOW(w), view);
	gtk_window_set_default_widget(w, try_card);
	g_signal_connect(w, "map", G_CALLBACK(mapped), try_card);
	gtk_window_present(w);
}

int main(int argc, char **argv)
{
	/* The autostart entry is there on every system; only the live one is greeted. */
	if (!g_file_test("/etc/andesite/live", G_FILE_TEST_EXISTS) && !g_getenv("ANDESITE_WELCOME"))
		return 0;
	g_autoptr(AdwApplication) app = andesite_application_new("org.andesite.Welcome", G_APPLICATION_DEFAULT_FLAGS);
	g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
	return g_application_run(G_APPLICATION(app), argc, argv);
}
