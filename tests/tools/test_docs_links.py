"""Check Markdown links, local images and fragment anchors in project documentation."""
from pathlib import Path
import re
import tempfile
import unittest
from urllib.parse import unquote, urlsplit


TOP = Path(__file__).resolve().parents[2]
BLOB_PREFIX = "/metecode67/andesite-linux/blob/main/"

FENCE = re.compile(r"^ {0,3}(`{3,}|~{3,})(.*)$")
ATX = re.compile(r"^ {0,3}(#{1,6})[ \t]+(.+?)[ \t]*$")


def document_paths(root):
    root = Path(root)
    paths = [root / "README.md", root / "tests/perf/README.md"]
    paths += sorted((root / "docs").glob("*.md"))
    paths += sorted((root / ".github/ISSUE_TEMPLATE").glob("*.md"))
    return [path for path in paths if path.is_file()]


def without_fenced_blocks(text):
    """Blank fenced code blocks while preserving line numbers."""
    out = []
    fence = None
    for line in text.splitlines(keepends=True):
        body = line.rstrip("\r\n")
        newline = line[len(body):]
        match = FENCE.match(body)
        if fence is None:
            if match:
                fence = (match.group(1)[0], len(match.group(1)))
                out.append(newline)
            else:
                out.append(line)
        else:
            if (match and match.group(1)[0] == fence[0] and
                    len(match.group(1)) >= fence[1] and not match.group(2).strip()):
                fence = None
            out.append(newline)
    return "".join(out)


def mask_inline_code(text):
    """Blank inline code spans so examples inside backticks are not links."""
    chars = list(text)
    i = 0
    while i < len(text):
        if text[i] != "`":
            i += 1
            continue
        start = i
        while i < len(text) and text[i] == "`":
            i += 1
        ticks = i - start
        close = -1
        search = i
        while True:
            found = text.find("`" * ticks, search)
            if found < 0:
                break
            before_ok = found == 0 or text[found - 1] != "`"
            after = found + ticks
            after_ok = after == len(text) or text[after] != "`"
            if before_ok and after_ok:
                close = found
                break
            search = found + 1
        if close < 0:
            continue
        for pos in range(start, close + ticks):
            if chars[pos] != "\n":
                chars[pos] = " "
        i = close + ticks
    return "".join(chars)


def _reference_definitions(text):
    refs = {}
    pattern = re.compile(r"^ {0,3}\[([^\]]+)\]:[ \t]*(?:<([^>]+)>|(\S+))(?:[ \t]+.*)?$", re.M)
    for match in pattern.finditer(text):
        label = match.group(1).strip().casefold()
        refs[label] = match.group(2) or match.group(3)
    return refs


def _parse_inline_destination(text, open_paren):
    i = open_paren + 1
    n = len(text)
    while i < n and text[i] in " \t\r\n":
        i += 1
    if i < n and text[i] == "<":
        i += 1
        chars = []
        while i < n and text[i] != ">":
            if text[i] == "\\" and i + 1 < n:
                i += 1
            chars.append(text[i])
            i += 1
        if i >= n:
            return None
        destination = "".join(chars)
        i += 1
    else:
        chars = []
        depth = 0
        while i < n:
            ch = text[i]
            if ch == "\\" and i + 1 < n:
                chars.append(text[i + 1])
                i += 2
                continue
            if ch == "(":
                depth += 1
                chars.append(ch)
                i += 1
                continue
            if ch == ")":
                if depth == 0:
                    break
                depth -= 1
                chars.append(ch)
                i += 1
                continue
            if ch in " \t\r\n" and depth == 0:
                break
            chars.append(ch)
            i += 1
        destination = "".join(chars)
        if not destination:
            return None
    while i < n and text[i] in " \t\r\n":
        i += 1
    if i < n and text[i] in "\"'(":
        quote = text[i]
        closing = ")" if quote == "(" else quote
        i += 1
        while i < n:
            if text[i] == "\\" and i + 1 < n:
                i += 2
                continue
            if text[i] == closing:
                i += 1
                break
            i += 1
        while i < n and text[i] in " \t\r\n":
            i += 1
    if i >= n or text[i] != ")":
        return None
    return destination, i


def parse_links(text):
    """Yield (line_number, is_image, label, destination) for Markdown links."""
    text = mask_inline_code(without_fenced_blocks(text))
    refs = _reference_definitions(text)
    links = []
    i = 0
    n = len(text)
    while i < n:
        if text[i] == "\\":
            i += 2
            continue
        image = text[i] == "!" and i + 1 < n and text[i + 1] == "["
        if not image and text[i] != "[":
            i += 1
            continue
        start = i
        label_start = i + 2 if image else i + 1
        j = label_start
        depth = 1
        while j < n:
            if text[j] == "\\":
                j += 2
                continue
            if text[j] == "[":
                depth += 1
            elif text[j] == "]":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        if j >= n:
            i += 1
            continue
        label = text[label_start:j]
        line = text.count("\n", 0, start) + 1
        k = j + 1
        if k < n and text[k] == "(":
            parsed = _parse_inline_destination(text, k)
            if parsed:
                destination, close = parsed
                links.append((line, image, label, destination))
                i = close + 1
                continue
        elif k < n and text[k] == "[":
            close = k + 1
            while close < n and text[close] != "]":
                if text[close] == "\\":
                    close += 2
                    continue
                close += 1
            if close < n:
                reference = text[k + 1:close] or label
                destination = refs.get(reference.strip().casefold())
                if destination is not None:
                    links.append((line, image, label, destination))
                    i = close + 1
                    continue
        else:
            destination = refs.get(label.strip().casefold())
            if destination is not None:
                links.append((line, image, label, destination))
                i = j + 1
                continue
        i = start + 1
    return links


