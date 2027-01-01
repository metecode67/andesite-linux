"""Quick Settings' two-way Power saver control, without a real bus or GTK."""
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
QUICK = TOP / "src/shell/shell/quick.c"

STUBS = r"""
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

/* Inert widget/bus boundaries. The real source functions below receive
 * actual GVariants and GErrors, but never a real GTK widget or bus object. */
typedef struct { gboolean visible, active, styled; char label[16]; } GtkWidget;
typedef GtkWidget GtkToggleButton;
typedef struct { GtkWidget *toggle, *icon, *title, *state; } Tile;
#define GTK_TOGGLE_BUTTON(w) (w)
#define GTK_IMAGE(w) (w)
#define GTK_LABEL(w) (w)

static GtkWidget box, toggle, icon, title, state, battery_a, battery_b;
static GtkWidget *saver_tile = &box, *battery_icon = &battery_a, *battery_label = &battery_b;
static Tile tile = { &toggle, &icon, &title, &state };
static gboolean updating, proxy_on = TRUE, reply_ok;
static const char *profile = "";
static char *power_profile;
static GVariant *profiles;
static guint calls, notifications, arrangements;
static GAsyncReadyCallback pending[2];
static gpointer pending_data[2];
static guint pending_count;
static char request[32];

static void on_saver(GtkToggleButton *, gpointer);
static void update_power(gpointer);
static Tile *tile_of(GtkWidget *w) { return &tile; }

static void gtk_widget_set_visible(GtkWidget *w, gboolean yes) { w->visible = yes; }
static gboolean gtk_toggle_button_get_active(GtkToggleButton *b) { return b->active; }
static void gtk_toggle_button_set_active(GtkToggleButton *b, gboolean yes)
{
    if (b->active == yes)
        return;
    b->active = yes;
    on_saver(b, NULL); /* model the real toggled signal */
}
static void gtk_widget_add_css_class(GtkWidget *w, const char *class) { w->styled = TRUE; }
static void gtk_widget_remove_css_class(GtkWidget *w, const char *class) { w->styled = FALSE; }
static void gtk_image_set_from_icon_name(GtkWidget *w, const char *name) {}
static void gtk_label_set_text(GtkWidget *w, const char *s) { g_strlcpy(w->label, s, sizeof w->label); }
static void andesite_describe(GtkWidget *w, const char *s) {}
static void arrange(void) { arrangements++; }
static const char *andesite_battery_icon(guint percent, const char *state) { return "unused"; }
static char *andesite_format_duration(gint64 seconds) { return g_strdup("unused"); }

static GDBusProxy *andesite_system(const char *iface)
{
    return proxy_on ? (GDBusProxy *)1 : NULL;
}
static GVariant *fake_cached(GDBusProxy *proxy, const char *name)
{
    return profiles && !strcmp(name, "Profiles") ? g_variant_ref(profiles) : NULL;
}
#define g_dbus_proxy_get_cached_property fake_cached
static gboolean andesite_get_bool(const char *iface, const char *name, gboolean fallback) { return FALSE; }
static double andesite_get_double(const char *iface, const char *name, double fallback) { return fallback; }
static gint64 andesite_get_int(const char *iface, const char *name, gint64 fallback) { return fallback; }
static char *andesite_get_string(const char *iface, const char *name, const char *fallback)
{
    return g_strdup(!strcmp(name, "Profile") ? profile : fallback);
}
static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    const char *target;
    g_assert_cmpstr(iface, ==, "Power");
    g_assert_cmpstr(method, ==, "SetProfile");
    g_assert_cmpuint(pending_count, <, 2);
    params = g_variant_ref_sink(params);
    g_variant_get(params, "(&s)", &target);
    g_strlcpy(request, target, sizeof request);
    g_variant_unref(params);
    calls++;
    pending[pending_count] = callback;
    pending_data[pending_count++] = data;
}
static GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    if (reply_ok)
        return g_variant_ref_sink(g_variant_new("()"));
    *error = g_error_new_literal(g_quark_from_static_string("fixture"), 1, "Rejected");
    return NULL;
}
static char *andesite_error_text(GError *error) { return g_strdup(error ? error->message : NULL); }
static void notify_send(const char *tag, const char *icon, const char *summary, const char *text,
                        const char *const *actions, gboolean urgent, gpointer fn, gpointer data, GDestroyNotify destroy)
{
    g_assert_cmpstr(summary, ==, "The power mode did not change");
    g_assert_cmpstr(text, ==, "Rejected");
    notifications++;
}
static void modes(const char *const *choices)
{
    g_clear_pointer(&profiles, g_variant_unref);
    if (choices)
        profiles = g_variant_ref_sink(g_variant_new_strv(choices, -1));
}
static void complete(gboolean ok)
{
    g_assert_cmpuint(pending_count, >, 0);
    GAsyncReadyCallback callback = pending[0];
    gpointer data = pending_data[0];
    g_assert_nonnull(callback);
    pending[0] = pending[1];
    pending_data[0] = pending_data[1];
    pending[1] = NULL;
    pending_data[1] = NULL;
    pending_count--;
    reply_ok = ok;
    callback(NULL, NULL, data);
}
static const char *const pair[] = {"power-saver", "balanced", NULL};
static const char *const all[] = {"power-saver", "balanced", "performance", NULL};
static const char *const perf[] = {"performance", NULL};
static const char *const saver[] = {"power-saver", NULL};
static const char *const limited[] = {"balanced", "performance", NULL};

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "failed: %s\n", #c); return 1; } } while (0)
"""

