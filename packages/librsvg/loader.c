/*
 * Minimal SVG image loader for GdkPixbuf.
 *
 * The desktop's icons are simple SVG drawings.  They are rendered with the
 * embedded nanosvg headers (see nanosvg-LICENSE.txt), and <use href="#...">
 * references are expanded first so shared shapes in <defs> work.
 */
#define GDK_PIXBUF_ENABLE_BACKEND
#include <gdk-pixbuf/gdk-pixbuf-io.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-function"
#define NANOSVG_IMPLEMENTATION
#include "nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvgrast.h"
#pragma GCC diagnostic pop

#define SVG_MAX_SIZE (16u * 1024u * 1024u)
#define SVG_MAX_DIM 4096
#define SVG_MAX_USE_DEPTH 32
#define SVG_MAX_USE_EXPANSIONS 4096
#define SVG_MAX_USE_NODES 65536

static void set_error(GError **error, const char *message)
{
	if (error && !*error)
		*error = g_error_new_literal(GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_CORRUPT_IMAGE, message);
}

/* --- <use> expansion ------------------------------------------------------ */

typedef struct {
	char *name;
	char *value;
} SvgAttr;

typedef struct SvgNode SvgNode;
struct SvgNode {
	char *name;		/* NULL for text */
	char *text;
	GPtrArray *attrs;	/* SvgAttr */
	GPtrArray *children;	/* SvgNode */
};

static void svg_attr_free(SvgAttr *attr)
{
	g_free(attr->name);
	g_free(attr->value);
	g_free(attr);
}

static void svg_node_free(SvgNode *node)
{
	if (!node)
		return;
	g_free(node->name);
	g_free(node->text);
	g_ptr_array_unref(node->attrs);
	g_ptr_array_unref(node->children);
	g_free(node);
}

static SvgNode *svg_node_new(const char *name)
{
	SvgNode *node = g_new0(SvgNode, 1);
	node->name = name ? g_strdup(name) : NULL;
	node->attrs = g_ptr_array_new_with_free_func((GDestroyNotify)svg_attr_free);
	node->children = g_ptr_array_new_with_free_func((GDestroyNotify)svg_node_free);
	return node;
}

static SvgNode *svg_node_new_text(const char *text)
{
	SvgNode *node = svg_node_new(NULL);
	node->text = g_strdup(text);
	return node;
}

static void svg_node_add_attr(SvgNode *node, const char *name, const char *value)
{
	SvgAttr *attr = g_new0(SvgAttr, 1);
	attr->name = g_strdup(name);
	attr->value = g_strdup(value ? value : "");
	g_ptr_array_add(node->attrs, attr);
}

static const char *svg_node_get_attr(const SvgNode *node, const char *name)
{
	for (guint i = 0; i < node->attrs->len; i++) {
		const SvgAttr *attr = g_ptr_array_index(node->attrs, i);
		if (strcmp(attr->name, name) == 0)
			return attr->value;
	}
	return NULL;
}

static void svg_node_set_attr(SvgNode *node, const char *name, const char *value)
{
	for (guint i = 0; i < node->attrs->len; i++) {
		SvgAttr *attr = g_ptr_array_index(node->attrs, i);
		if (strcmp(attr->name, name) == 0) {
			g_free(attr->value);
			attr->value = g_strdup(value);
			return;
		}
	}
	svg_node_add_attr(node, name, value);
}

typedef struct {
	SvgNode *root;
	GPtrArray *stack;
} TreeParser;

static void tree_start_element(GMarkupParseContext *context, const char *name,
			       const char **attribute_names, const char **attribute_values,
			       gpointer user_data, GError **error)
{
	(void)context;
	TreeParser *parser = user_data;
	if (parser->stack->len >= 512) {
		g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_CORRUPT_IMAGE,
				    "SVG element nesting is too deep");
		return;
	}
	SvgNode *node = svg_node_new(name);
	for (guint i = 0; attribute_names[i]; i++)
		svg_node_add_attr(node, attribute_names[i], attribute_values[i]);
	if (parser->stack->len) {
		SvgNode *parent = g_ptr_array_index(parser->stack, parser->stack->len - 1);
		g_ptr_array_add(parent->children, node);
	} else if (!parser->root) {
		parser->root = node;
	} else {
		svg_node_free(node);
		g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_CORRUPT_IMAGE,
				    "SVG has more than one root element");
		return;
	}
	g_ptr_array_add(parser->stack, node);
}