def slugify(title):
    """GitHub-style heading slug for the subset used in these documents."""
    title = re.sub(r"<[^>]+>", "", title).strip().lower()
    chars = []
    for ch in title:
        if ch.isalnum() or ch in " -_":
            chars.append(ch)
        elif ch.isspace():
            chars.append(" ")
    slug = re.sub(r"[ \t]+", "-", "".join(chars).strip())
    return slug


def heading_slugs(text):
    text = without_fenced_blocks(text)
    slugs = set()
    counts = {}
    for line in text.splitlines():
        match = ATX.match(line)
        if not match:
            continue
        title = re.sub(r"[ \t]+#+[ \t]*$", "", match.group(2))
        base = slugify(title)
        if not base:
            continue
        count = counts.get(base, 0)
        counts[base] = count + 1
        slugs.add(base if count == 0 else f"{base}-{count}")
    return slugs


def _inside(root, path):
    try:
        path.relative_to(root)
        return True
    except ValueError:
        return False


def check_documentation(root):
    root = Path(root).resolve()
    errors = []
    cache = {}

    def slugs_of(path):
        path = path.resolve()
        if path not in cache:
            cache[path] = heading_slugs(path.read_text(encoding="utf-8"))
        return cache[path]

    for doc in document_paths(root):
        for line, image, label, destination in parse_links(doc.read_text(encoding="utf-8")):
            where = f"{doc.relative_to(root)}:{line}"
            parsed = urlsplit(destination)
            if parsed.scheme in ("http", "https"):
                if parsed.netloc.lower() not in ("github.com", "www.github.com"):
                    continue
                if not parsed.path.startswith(BLOB_PREFIX):
                    continue
                path = root / unquote(parsed.path[len(BLOB_PREFIX):])
                fragment = unquote(parsed.fragment)
            elif parsed.scheme or destination.startswith("//"):
                continue
            else:
                raw_path = unquote(parsed.path)
                fragment = unquote(parsed.fragment)
                if raw_path.startswith("/"):
                    path = root / raw_path.lstrip("/")
                elif raw_path:
                    path = doc.parent / raw_path
                else:
                    path = doc
            path = path.resolve()
            if not _inside(root, path):
                errors.append(f"{where}: link {destination!r} points outside the repository")
                continue
            if not path.exists():
                errors.append(f"{where}: link {destination!r} refers to missing path {path.relative_to(root)}")
                continue
            if image and not path.is_file():
                errors.append(f"{where}: image {destination!r} is not a file")
                continue
            if fragment:
                if path.suffix.lower() != ".md" or not path.is_file():
                    errors.append(f"{where}: cannot resolve anchor #{fragment} on non-Markdown path {path.relative_to(root)}")
                elif fragment not in slugs_of(path):
                    errors.append(
                        f"{where}: link {destination!r} refers to missing heading #{fragment} in "
                        f"{path.relative_to(root)}"
                    )
    return errors


class DocsLinks(unittest.TestCase):
    def write_fixture(self, root, heading="Section one", readme_link="docs/guide.md#section-one",
                      repo_link="https://github.com/metecode67/andesite-linux/blob/main/docs/guide.md#section-one"):
        (root / "docs").mkdir(parents=True, exist_ok=True)
        (root / "tests/perf").mkdir(parents=True, exist_ok=True)
        (root / ".github/ISSUE_TEMPLATE").mkdir(parents=True, exist_ok=True)
        (root / "README.md").write_text(
            "# Home\n\n"
            f"[Guide]({readme_link})\n"
            f"[Repository guide]({repo_link})\n"
            "![Picture](docs/picture.png)\n"
            "```md\n"
            "[Example only](docs/does-not-exist.md)\n"
            "## Not a heading\n"
            "```\n",
            encoding="utf-8",
        )
        (root / "docs/guide.md").write_text(f"# Guide\n\n## {heading}\n", encoding="utf-8")
        (root / "docs/picture.png").write_bytes(b"image")
        (root / "tests/perf/README.md").write_text("# Performance\n\n## Report\n", encoding="utf-8")
        (root / ".github/ISSUE_TEMPLATE/report.md").write_text(
            f"[Guide](https://github.com/metecode67/andesite-linux/blob/main/docs/guide.md#section-one)\n",
            encoding="utf-8",
        )

    def test_repository_documentation_links_resolve(self):
        errors = check_documentation(TOP)
        self.assertEqual(errors, [], "\n".join(errors))

    def test_removed_linked_file_is_reported(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.write_fixture(root)
            self.assertEqual(check_documentation(root), [])
            (root / "docs/guide.md").unlink()
            errors = check_documentation(root)
            self.assertTrue(any("docs/guide.md" in error and "missing" in error for error in errors), errors)

    def test_misspelled_link_and_repository_link_are_reported(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.write_fixture(root, readme_link="docs/guid.md#section-one")
            errors = check_documentation(root)
            self.assertTrue(any("docs/guid.md" in error and "missing" in error for error in errors), errors)
            self.write_fixture(root, repo_link="https://github.com/metecode67/andesite-linux/blob/main/docs/guid.md#section-one")
            errors = check_documentation(root)
            self.assertTrue(any("docs/guid.md" in error and "missing" in error for error in errors), errors)

    def test_misspelled_heading_anchor_is_reported(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.write_fixture(root, heading="Different heading")
            errors = check_documentation(root)
            self.assertTrue(any("missing heading #section-one" in error for error in errors), errors)

    def test_missing_local_image_is_reported(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.write_fixture(root)
            (root / "docs/picture.png").unlink()
            errors = check_documentation(root)
            self.assertTrue(any("docs/picture.png" in error and "missing" in error for error in errors), errors)


if __name__ == "__main__":
    unittest.main()
