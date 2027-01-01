#include <curses.h>
#include <form.h>
#include <menu.h>
#include <panel.h>
#include <term.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
	int err = 0;
	if (setupterm("dumb", 1, &err) != OK || err != 1 ||
	    tigetnum("cols") != 80)
		return 1;
	del_curterm(cur_term);
	FILE *in = tmpfile(), *out = tmpfile();
	if (!in || !out)
		return 2;
	SCREEN *screen = newterm("dumb", out, in);
	if (!screen)
		return 3;
	WINDOW *win = newwin(1, 2, 0, 0);
	PANEL *panel = win ? new_panel(win) : NULL;
	FIELD *field = new_field(1, 2, 0, 0, 0, 0);
	ITEM *item = new_item("a", "b");
	FIELD *fields[] = {field, NULL};
	ITEM *items[] = {item, NULL};
	FORM *form = field ? new_form(fields) : NULL;
	MENU *menu = item ? new_menu(items) : NULL;
	int result = !panel || !form || !menu ||
	    strcmp(item_name(item), "a") || panel_window(panel) != win;
	if (menu) free_menu(menu);
	if (item) free_item(item);
	if (form) free_form(form);
	if (field) free_field(field);
	if (panel) del_panel(panel);
	if (win) delwin(win);
	endwin();
	delscreen(screen);
	fclose(out);
	fclose(in);
	return result;
}
