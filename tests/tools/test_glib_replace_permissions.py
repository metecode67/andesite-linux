"""Check the GLib 2.90.3 temp-file mode backport for CVE-2026-113626.

g_file_replace() used to create its .goutputstream-* temporary file with the
caller's requested mode and narrow it to the existing file's mode afterwards,
leaving a local TOCTOU window.  This test applies the package patch to a small
fixture of handle_overwrite_open() and verifies that the temporary file is
created with the existing file's mode from the start.
"""
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/glib"
PATCH = PACKAGE / "avoid-races-in-temp-file-creation.patch"

FIXTURE = r'''
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef bool gboolean;
typedef struct stat GLocalFileStat;

#ifndef O_BINARY
#define O_BINARY 0
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

#define _g_stat_mode(s) ((s)->st_mode)
#define _g_stat_nlink(s) ((s)->st_nlink)

static char *g_path_get_dirname (const char *filename)
{
  const char *slash = strrchr (filename, '/');
  if (slash == NULL)
    return strdup (".");
  if (slash == filename)
    return strdup ("/");
  return strndup (filename, (size_t) (slash - filename));
}

static char *g_build_filename (const char *dirname, const char *name, ...)
{
  size_t len = strlen (dirname) + 1 + strlen (name) + 1;
  char *path = malloc (len);
  if (path != NULL)
    snprintf (path, len, "%s/%s", dirname, name);
  return path;
}

static void g_free (void *p)
{
  free (p);
}

static int g_mkstemp_full (char *template, int flags, int mode)
{
  (void) flags;
  int fd = mkstemp (template);
  if (fd >= 0 && fchmod (fd, mode) != 0)
    {
      int saved = errno;
      close (fd);
      errno = saved;
      return -1;
    }
  return fd;
}

static int fixture_replace (const char *filename, int mode,
                            gboolean replace_destination_set,
                            gboolean readable, gboolean is_symlink)
{
  GLocalFileStat original_stat;
  int errsv;
  if (stat (filename, &original_stat) != 0)
    return -1;
  if (replace_destination_set ||
      (!(_g_stat_nlink (&original_stat) > 1) && !is_symlink))
    {
      char *dirname, *tmp_filename;
      int tmpfd;
      
      dirname = g_path_get_dirname (filename);
      tmp_filename = g_build_filename (dirname, ".goutputstream-XXXXXX", NULL);
      g_free (dirname);

      tmpfd = g_mkstemp_full (tmp_filename, (readable ? O_RDWR : O_WRONLY) | O_BINARY | O_CLOEXEC, mode);
      if (tmpfd == -1)
        {
          errsv = errno;
          g_free (tmp_filename);
          return -errsv;
        }
      printf ("%s\n", tmp_filename);
      close (tmpfd);
      free (tmp_filename);
      return 0;
    }
  return -2;
}

int main (int argc, char **argv)
{
  if (argc != 2)
    return 2;
  umask (0);
  return fixture_replace (argv[1], 0666, false, true, false) == 0 ? 0 : 1;
}
'''


@unittest.skipUnless(shutil.which("patch") and shutil.which(os.environ.get("CC", "cc")),
                     "needs patch and a C compiler")
class GlibReplacePermissions(unittest.TestCase):
    def test_patch_creates_temp_file_with_existing_mode(self):
        with tempfile.TemporaryDirectory(prefix="andesite-glib-temp-mode.") as tmp:
            root = Path(tmp)
            source = root / "gio/glocalfileoutputstream.c"
            source.parent.mkdir()
            source.write_text(FIXTURE)
            patched = subprocess.run(
                ["patch", "-p1", "-N", "--fuzz=0", "-i", str(PATCH)],
                cwd=root, capture_output=True, text=True, timeout=30)
            self.assertEqual(patched.returncode, 0, patched.stdout + patched.stderr)

            binary = root / "fixture"
            cc = os.environ.get("CC", "cc")
            built = subprocess.run(
                [cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(binary)],
                capture_output=True, text=True, timeout=30)
            self.assertEqual(built.returncode, 0, built.stderr)

            existing = root / "existing"
            existing.write_text("sensitive data\n")
            existing.chmod(0o600)
            run = subprocess.run([str(binary), str(existing)], cwd=root,
                                 capture_output=True, text=True, timeout=10)
            self.assertEqual(run.returncode, 0, run.stderr)
            temp = Path(run.stdout.strip())
            self.assertTrue(temp.name.startswith(".goutputstream-"), temp)
            self.assertTrue(temp.is_file())
            self.assertEqual(stat.S_IMODE(temp.stat().st_mode),
                             stat.S_IMODE(existing.stat().st_mode))
            temp.unlink()
            existing.unlink()

    def test_unpatched_fixture_uses_requested_mode(self):
        with tempfile.TemporaryDirectory(prefix="andesite-glib-temp-mode.") as tmp:
            root = Path(tmp)
            source = root / "gio/glocalfileoutputstream.c"
            source.parent.mkdir()
            source.write_text(FIXTURE)
            binary = root / "fixture"
            cc = os.environ.get("CC", "cc")
            built = subprocess.run(
                [cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(binary)],
                capture_output=True, text=True, timeout=30)
            self.assertEqual(built.returncode, 0, built.stderr)

            existing = root / "existing"
            existing.write_text("sensitive data\n")
            existing.chmod(0o600)
            run = subprocess.run([str(binary), str(existing)], cwd=root,
                                 capture_output=True, text=True, timeout=10)
            self.assertEqual(run.returncode, 0, run.stderr)
            temp = Path(run.stdout.strip())
            self.assertEqual(stat.S_IMODE(temp.stat().st_mode), 0o666)
            self.assertNotEqual(stat.S_IMODE(temp.stat().st_mode),
                                stat.S_IMODE(existing.stat().st_mode))
            temp.unlink()
            existing.unlink()


if __name__ == "__main__":
    unittest.main()