static void tree_end_element(GMarkupParseContext *context, const char *name, gpointer user_data, GError **error)
{
	(void)context;
	(void)name;
	(void)error;
	TreeParser *parser = user_data;
	if (parser->stack->len)
		g_ptr_array_set_size(parser->stack, parser->stack->len - 1);
}

static void tree_text(GMarkupParseContext *context, const char *text, gsize len, gpointer user_data, GError **error)
{
	(void)context;
	(void)error;
	TreeParser *parser = user_data;
	if (!parser->stack->len || len == 0)
		return;
	SvgNode *parent = g_ptr_array_index(parser->stack, parser->stack->len - 1);
	char *copy = g_strndup(text, len);
	g_ptr_array_add(parent->children, svg_node_new_text(copy));
	g_free(copy);
}

static gboolean is_href_attr(const char *name)
{
	return strcmp(name, "href") == 0 || g_str_has_suffix(name, ":href");
}

static const char *svg_node_href(const SvgNode *node)
{
	for (guint i = 0; i < node->attrs->len; i++) {
		const SvgAttr *attr = g_ptr_array_index(node->attrs, i);
		if (is_href_attr(attr->name))
			return attr->value;
	}
	return NULL;
}

static void collect_ids(SvgNode *node, GHashTable *ids)
{
	if (!node || !node->name)
		return;
	const char *id = svg_node_get_attr(node, "id");
	if (id && *id && !g_hash_table_contains(ids, id))
		g_hash_table_insert(ids, (gpointer)id, node);
	for (guint i = 0; i < node->children->len; i++)
		collect_ids(g_ptr_array_index(node->children, i), ids);
}

typedef struct {
	GHashTable *ids;
	guint expansions;
	guint nodes;
	gboolean failed;
	GError **error;
} UseContext;

static SvgNode *clone_node(SvgNode *node, UseContext *ctx, guint depth);

static gboolean use_error(UseContext *ctx, const char *message)
{
	if (!ctx->failed)
		set_error(ctx->error, message);
	ctx->failed = TRUE;
	return FALSE;
}

static SvgNode *clone_use(SvgNode *node, UseContext *ctx, guint depth)
{
	if (depth >= SVG_MAX_USE_DEPTH) {
		use_error(ctx, "SVG <use> references are nested too deeply");
		return NULL;
	}
	if (ctx->expansions >= SVG_MAX_USE_EXPANSIONS) {
		use_error(ctx, "SVG has too many <use> references");
		return NULL;
	}
	const char *href = svg_node_href(node);
	if (!href || href[0] != '#')
		return NULL;
	SvgNode *target = g_hash_table_lookup(ctx->ids, href + 1);
	if (!target)
		return NULL;
	ctx->expansions++;
	SvgNode *wrapper = svg_node_new("g");
	if (++ctx->nodes > SVG_MAX_USE_NODES) {
		use_error(ctx, "SVG expansion is too large");
		svg_node_free(wrapper);
		return NULL;
	}
	for (guint i = 0; i < node->attrs->len; i++) {
		const SvgAttr *attr = g_ptr_array_index(node->attrs, i);
		if (is_href_attr(attr->name) || strcmp(attr->name, "id") == 0 ||
		    strcmp(attr->name, "x") == 0 || strcmp(attr->name, "y") == 0)
			continue;
		svg_node_add_attr(wrapper, attr->name, attr->value);
	}
	const char *xs = svg_node_get_attr(node, "x");
	const char *ys = svg_node_get_attr(node, "y");
	double x = xs ? g_ascii_strtod(xs, NULL) : 0;
	double y = ys ? g_ascii_strtod(ys, NULL) : 0;
	if (isfinite(x) && isfinite(y) && (x != 0 || y != 0)) {
		char *translate = g_strdup_printf("translate(%.6g %.6g)", x, y);
		const char *transform = svg_node_get_attr(node, "transform");
		if (transform) {
			char *combined = g_strdup_printf("%s %s", translate, transform);
			svg_node_set_attr(wrapper, "transform", combined);
			g_free(combined);
		} else {
			svg_node_set_attr(wrapper, "transform", translate);
		}
		g_free(translate);
	}
	SvgNode *content = clone_node(target, ctx, depth + 1);
	if (ctx->failed) {
		svg_node_free(wrapper);
		return NULL;
	}
	if (content)
		g_ptr_array_add(wrapper->children, content);
	return wrapper;
}