MAIN = r"""

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    const char *which = argv[1];
    if (!strcmp(which, "performance-only")) {
        profile = "performance"; modes(perf); update_power(NULL);
        CHECK(!box.visible && !toggle.active);
        gtk_toggle_button_set_active(&toggle, TRUE); /* stale event */
        CHECK(calls == 0 && !box.visible && !toggle.active && !box.styled);
    } else if (!strcmp(which, "no-balanced")) {
        profile = "power-saver"; modes(saver); update_power(NULL);
        CHECK(!box.visible && calls == 0);
    } else if (!strcmp(which, "mixed")) {
        profile = ""; modes(pair); update_power(NULL);
        CHECK(!box.visible && !toggle.active && calls == 0);
    } else if (!strcmp(which, "no-saver")) {
        profile = "balanced"; modes(limited); update_power(NULL);
        CHECK(!box.visible && !toggle.active && calls == 0);
    } else if (!strcmp(which, "malformed")) {
        profile = "balanced"; profiles = g_variant_ref_sink(g_variant_new_string("power-saver"));
        update_power(NULL);
        CHECK(!box.visible && calls == 0);
        modes(pair); proxy_on = FALSE; update_power(NULL);
        CHECK(!box.visible && calls == 0);
    } else if (!strcmp(which, "missing")) {
        profile = "balanced"; modes(NULL); update_power(NULL);
        CHECK(!box.visible && calls == 0);
    } else if (!strcmp(which, "failure-on")) {
        profile = "balanced"; modes(pair); update_power(NULL);
        CHECK(box.visible && !toggle.active && !strcmp(state.label, "Off") && calls == 0);
        gtk_toggle_button_set_active(&toggle, TRUE);
        CHECK(calls == 1 && !strcmp(request, "power-saver"));
        complete(FALSE); /* daemon state unchanged, no property notification */
        CHECK(calls == 1 && notifications == 1 && pending_count == 0);
        CHECK(box.visible && !toggle.active && !box.styled && !strcmp(state.label, "Off"));
    } else if (!strcmp(which, "failure-off")) {
        profile = "power-saver"; modes(pair); update_power(NULL);
        CHECK(box.visible && toggle.active && calls == 0);
        gtk_toggle_button_set_active(&toggle, FALSE);
        CHECK(calls == 1 && !strcmp(request, "balanced"));
        complete(FALSE);
        CHECK(calls == 1 && notifications == 1 && pending_count == 0);
        CHECK(box.visible && toggle.active && box.styled && !strcmp(state.label, "On"));
    } else if (!strcmp(which, "stale-capabilities")) {
        profile = "balanced"; modes(pair); update_power(NULL);
        CHECK(box.visible);
        modes(perf); profile = "performance"; /* queued property signal not delivered */
        gtk_toggle_button_set_active(&toggle, TRUE);
        CHECK(calls == 0 && !box.visible && !toggle.active);
    } else if (!strcmp(which, "latest-on-failure")) {
        profile = "balanced"; modes(all); update_power(NULL);
        CHECK(box.visible && !toggle.active);
        gtk_toggle_button_set_active(&toggle, TRUE);
        CHECK(calls == 1);
        profile = "performance"; /* newer authoritative slot */
        complete(FALSE);
        CHECK(calls == 1 && notifications == 1 && box.visible && !toggle.active);
    } else if (!strcmp(which, "failure-uncertain")) {
        profile = "balanced"; modes(pair); update_power(NULL);
        CHECK(box.visible && !toggle.active);
        gtk_toggle_button_set_active(&toggle, TRUE);
        CHECK(calls == 1);
        profile = ""; modes(NULL); /* daemon published uncertainty */
        complete(FALSE);
        CHECK(calls == 1 && notifications == 1 && !box.visible && !toggle.active && !box.styled);
    } else if (!strcmp(which, "rapid-reversal-on") || !strcmp(which, "rapid-reversal-off")) {
        gboolean initial = !strcmp(which, "rapid-reversal-off");
        const char *initial_mode = initial ? "power-saver" : "balanced";
        const char *other_mode = initial ? "balanced" : "power-saver";
        profile = initial_mode; modes(pair); update_power(NULL);
        CHECK(box.visible && toggle.active == initial && calls == 0);
        gtk_toggle_button_set_active(&toggle, !initial);
        CHECK(calls == 1 && pending_count == 1 && !strcmp(request, other_mode));
        /* Reverse the switch before the first request affects the cached
         * profile or returns its reply. Both user actions must be sent. */
        gtk_toggle_button_set_active(&toggle, initial);
        CHECK(calls == 2 && pending_count == 2 && !strcmp(request, initial_mode));
        profile = other_mode; update_power(NULL); complete(TRUE);
        profile = initial_mode; update_power(NULL); complete(TRUE);
        CHECK(box.visible && toggle.active == initial && box.styled == initial);
        CHECK(!strcmp(state.label, initial ? "On" : "Off") &&
              calls == 2 && notifications == 0 && pending_count == 0);
    } else if (!strcmp(which, "success")) {
        profile = "performance"; modes(all); update_power(NULL);
        CHECK(box.visible && !toggle.active && calls == 0);
        gtk_toggle_button_set_active(&toggle, TRUE);
        CHECK(calls == 1 && !strcmp(request, "power-saver"));
        complete(TRUE);
        CHECK(calls == 1 && notifications == 0);
        profile = "power-saver"; update_power(NULL);
        CHECK(box.visible && toggle.active && box.styled && !strcmp(state.label, "On") && calls == 1);
    } else { return 2; }
    g_clear_pointer(&profiles, g_variant_unref);
    return 0;
}
"""

