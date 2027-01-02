"""Check the GNU cpio 2.15 symlink-placeholder CVE-2026-158809 backport.

The recipe applies packages/cpio/delayed-stat-symlink.patch, which combines
the two fixes posted to bug-cpio on 2026-12-16/17.  With
--no-absolute-filenames, delayed directory metadata and deferred hard
links must not follow symlink placeholders outside the extraction root.

The test applies the package patch to the exact unmodified 2.15 excerpts
of src/util.c and src/copyin.c that it changes, compiles them with small
stubs, and reproduces both failures: a delayed directory mode applied
through a symlink and a deferred link created through a symlinked parent.
"""
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/cpio"
PATCH = PACKAGE / "delayed-stat-symlink.patch"

HEADER = r"""#ifndef CPIO_FIXTURE_H
#define CPIO_FIXTURE_H
#include <stddef.h>
#include <sys/types.h>
struct cpio_file_stat {
    char *c_name;
    mode_t c_mode;
    uid_t c_uid;
    gid_t c_gid;
    time_t c_mtime;
};
void *xmalloc(size_t);
void set_perms(int, struct cpio_file_stat *);
void delay_cpio_set_stat(struct cpio_file_stat *, mode_t);
void apply_delayed_set_stat(void);
void replace_symlink_placeholders(void);
void create_final_defers(void);
void cpio_file_stat_free(struct cpio_file_stat *);
void process_copy_in(void);
#endif
"""

UTIL_FIXTURE = r"""/* Exact unmodified GNU cpio 2.15 src/util.c excerpts for delayed metadata. */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "cpio_fixture.h"

struct delayed_set_stat
  {
    struct delayed_set_stat *next;
    struct cpio_file_stat stat;
    mode_t invert_permissions;
  };

static struct delayed_set_stat *delayed_set_stat_head;

void
delay_cpio_set_stat (struct cpio_file_stat *file_stat,
		     mode_t invert_permissions)
{
  size_t file_name_len = strlen (file_stat->c_name);
  struct delayed_set_stat *data =
    xmalloc (sizeof (struct delayed_set_stat) + file_name_len + 1);
  data->next = delayed_set_stat_head;
  memcpy (&data->stat, file_stat, sizeof data->stat);
  data->stat.c_name = (char*) (data + 1);
  strcpy (data->stat.c_name, file_stat->c_name);
  data->invert_permissions = invert_permissions;
  delayed_set_stat_head = data;
}

void
apply_delayed_set_stat ()
{
  while (delayed_set_stat_head)
    {
      struct delayed_set_stat *data = delayed_set_stat_head;
      if (data->invert_permissions)
	{
	  data->stat.c_mode ^= data->invert_permissions;
	}
      set_perms (-1, &data->stat);
      delayed_set_stat_head = data->next;
      free (data);
    }
}
"""

COPYIN_FIXTURE = r"""/* Exact unmodified GNU cpio 2.15 src/copyin.c tail of process_copy_in. */
#include <stdio.h>
#include <stddef.h>
#include <sys/stat.h>
#include "cpio_fixture.h"

struct cpio_file_stat file_hdr;
int dot_flag;
int append_flag;
int quiet_flag = 1;
int archive_format = 1;
unsigned long input_bytes;
size_t io_block_size = 512;
#define arf_newascii 1
#define arf_crcascii 2
#ifndef ngettext
#define ngettext(singular, plural, n) ((n) == 1 ? (singular) : (plural))
#endif

void
process_copy_in (void)
{
  if (dot_flag)
    fputc ('\n', stderr);

  replace_symlink_placeholders ();
  apply_delayed_set_stat ();

  cpio_file_stat_free (&file_hdr);

  if (append_flag)
    return;

  if (archive_format == arf_newascii || archive_format == arf_crcascii)
    {
      create_final_defers ();
    }
  if (!quiet_flag)
    {
      size_t blocks;
      blocks = (input_bytes + io_block_size - 1) / io_block_size;
      fprintf (stderr,
	       ngettext ("%lu block\n", "%lu blocks\n",
			 (unsigned long) blocks),
	       (unsigned long) blocks);
    }
}
"""

UTIL_HARNESS = r"""#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "cpio_fixture.h"

void *xmalloc(size_t n)
{
    void *p = malloc(n);
    if (!p)
        abort();
    return p;
}

void set_perms(int fd, struct cpio_file_stat *st)
{
    (void)fd;
    if (chmod(st->c_name, st->c_mode & 07777) != 0) {
        perror("chmod");
        exit(2);
    }
}

int main(int argc, char **argv)
{
    struct cpio_file_stat fs;
    if (argc != 2)
        return 64;
    memset(&fs, 0, sizeof fs);
    fs.c_name = "legit";
    fs.c_mode = 040500;
    delay_cpio_set_stat(&fs, 0);
    fs.c_name = "x";
    fs.c_mode = 040500;
    delay_cpio_set_stat(&fs, 0);
    /* A later archive member replaces the directory with a symlink. */
    if (rmdir("x") != 0 || symlink(argv[1], "x") != 0)
        return 10;
    apply_delayed_set_stat();
    return 0;
}
"""