static SvgNode *clone_node(SvgNode *node, UseContext *ctx, guint depth)
{
	if (ctx->failed)
		return NULL;
	if (++ctx->nodes > SVG_MAX_USE_NODES) {
		use_error(ctx, "SVG expansion is too large");
		return NULL;
	}
	if (!node->name)
		return svg_node_new_text(node->text);
	if (strcmp(node->name, "use") == 0)
		return clone_use(node, ctx, depth);
	SvgNode *copy = svg_node_new(node->name);
	for (guint i = 0; i < node->attrs->len; i++) {
		const SvgAttr *attr = g_ptr_array_index(node->attrs, i);
		svg_node_add_attr(copy, attr->name, attr->value);
	}
	for (guint i = 0; i < node->children->len; i++) {
		SvgNode *child = clone_node(g_ptr_array_index(node->children, i), ctx, depth);
		if (ctx->failed) {
			svg_node_free(copy);
			return NULL;
		}
		if (child)
			g_ptr_array_add(copy->children, child);
	}
	return copy;
}

static void serialize_node(SvgNode *node, GString *out)
{
	if (!node->name) {
		char *escaped = g_markup_escape_text(node->text, -1);
		g_string_append(out, escaped);
		g_free(escaped);
		return;
	}
	g_string_append_c(out, '<');
	g_string_append(out, node->name);
	for (guint i = 0; i < node->attrs->len; i++) {
		const SvgAttr *attr = g_ptr_array_index(node->attrs, i);
		char *escaped = g_markup_escape_text(attr->value, -1);
		g_string_append_c(out, ' ');
		g_string_append(out, attr->name);
		g_string_append(out, "=\"");
		g_string_append(out, escaped);
		g_string_append_c(out, '"');
		g_free(escaped);
	}
	if (node->children->len == 0) {
		g_string_append(out, "/>");
		return;
	}
	g_string_append_c(out, '>');
	for (guint i = 0; i < node->children->len; i++)
		serialize_node(g_ptr_array_index(node->children, i), out);
	g_string_append(out, "</");
	g_string_append(out, node->name);
	g_string_append_c(out, '>');
}

static void propagate_markup_error(GError **error, GError *markup_error)
{
	if (!markup_error)
		return;
	if (error) {
		if (markup_error->domain == GDK_PIXBUF_ERROR) {
			g_propagate_error(error, markup_error);
			return;
		}
		g_set_error(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_CORRUPT_IMAGE,
			    "Invalid SVG XML: %s", markup_error->message);
	}
	g_error_free(markup_error);
}

static char *expand_uses(const char *data, gsize len, GError **error)
{
	TreeParser parser = {0};
	parser.stack = g_ptr_array_new();
	GError *parse_error = NULL;
	const GMarkupParser callbacks = {
		.start_element = tree_start_element,
		.end_element = tree_end_element,
		.text = tree_text,
	};
	GMarkupParseContext *context = g_markup_parse_context_new(&callbacks,
								  G_MARKUP_TREAT_CDATA_AS_TEXT,
								  &parser, NULL);
	gboolean ok = g_markup_parse_context_parse(context, data, len, &parse_error) &&
		      g_markup_parse_context_end_parse(context, &parse_error);
	g_markup_parse_context_free(context);
	g_ptr_array_unref(parser.stack);
	if (!ok || parse_error) {
		propagate_markup_error(error, parse_error);
		svg_node_free(parser.root);
		return NULL;
	}
	if (!parser.root) {
		set_error(error, "SVG has no root element");
		return NULL;
	}
	GHashTable *ids = g_hash_table_new(g_str_hash, g_str_equal);
	collect_ids(parser.root, ids);
	UseContext use = { .ids = ids, .error = error };
	SvgNode *expanded = clone_node(parser.root, &use, 0);
	g_hash_table_destroy(ids);
	svg_node_free(parser.root);
	if (use.failed || !expanded) {
		if (!use.failed)
			set_error(error, "Invalid SVG <use> reference");
		svg_node_free(expanded);
		return NULL;
	}
	GString *out = g_string_new(NULL);
	serialize_node(expanded, out);
	svg_node_free(expanded);
	if (out->len > SVG_MAX_SIZE) {
		g_string_free(out, TRUE);
		set_error(error, "Expanded SVG image is too large");
		return NULL;
	}
	return g_string_free(out, FALSE);
}

static char *prepare_svg(const char *data, gsize len, GError **error)
{
	if (len == 0) {
		set_error(error, "Empty SVG image");
		return NULL;
	}
	if (memchr(data, '\0', len)) {
		set_error(error, "SVG image contains a null byte");
		return NULL;
	}
	char *text = g_strndup(data, len);
	if (!strstr(text, "<use"))
		return text;
	char *expanded = expand_uses(text, len, error);
	g_free(text);
	return expanded;
}

