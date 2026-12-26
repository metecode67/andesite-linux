#include <gio/gio.h>
char *address_from_input(const char *text, const char *search);
char *address_for_display(const char *uri);
gboolean address_is_web(const char *uri);
char *address_file_name(const char *suggested);

int main(void)
{
#define S "https://s/?q=%s&x=1"
#define Q(q) "https://s/?q=" q "&x=1"
    static const char *const input[][2] = {
        { "example.org", "https://example.org" }, { " example.org/a?b ", "https://example.org/a?b" }, { "http://x.y/", "http://x.y/" },
        { "localhost:8000/x", "http://localhost:8000/x" }, { "192.168.1.1", "http://192.168.1.1" }, { "[::1]:80", "http://[::1]:80" },
        { "nas:8080", "https://nas:8080" }, { "3.14", Q("3.14") }, { "hello", Q("hello") }, { "node.js tutorial", Q("node.js%20tutorial") },
        { "a&b=c", Q("a%26b%3Dc") }, { "javascript:alert(1)", Q("javascript%3Aalert%281%29") }, { "me@example.org", Q("me%40example.org") },
        { "about:blank", "about:blank" }, { "münchen.de", "https://münchen.de" }, { "what is example.org", Q("what%20is%20example.org") },
        { "1.2.3.4.5", Q("1.2.3.4.5") }, { "..", Q("..") }, { "HTTPS://A.B/", "HTTPS://A.B/" } };
    for (gsize i = 0; i < G_N_ELEMENTS(input); i++) {
        g_autofree char *r = address_from_input(input[i][0], S);
        g_assert_cmpstr(r, ==, input[i][1]);
    }
    g_assert_null(address_from_input("  ", S));
    static const char *const shown[][2] = {
        { "https://example.org/", "example.org" }, { "https://example.org/a/", "example.org/a/" }, { "http://example.org/", "http://example.org/" },
        { "https://e.org/%C3%BC", "e.org/ü" }, { "https://e.org/a%20b", "e.org/a%20b" }, { "https://e.org/%E2%80%AE", "e.org/%E2%80%AE" },
        { "https://e.org/%2Fx", "e.org/%2Fx" }, { "about:blank", "" } };
    for (gsize i = 0; i < G_N_ELEMENTS(shown); i++) {
        g_autofree char *r = address_for_display(shown[i][0]);
        g_assert_cmpstr(r, ==, shown[i][1]);
    }
    static const char *const names[][2] = {
        { "a.pdf", "a.pdf" }, { "../../etc/passwd", "passwd" }, { ".bashrc", "bashrc" }, { "", "download" }, { "a\nb", "a_b" }, { "..", "download" }, { "x/", "download" } };
    for (gsize i = 0; i < G_N_ELEMENTS(names); i++) {
        g_autofree char *r = address_file_name(names[i][0]);
        g_assert_cmpstr(r, ==, names[i][1]);
    }
    g_assert_true(address_is_web("https://a"));
    g_assert_false(address_is_web("mailto:a@b"));
    g_assert_false(address_is_web("javascript:1"));
    return 0;
}