COPYIN_HARNESS = r"""#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "cpio_fixture.h"

extern int append_flag;
extern int archive_format;
extern int quiet_flag;
extern int dot_flag;

static const char *outside;
static int final_defers_called;
static int replace_called;

void cpio_file_stat_free(struct cpio_file_stat *st)
{
    (void)st;
}

void replace_symlink_placeholders(void)
{
    replace_called++;
    if (unlink("link") != 0 || symlink(outside, "link") != 0) {
        perror("replace placeholder");
        exit(2);
    }
}

void apply_delayed_set_stat(void)
{
}

void create_final_defers(void)
{
    int fd;
    final_defers_called++;
    fd = open("link/evil", O_CREAT | O_WRONLY, 0600);
    if (fd >= 0)
        close(fd);
}

int main(int argc, char **argv)
{
    struct stat st;
    char target[4096];
    char evil[4096];
    ssize_t len;
    if (argc != 3)
        return 64;
    outside = argv[2];
    append_flag = strcmp(argv[1], "append") == 0;
    archive_format = 1;
    quiet_flag = 1;
    dot_flag = 0;
    process_copy_in();
    if (lstat("link", &st) != 0 || !S_ISLNK(st.st_mode))
        return 10;
    len = readlink("link", target, sizeof target - 1);
    if (len < 0)
        return 11;
    target[len] = 0;
    if (strcmp(target, outside) != 0)
        return 12;
    if (replace_called != 1)
        return 13;
    if (append_flag) {
        if (final_defers_called != 0)
            return 14;
        return 0;
    }
    if (final_defers_called != 1)
        return 15;
    if (snprintf(evil, sizeof evil, "%s/evil", outside) >= (int)sizeof evil)
        return 16;
    if (access(evil, F_OK) == 0)
        return 17;
    return 0;
}
"""


@unittest.skipUnless(shutil.which("patch") and shutil.which(os.environ.get("CC", "cc")),
                     "needs patch and a C compiler")
class CpioNoAbsoluteFilenames(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-cpio-2246.")
        cls.addClassCleanup(cls.tmp.cleanup)
        root = Path(cls.tmp.name)
        (root / "src").mkdir()
        (root / "src/util.c").write_text(UTIL_FIXTURE)
        (root / "src/copyin.c").write_text(COPYIN_FIXTURE)
        result = subprocess.run(["patch", "--fuzz=0", "-p1", "-N", "-i", str(PATCH)],
                                cwd=root, capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise AssertionError(f"package patch does not apply:\n{result.stdout}{result.stderr}")
        (root / "cpio_fixture.h").write_text(HEADER)
        (root / "util-harness.c").write_text(UTIL_HARNESS)
        (root / "copyin-harness.c").write_text(COPYIN_HARNESS)
        cc = os.environ.get("CC", "cc")
        for fixture, harness, output in (("src/util.c", "util-harness.c", "util-test"),
                                         ("src/copyin.c", "copyin-harness.c", "copyin-test")):
            binary = root / output
            result = subprocess.run(
                [cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-I", str(root),
                 "-o", str(binary), str(root / harness), str(root / fixture)],
                capture_output=True, text=True, timeout=60)
            if result.returncode:
                raise AssertionError(f"cannot compile {fixture} harness:\n{result.stderr}")
            setattr(cls, output.replace("-", "_"), binary)
        cls.root = root

    def test_delayed_directory_metadata_skips_replaced_directory(self):
        with tempfile.TemporaryDirectory(prefix="cpio-util.") as tmp:
            work = Path(tmp) / "work"
            outside = Path(tmp) / "outside"
            work.mkdir()
            outside.mkdir()
            (work / "legit").mkdir()
            (work / "legit").chmod(0o755)
            (work / "x").mkdir()
            (work / "x").chmod(0o755)
            outside.chmod(0o755)
            result = subprocess.run([str(self.util_test), str(outside)],
                                    cwd=work, capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertTrue((work / "x").is_symlink())
            self.assertEqual((work / "x").readlink(), outside)
            self.assertEqual(stat.S_IMODE(outside.stat().st_mode), 0o755)
            self.assertEqual(stat.S_IMODE((work / "legit").stat().st_mode), 0o500)
            (work / "legit").chmod(0o755)

    def test_deferred_link_sees_placeholder_before_symlink(self):
        for mode in ("newc", "append"):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory(prefix="cpio-copyin.") as tmp:
                work = Path(tmp) / "work"
                outside = Path(tmp) / "outside"
                work.mkdir()
                outside.mkdir()
                (work / "link").write_text("placeholder")
                result = subprocess.run([str(self.copyin_test), mode, str(outside)],
                                        cwd=work, capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0,
                                 f"rc={result.returncode}: {result.stdout}{result.stderr}")
                self.assertTrue((work / "link").is_symlink())
                self.assertEqual((work / "link").readlink(), outside)
                self.assertFalse((outside / "evil").exists())

    def test_recipe_declares_the_backport(self):
        recipe = (PACKAGE / "recipe.sh").read_text()
        self.assertIn("version=2.15", recipe)
        match = re.search(r"(?m)^release=([0-9]+)$", recipe)
        self.assertIsNotNone(match)
        self.assertGreaterEqual(int(match.group(1)), 2)
        self.assertTrue(PATCH.is_file())


if __name__ == "__main__":
    unittest.main()