/* --- rendering ------------------------------------------------------------ */

static GdkPixbuf *render_svg(const char *data, gsize len, GdkPixbufModuleSizeFunc size_func,
			     gpointer user_data, gboolean *aborted, GError **error)
{
	if (aborted)
		*aborted = FALSE;
	char *svg = prepare_svg(data, len, error);
	if (!svg)
		return NULL;
	NSVGimage *image = nsvgParse(svg, "px", 96);
	g_free(svg);
	if (!image || !isfinite(image->width) || !isfinite(image->height) ||
	    image->width <= 0 || image->height <= 0) {
		if (image)
			nsvgDelete(image);
		set_error(error, "Invalid SVG image");
		return NULL;
	}
	if (image->width > 100000 || image->height > 100000) {
		nsvgDelete(image);
		set_error(error, "SVG image is too large");
		return NULL;
	}
	int natural_w = MAX(1, (int)ceilf(image->width));
	int natural_h = MAX(1, (int)ceilf(image->height));
	int width = natural_w, height = natural_h;
	if (size_func) {
		gint want_w = width, want_h = height;
		size_func(&want_w, &want_h, user_data);
		if (want_w == 0 || want_h == 0) {
			nsvgDelete(image);
			if (aborted)
				*aborted = TRUE;
			return NULL;
		}
		if (want_w < 0 && want_h < 0) {
			width = natural_w;
			height = natural_h;
		} else if (want_w < 0) {
			height = want_h;
			width = (int)lround((double)natural_w * height / natural_h);
		} else if (want_h < 0) {
			width = want_w;
			height = (int)lround((double)natural_h * width / natural_w);
		} else {
			width = want_w;
			height = want_h;
		}
		width = MAX(width, 1);
		height = MAX(height, 1);
	}
	if (width > SVG_MAX_DIM || height > SVG_MAX_DIM) {
		nsvgDelete(image);
		set_error(error, "Requested SVG size is too large");
		return NULL;
	}
	GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, width, height);
	if (!pixbuf) {
		nsvgDelete(image);
		set_error(error, "Not enough memory for SVG image");
		return NULL;
	}
	guchar *pixels = gdk_pixbuf_get_pixels(pixbuf);
	int stride = gdk_pixbuf_get_rowstride(pixbuf);
	NSVGrasterizer *rasterizer = nsvgCreateRasterizer();
	if (!rasterizer) {
		g_object_unref(pixbuf);
		nsvgDelete(image);
		set_error(error, "Not enough memory for SVG renderer");
		return NULL;
	}
	double scale = MIN((double)width / image->width, (double)height / image->height);
	double tx = (width - image->width * scale) / 2.0;
	double ty = (height - image->height * scale) / 2.0;
	nsvgRasterize(rasterizer, image, (float)tx, (float)ty, (float)scale,
		      pixels, width, height, stride);
	nsvgDeleteRasterizer(rasterizer);
	nsvgDelete(image);
	/* GdkPixbuf stores premultiplied alpha; nanosvg outputs straight RGBA. */
	for (int y = 0; y < height; y++) {
		guchar *row = pixels + (gsize)y * stride;
		for (int x = 0; x < width; x++) {
			guchar *p = row + x * 4;
			unsigned alpha = p[3];
			p[0] = (guchar)((p[0] * alpha + 127) / 255);
			p[1] = (guchar)((p[1] * alpha + 127) / 255);
			p[2] = (guchar)((p[2] * alpha + 127) / 255);
		}
	}
	return pixbuf;
}

static char *read_stream(FILE *f, gsize *length, GError **error)
{
	gsize cap = 8192, len = 0;
	char *buf = g_try_malloc(cap + 1);
	if (!buf) {
		set_error(error, "Not enough memory for SVG image");
		return NULL;
	}
	for (;;) {
		if (len == cap) {
			if (cap >= SVG_MAX_SIZE) {
				g_free(buf);
				set_error(error, "SVG image is too large");
				return NULL;
			}
			cap = MIN(cap * 2, SVG_MAX_SIZE);
			char *grown = g_try_realloc(buf, cap + 1);
			if (!grown) {
				g_free(buf);
				set_error(error, "Not enough memory for SVG image");
				return NULL;
			}
			buf = grown;
		}
		size_t n = fread(buf + len, 1, cap - len, f);
		len += n;
		if (n == 0) {
			if (ferror(f)) {
				g_free(buf);
				set_error(error, "Could not read SVG image");
				return NULL;
			}
			break;
		}
	}
	buf[len] = 0;
	*length = len;
	return buf;
}

