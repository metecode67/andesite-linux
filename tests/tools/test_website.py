"""Check the static website against docs/website.md.

The page must stay one HTML file with local assets only: no scripts, no
external resource URLs, every local reference present, pictures paired in
dark/light AVIF and WebP with dimensions, alt text and lazy loading below the
hero, a 1200x630 JPEG social preview, and small first-screen/full-page bytes.
"""
from html.parser import HTMLParser
from pathlib import Path
import posixpath
import re
import unittest


TOP = Path(__file__).resolve().parents[2]
SITE = TOP / "site"
SITE_URL = "https://metecode67.github.io/andesite-linux/"
FIRST_SCREEN_BUDGET = 75_000
FULL_PAGE_BUDGET = 250_000
VOID = {
    "area", "base", "br", "col", "embed", "hr", "img", "input", "link",
    "meta", "param", "source", "track", "wbr",
}
SOF_MARKERS = {
    0xC0, 0xC1, 0xC2, 0xC3, 0xC5, 0xC6, 0xC7,
    0xC9, 0xCA, 0xCB, 0xCD, 0xCE, 0xCF,
}
RESOURCE_TAGS = {"img", "source", "iframe", "embed", "object", "audio", "video", "track", "input"}
CSS_URL = re.compile(r"""url\(\s*(?:"([^"]*)"|'([^']*)'|([^)\s"']+))\s*\)""", re.I)
CSS_IMPORT = re.compile(r"""@import\s+(?:url\(\s*)?(?:"([^"]*)"|'([^']*)'|([^)\s;]+))""", re.I)


class Node:
    __slots__ = ("tag", "attrs", "children", "parent", "order", "text")

    def __init__(self, tag, attrs, parent, order):
        self.tag = tag
        self.attrs = attrs
        self.children = []
        self.parent = parent
        self.order = order
        self.text = ""