CASES = (
    "performance-only", "no-balanced", "mixed", "no-saver", "malformed",
    "missing", "failure-on", "failure-off", "stale-capabilities",
    "latest-on-failure", "failure-uncertain", "success",
    "rapid-reversal-on", "rapid-reversal-off",
)


def source_functions(source):
    # Include the actual widget update, guard, request and completion paths.
    # Optional helpers are absent from the original code, so baseline fails
    # behavioral checks rather than merely failing to compile.
    parts = []
    for name in ("tile_set", "on_reply", "saver_available", "on_saver_reply",
                 "on_saver", "update_power"):
        match = re.search(r"^static [^\n]*\b" + name + r"\([^\n]*\)\n\{", source, re.M)
        if match is None and name in ("saver_available", "on_saver_reply"):
            continue
        if match is None:
            raise ValueError("missing " + name)
        end = source.index("\n}\n", match.start()) + 3
        parts.append(source[match.start():end])
    return "\n\n".join(parts)


class QuickPower(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs GIO development files")
        cls.tmp = tempfile.TemporaryDirectory()
        path = Path(cls.tmp.name)
        harness = path / "fixture.c"
        cls.binary = path / "fixture"
        harness.write_text(STUBS + source_functions(QUICK.read_text()) + MAIN)
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", "-Wno-unused-function",
                        "-o", str(cls.binary), str(harness), *flags],
                       check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_saver_switch(self):
        for case in CASES:
            with self.subTest(case=case):
                r = subprocess.run([str(self.binary), case], capture_output=True,
                                   text=True, timeout=5)
                self.assertEqual(r.returncode, 0, r.stderr)


if __name__ == "__main__":
    unittest.main()