static GdkPixbuf *svg_load(FILE *f, GError **error)
{
	gsize len = 0;
	char *data = read_stream(f, &len, error);
	if (!data)
		return NULL;
	GdkPixbuf *pixbuf = render_svg(data, len, NULL, NULL, NULL, error);
	g_free(data);
	return pixbuf;
}

typedef struct {
	char *data;
	gsize len, cap;
	GdkPixbufModuleSizeFunc size_func;
	GdkPixbufModulePreparedFunc prepared_func;
	GdkPixbufModuleUpdatedFunc updated_func;
	gpointer user_data;
	gboolean failed;
} SvgContext;

static gpointer svg_begin_load(GdkPixbufModuleSizeFunc size_func,
			       GdkPixbufModulePreparedFunc prepared_func,
			       GdkPixbufModuleUpdatedFunc updated_func,
			       gpointer user_data, GError **error)
{
	(void)error;
	SvgContext *ctx = g_new0(SvgContext, 1);
	ctx->size_func = size_func;
	ctx->prepared_func = prepared_func;
	ctx->updated_func = updated_func;
	ctx->user_data = user_data;
	return ctx;
}

static gboolean svg_load_increment(gpointer context, const guchar *buf, guint size, GError **error)
{
	SvgContext *ctx = context;
	if (ctx->failed)
		return FALSE;
	if (size == 0)
		return TRUE;
	if (size > SVG_MAX_SIZE - ctx->len) {
		ctx->failed = TRUE;
		set_error(error, "SVG image is too large");
		return FALSE;
	}
	gsize needed = ctx->len + size;
	if (needed > ctx->cap) {
		gsize cap = ctx->cap ? ctx->cap : 8192;
		while (cap < needed)
			cap = MIN(cap * 2, SVG_MAX_SIZE);
		char *grown = g_try_realloc(ctx->data, cap + 1);
		if (!grown) {
			ctx->failed = TRUE;
			set_error(error, "Not enough memory for SVG image");
			return FALSE;
		}
		ctx->data = grown;
		ctx->cap = cap;
	}
	memcpy(ctx->data + ctx->len, buf, size);
	ctx->len += size;
	ctx->data[ctx->len] = 0;
	return TRUE;
}

static gboolean svg_stop_load(gpointer context, GError **error)
{
	SvgContext *ctx = context;
	if (ctx->failed) {
		g_free(ctx->data);
		g_free(ctx);
		return FALSE;
	}
	if (!ctx->data || ctx->len == 0) {
		set_error(error, "Empty SVG image");
		g_free(ctx->data);
		g_free(ctx);
		return FALSE;
	}
	gboolean aborted = FALSE;
	GdkPixbuf *pixbuf = render_svg(ctx->data, ctx->len, ctx->size_func,
				       ctx->user_data, &aborted, error);
	GdkPixbufModulePreparedFunc prepared = ctx->prepared_func;
	GdkPixbufModuleUpdatedFunc updated = ctx->updated_func;
	gpointer user_data = ctx->user_data;
	g_free(ctx->data);
	g_free(ctx);
	if (!pixbuf)
		return aborted;
	if (prepared)
		prepared(pixbuf, NULL, user_data);
	if (updated)
		updated(pixbuf, 0, 0, gdk_pixbuf_get_width(pixbuf),
			gdk_pixbuf_get_height(pixbuf), user_data);
	g_object_unref(pixbuf);
	return TRUE;
}

static GdkPixbufModulePattern svg_patterns[] = {
	{ "<?xml", "     ", 80 },
	{ "<svg", "    ", 100 },
	{ "<!--", "    ", 60 },
	{ NULL, NULL, 0 },
};

G_MODULE_EXPORT void fill_vtable(GdkPixbufModule *module)
{
	module->load = svg_load;
	module->begin_load = svg_begin_load;
	module->load_increment = svg_load_increment;
	module->stop_load = svg_stop_load;
}

G_MODULE_EXPORT void fill_info(GdkPixbufFormat *info)
{
	static gchar *mime_types[] = {
		"image/svg+xml", "image/svg", "image/svg-xml", NULL
	};
	static gchar *extensions[] = { "svg", NULL };
	info->name = "svg";
	info->signature = svg_patterns;
	info->domain = "svg";
	info->description = "Scalable Vector Graphics";
	info->mime_types = mime_types;
	info->extensions = extensions;
	info->flags = GDK_PIXBUF_FORMAT_SCALABLE | GDK_PIXBUF_FORMAT_THREADSAFE;
	info->license = "Zlib AND MIT";
}