class PageParser(HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.root = Node("#document", {}, None, 0)
        self.stack = [self.root]
        self.order = 0

    def _attrs(self, attrs):
        return {name.lower(): (value if value is not None else "")
                for name, value in attrs}

    def handle_starttag(self, tag, attrs):
        self.order += 1
        node = Node(tag.lower(), self._attrs(attrs), self.stack[-1], self.order)
        self.stack[-1].children.append(node)
        if node.tag not in VOID:
            self.stack.append(node)

    def handle_startendtag(self, tag, attrs):
        self.order += 1
        node = Node(tag.lower(), self._attrs(attrs), self.stack[-1], self.order)
        self.stack[-1].children.append(node)

    def handle_endtag(self, tag):
        tag = tag.lower()
        if tag in VOID:
            return
        for i in range(len(self.stack) - 1, 0, -1):
            if self.stack[i].tag == tag:
                del self.stack[i:]
                return

    def handle_data(self, data):
        self.stack[-1].text += data


def walk(node):
    for child in node.children:
        yield child
        yield from walk(child)


def has_scheme_or_network(url):
    return bool(re.match(r"^(?:[A-Za-z][A-Za-z0-9+.-]*:|//)", url.strip()))


def parse_srcset(value):
    candidates = []
    for part in value.split(","):
        part = part.strip()
        if not part:
            continue
        fields = part.split()
        url = fields[0]
        descriptor = " ".join(fields[1:])
        if descriptor and not re.fullmatch(r"(?:\d+w|\d+(?:\.\d+)?x)", descriptor):
            raise AssertionError(f"bad srcset descriptor {descriptor!r} in {value!r}")
        if descriptor.endswith("w") and int(descriptor[:-1]) <= 0:
            raise AssertionError(f"bad srcset width in {value!r}")
        candidates.append((url, descriptor))
    if not candidates:
        raise AssertionError(f"empty srcset {value!r}")
    return candidates


def resolve_local(site, url):
    url = url.strip()
    if not url:
        raise AssertionError("empty local reference")
    if has_scheme_or_network(url):
        raise AssertionError(f"external or scheme URL where a local file is required: {url}")
    if url.startswith("/"):
        raise AssertionError(f"root-relative URL does not stay under site/: {url}")
    path = url.split("#", 1)[0].split("?", 1)[0]
    if not path:
        raise AssertionError(f"missing file in reference: {url}")
    candidate = (site / path).resolve()
    if not candidate.is_relative_to(site.resolve()):
        raise AssertionError(f"reference escapes site/: {url}")
    if not candidate.is_file():
        raise AssertionError(f"missing local file: {url}")
    return candidate


def relative_to_site(site, path):
    return path.resolve().relative_to(site.resolve()).as_posix()


def css_urls(text):
    return [next(group for group in match.groups() if group is not None)
            for match in CSS_URL.finditer(text)]


def css_imports(text):
    return [next(group for group in match.groups() if group is not None)
            for match in CSS_IMPORT.finditer(text)]


def jpeg_dimensions(data):
    if data[:2] != b"\xff\xd8":
        raise AssertionError("not a JPEG (missing SOI marker)")
    i = 2
    while i < len(data):
        if data[i] != 0xFF:
            raise AssertionError(f"invalid JPEG marker at byte {i}")
        while i < len(data) and data[i] == 0xFF:
            i += 1
        if i >= len(data):
            break
        marker = data[i]
        i += 1
        if marker in (0xD8, 0xD9) or marker == 0x01 or 0xD0 <= marker <= 0xD7:
            continue
        if i + 2 > len(data):
            raise AssertionError("truncated JPEG segment")
        length = int.from_bytes(data[i:i + 2], "big")
        if length < 2 or i + length > len(data):
            raise AssertionError("invalid JPEG segment length")
        if marker in SOF_MARKERS:
            if length < 7:
                raise AssertionError("truncated JPEG frame header")
            height = int.from_bytes(data[i + 3:i + 5], "big")
            width = int.from_bytes(data[i + 5:i + 7], "big")
            return width, height
        if marker == 0xDA:  # Start of scan before any frame header
            break
        i += length
    raise AssertionError("JPEG has no frame dimensions")


class WebsiteTests(unittest.TestCase):
    def setUp(self):
        self.site = SITE
        self.index = self.site / "index.html"
        self.assertTrue(self.index.is_file(), f"missing {self.index}")
        parser = PageParser()
        parser.feed(self.index.read_text(encoding="utf-8"))
        parser.close()
        self.root = parser.root
        self.nodes = list(walk(self.root))
        self.ids = {node.attrs["id"] for node in self.nodes if "id" in node.attrs}
        self.hero = next((node for node in self.nodes
                          if "hero" in node.attrs.get("class", "").split()), None)
        self.assertIsNotNone(self.hero, "no hero section (class=\"hero\")")

    def hero_nodes(self):
        return [self.hero, *walk(self.hero)]

    def hero_end_order(self):
        return max(node.order for node in self.hero_nodes())

    def test_no_scripts_or_event_handlers(self):
        for node in self.nodes:
            self.assertNotEqual(node.tag, "script", "site/ must not contain script elements")
            for attr in node.attrs:
                self.assertFalse(attr.startswith("on") and len(attr) > 2,
                                 f"<{node.tag}> has event handler {attr}")

    def test_no_external_resource_urls(self):
        for node in self.nodes:
            tag = node.tag
            if tag == "link":
                rel = set(node.attrs.get("rel", "").lower().split())
                href = node.attrs.get("href", "")
                if "canonical" in rel:
                    self.assertEqual(href.strip(), SITE_URL, f"unexpected canonical URL {href!r}")
                else:
                    self.assertFalse(has_scheme_or_network(href),
                                     f"external <link> resource {href!r}")
                    self.assertFalse(href.startswith("//"), f"network <link> resource {href!r}")
            if tag in RESOURCE_TAGS:
                for attr in ("src", "poster", "data"):
                    value = node.attrs.get(attr)
                    if value is not None:
                        self.assertFalse(has_scheme_or_network(value),
                                         f"external <{tag} {attr}> URL {value!r}")
                        self.assertFalse(value.startswith("//"),
                                         f"network <{tag} {attr}> URL {value!r}")
                srcset = node.attrs.get("srcset")
                if srcset is not None:
                    for url, _ in parse_srcset(srcset):
                        self.assertFalse(has_scheme_or_network(url),
                                         f"external srcset URL {url!r}")
            if tag == "style":
                for url in css_urls(node.text) + css_imports(node.text):
                    self.assertFalse(has_scheme_or_network(url),
                                     f"external CSS URL {url!r}")
            if tag == "a":
                href = node.attrs.get("href", "").strip()
                self.assertFalse(href.lower().startswith("javascript:"),
                                 f"javascript link {href!r}")
            for url in css_urls(node.attrs.get("style", "")):
                self.assertFalse(has_scheme_or_network(url),
                                 f"external inline style URL {url!r}")

    def test_every_local_reference_exists(self):
        checked = []
        for node in self.nodes:
            if node.tag in ("img", "source"):
                if "src" in node.attrs:
                    checked.append((f"<{node.tag} src>", node.attrs["src"]))
                if "srcset" in node.attrs:
                    for url, _ in parse_srcset(node.attrs["srcset"]):
                        checked.append((f"<{node.tag} srcset>", url))
            if node.tag == "link":
                rel = set(node.attrs.get("rel", "").lower().split())
                if "canonical" not in rel and "href" in node.attrs:
                    checked.append(("<link href>", node.attrs["href"]))
            if node.tag == "a":
                href = node.attrs.get("href", "").strip()
                if href.startswith("#"):
                    self.assertIn(href[1:], self.ids, f"broken local anchor {href!r}")
                elif has_scheme_or_network(href):
                    continue
                elif href:
                    checked.append(("<a href>", href))
            if node.tag == "style":
                for url in css_urls(node.text) + css_imports(node.text):
                    checked.append(("<style> URL", url))
            for url in css_urls(node.attrs.get("style", "")):
                checked.append(("inline style URL", url))
        for where, url in checked:
            with self.subTest(where=where, url=url):
                resolve_local(self.site, url)
        self.assertIsNotNone(resolve_local(self.site, "img/card.jpg"))

    def test_image_attributes_and_lazy_loading(self):
        imgs = [node for node in self.nodes if node.tag == "img"]
        self.assertTrue(imgs, "page has no images")
        hero_end = self.hero_end_order()
        for node in imgs:
            where = f"<img src={node.attrs.get('src')!r}>"
            self.assertIn("alt", node.attrs, f"{where} has no alt attribute")
            inside_picture = any(parent.tag == "picture" for parent in self._ancestors(node))
            if inside_picture:
                self.assertTrue(node.attrs["alt"].strip(), f"{where} needs alt text")
            for attr in ("width", "height"):
                value = node.attrs.get(attr, "")
                self.assertRegex(value, r"^[0-9]+$", f"{where} has no numeric {attr}")
                self.assertGreater(int(value), 0, f"{where} has zero {attr}")
            if node.order > hero_end:
                self.assertEqual(node.attrs.get("loading", "").lower(), "lazy",
                                 f"{where} below the hero must use loading=\"lazy\"")
            if "loading" in node.attrs:
                self.assertIn(node.attrs["loading"].lower(), {"lazy", "eager"},
                              f"{where} has invalid loading value")

    def _ancestors(self, node):
        parent = node.parent
        while parent is not None:
            yield parent
            parent = parent.parent

    def test_picture_sources_are_paired_avif_and_webp(self):
        pictures = [node for node in self.nodes if node.tag == "picture"]
        self.assertTrue(pictures, "page has no <picture> elements")
        for picture in pictures:
            imgs = [node for node in walk(picture) if node.tag == "img"]
            self.assertEqual(len(imgs), 1, "each <picture> needs one fallback <img>")
            fallback = imgs[0]
            fallback_path = resolve_local(self.site, fallback.attrs.get("src", ""))
            fallback_rel = relative_to_site(self.site, fallback_path)
            self.assertTrue(fallback_rel.endswith(".webp"),
                            f"picture fallback {fallback_rel!r} must be WebP")
            sources = [node for node in walk(picture) if node.tag == "source"]
            self.assertTrue(sources, "each <picture> needs <source> candidates")
            referenced = {fallback_rel}
            by_type = {"image/avif": set(), "image/webp": {fallback_rel}}
            for source in sources:
                mime = source.attrs.get("type", "").lower()
                self.assertIn(mime, by_type, f"unsupported picture source type {mime!r}")
                self.assertNotIn("src", source.attrs, "picture sources should use srcset")
                srcset = source.attrs.get("srcset", "")
                self.assertTrue(srcset, "picture source has no srcset")
                media = source.attrs.get("media", "").lower()
                dark_media = "prefers-color-scheme:dark" in media
                for url, _ in parse_srcset(srcset):
                    path = resolve_local(self.site, url)
                    rel = relative_to_site(self.site, path)
                    expected_suffix = ".avif" if mime == "image/avif" else ".webp"
                    self.assertTrue(rel.lower().endswith(expected_suffix),
                                    f"{rel!r} does not match source type {mime!r}")
                    name = posixpath.basename(rel)
                    self.assertIn("-dark" if dark_media else "-light", name,
                                  f"{rel!r} does not match source media {media!r}")
                    referenced.add(rel)
                    by_type[mime].add(rel)
                for attr in ("width", "height"):
                    if attr in source.attrs:
                        self.assertRegex(source.attrs[attr], r"^[0-9]+$")
                        self.assertGreater(int(source.attrs[attr]), 0)
            for mime in ("image/avif", "image/webp"):
                names = {posixpath.basename(rel) for rel in by_type[mime]}
                self.assertTrue(any("-dark" in name for name in names),
                                f"<picture> lacks dark {mime} source")
                self.assertTrue(any("-light" in name for name in names),
                                f"<picture> lacks light {mime} source")
            for rel in referenced:
                name = posixpath.basename(rel)
                if "-dark" in name:
                    other = posixpath.join(posixpath.dirname(rel), name.replace("-dark", "-light"))
                    self.assertIn(other, referenced, f"{rel!r} has no light pair {other!r}")
                elif "-light" in name:
                    other = posixpath.join(posixpath.dirname(rel), name.replace("-light", "-dark"))
                    self.assertIn(other, referenced, f"{rel!r} has no dark pair {other!r}")

    def test_social_card_is_1200x630_jpeg(self):
        card = self.site / "img" / "card.jpg"
        self.assertTrue(card.is_file(), "missing social preview image site/img/card.jpg")
        data = card.read_bytes()
        self.assertEqual(jpeg_dimensions(data), (1200, 630))
        self.assertTrue(data.endswith(b"\xff\xd9"), "social preview JPEG has no EOI marker")

        metas = {}
        for node in self.nodes:
            if node.tag != "meta":
                continue
            key = node.attrs.get("property") or node.attrs.get("name")
            if key:
                metas.setdefault(key, []).append(node.attrs.get("content", ""))
        images = metas.get("og:image", [])
        self.assertEqual(len(images), 1, "page needs exactly one og:image")
        url = images[0].strip()
        if url.startswith(SITE_URL):
            relative = url[len(SITE_URL):]
        elif has_scheme_or_network(url) or url.startswith("/"):
            self.fail(f"og:image must point to the local social card, got {url!r}")
        else:
            relative = url
        self.assertEqual(posixpath.normpath(relative), "img/card.jpg",
                         f"og:image points to {relative!r}, not img/card.jpg")
        self.assertEqual(metas.get("og:image:width"), ["1200"])
        self.assertEqual(metas.get("og:image:height"), ["630"])
        self.assertTrue(metas.get("og:image:alt", [""])[0].strip(),
                        "og:image needs alt text")

    def _css_resources(self):
        urls = set()
        for node in self.nodes:
            texts = []
            if node.tag == "style":
                texts.append(node.text)
            if "style" in node.attrs:
                texts.append(node.attrs["style"])
            for text in texts:
                for url in css_urls(text) + css_imports(text):
                    urls.add(relative_to_site(self.site, resolve_local(self.site, url)))
        return urls

    def _head_resources(self):
        urls = set()
        for node in self.nodes:
            if node.tag != "link":
                continue
            rel = set(node.attrs.get("rel", "").lower().split())
            if "canonical" in rel:
                continue
            href = node.attrs.get("href")
            if href:
                urls.add(relative_to_site(self.site, resolve_local(self.site, href)))
        return urls

    def _image_resources(self, max_order=None):
        urls = set()
        for node in self.nodes:
            if node.tag == "img":
                if any(parent.tag == "picture" for parent in self._ancestors(node)):
                    continue
                if max_order is not None and node.order > max_order:
                    continue
                urls.add(relative_to_site(self.site, resolve_local(self.site, node.attrs["src"])))
            elif node.tag == "picture":
                if max_order is not None and node.order > max_order:
                    continue
                urls.add(self._light_1440_avif(node))
        return urls

    def _light_1440_avif(self, picture):
        candidates = []
        for source in walk(picture):
            if source.tag != "source" or source.attrs.get("type", "").lower() != "image/avif":
                continue
            media = source.attrs.get("media", "").lower()
            if "prefers-color-scheme:dark" in media:
                continue
            max_widths = [int(value) for value in re.findall(r"max-width\s*:\s*(\d+)px", media)]
            if max_widths and max(max_widths) < 1440:
                continue
            options = parse_srcset(source.attrs.get("srcset", ""))
            widths = [(int(descriptor[:-1]), url) for url, descriptor in options
                      if descriptor.endswith("w")]
            if widths:
                small = [item for item in widths if item[0] <= 1440]
                url = max(small)[1] if small else min(widths)[1]
            else:
                url = options[0][0]
            candidates.append((source.order, url))
        self.assertTrue(candidates, "<picture> has no light 1440 AVIF source")
        candidates.sort()
        return relative_to_site(self.site, resolve_local(self.site, candidates[0][1]))

    def _page_bytes(self, resources):
        return self.index.stat().st_size + sum((self.site / rel).stat().st_size for rel in resources)

    def test_light_1440_avif_size_budgets(self):
        head = self._head_resources()
        css = self._css_resources()
        hero_end = self.hero_end_order()
        first = head | css | self._image_resources(max_order=hero_end)
        full = head | css | self._image_resources()
        self.assertIn(self._light_1440_avif(next(node for node in self.nodes
                                                 if node.tag == "picture" and node.order <= hero_end)),
                      first)
        first_bytes = self._page_bytes(first)
        full_bytes = self._page_bytes(full)
        self.assertLessEqual(first_bytes, full_bytes)
        self.assertLess(first_bytes, FIRST_SCREEN_BUDGET,
                        f"first screen is {first_bytes} bytes, budget is < {FIRST_SCREEN_BUDGET}")
        self.assertLess(full_bytes, FULL_PAGE_BUDGET,
                        f"whole page is {full_bytes} bytes, budget is < {FULL_PAGE_BUDGET}")


if __name__ == "__main__":
    unittest.main()
