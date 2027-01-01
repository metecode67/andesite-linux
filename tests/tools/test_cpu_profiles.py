"""Power modes use every online CPUFreq policy, never policy0 alone."""
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
POWER = TOP / "src/shell/daemon/power.c"
UTIL = TOP / "src/shell/daemon/util.c"

# Compile and exercise the real daemon profile section. Directory and file
# access stays inside a disposable sysfs-shaped tree; writes model sysfs
# replacement semantics and a rejected policy write without touching hardware.
STUBS = r"""
#include <gio/gio.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

typedef enum { ERR_INVALID, ERR_UNAVAILABLE, ERR_FAILED } ErrorKind;
typedef struct {
    GVariant *args;
    int error;
} Call;

static const char *root;
static GVariant *values[2];
static const char *rejected;
static guint writes;
static const char *fault_path;
static int fault_error, fault_fd = -1;
static size_t fault_partial;

static char *root_path(const char *path)
{
    return g_build_filename(root, path + 1, NULL);
}

static char *raw_text(const char *path)
{
    g_autofree char *full = root_path(path);
    char *value = NULL;
    return g_file_get_contents(full, &value, NULL, NULL) ? g_strchomp(value) : NULL;
}

/* Inject read errors after a real open, as sysfs show() does. Only the
 * daemon's reads are faulted; the fake kernel still knows the real state. */
static int fixture_open(const char *path, int flags)
{
    int fd = open(path, flags);
    if (fd >= 0 && fault_path) {
        g_autofree char *fault = root_path(fault_path);
        if (!strcmp(path, fault))
            fault_fd = fd;
    }
    return fd;
}

static ssize_t fixture_read(int fd, void *buf, size_t size)
{
    if (fd == fault_fd) {
        if (fault_partial && !lseek(fd, 0, SEEK_CUR))
            return read(fd, buf, MIN(size, fault_partial));
        errno = fault_error;
        return -1;
    }
    return read(fd, buf, size);
}

static int fixture_close(int fd)
{
    if (fd == fault_fd)
        fault_fd = -1;
    return close(fd);
}

#define open fixture_open
#define read fixture_read
#define close fixture_close

/* REAL_READ_TEXT */

static void put(const char *path, const char *value)
{
    g_autofree char *full = root_path(path);
    g_autofree char *dir = g_path_get_dirname(full);
    g_assert_cmpint(g_mkdir_with_parents(dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(full, value, -1, NULL));
}

static gboolean write_sysfs(const char *path, const char *value, GError **error)
{
    ++writes;
    if (rejected && !strcmp(rejected, path))
        return FALSE;
    /* Model the active Intel driver's EBUSY rule: the advertised list itself
     * is not sufficient to assume a nonzero EPP write can succeed. */
    if (g_str_has_suffix(path, "/energy_performance_preference")) {
        g_autofree char *dir = g_path_get_dirname(path);
        g_autofree char *driverpath = g_strconcat(dir, "/scaling_driver", NULL);
        g_autofree char *governorpath = g_strconcat(dir, "/scaling_governor", NULL);
        g_autofree char *driver = raw_text(driverpath), *governor = raw_text(governorpath);
        if (!g_strcmp0(driver, "intel_pstate") && !g_strcmp0(governor, "performance") &&
            strcmp(value, "performance"))
            return FALSE;
    }
    g_autofree char *old = raw_text(path);
    if (!old)
        return FALSE;
    put(path, value);
    return TRUE;
}

static void prop_set(const char *iface, const char *name, GVariant *value)
{
    guint i = !strcmp(name, "Profiles") ? 0 : 1;
    g_clear_pointer(&values[i], g_variant_unref);
    values[i] = g_variant_ref_sink(value);
}

static void call_fail(Call *c, ErrorKind error, const char *message)
{
    c->error = error;
}

static void call_return(Call *c, GVariant *reply)
{
    c->error = -1;
}
"""

MAIN = r"""
#define ROOT "/sys/devices/system/cpu/cpufreq/"
#define PREF "/energy_performance_preference"
#define CHOICES "/energy_performance_available_preferences"
#define MODES "power balance_performance performance"

static void policy(const char *name, const char *cpu, const char *value, const char *choices)
{
    g_autofree char *base = g_strconcat(ROOT, name, NULL);
    g_autofree char *affected = g_strconcat(base, "/affected_cpus", NULL);
    g_autofree char *pref = g_strconcat(base, PREF, NULL);
    g_autofree char *available = g_strconcat(base, CHOICES, NULL);
    g_autofree char *driver = g_strconcat(base, "/scaling_driver", NULL);
    put(affected, cpu);
    put(driver, "amd-pstate-epp");
    if (value)
        put(pref, value);
    if (choices)
        put(available, choices);
}

static void check_value(const char *path, const char *expected)
{
    g_autofree char *actual = raw_text(path);
    g_assert_cmpstr(actual, ==, expected);
}

static void check_profile(const char *expected, guint count, gboolean performance)
{
    g_assert_cmpstr(g_variant_get_string(values[1], NULL), ==, expected);
    g_assert_cmpuint(g_variant_n_children(values[0]), ==, count);
    g_auto(GStrv) modes = g_variant_dup_strv(values[0], NULL);
    g_assert_cmpint(g_strv_contains((const char *const *)modes, "performance"), ==, performance);
}

static int select_mode(const char *name)
{
    g_autoptr(GVariant) args = g_variant_ref_sink(g_variant_new("(s)", name));
    Call c = {args, -2};
    set_profile(&c);
    return c.error;
}

int main(int argc, char **argv)
{
    g_assert_cmpint(argc, ==, 3);
    root = argv[1];
    if (!strcmp(argv[2], "nonzero")) {
        policy("policy4", "4 5", "power", MODES);
        policy("policy8", "", NULL, NULL); /* all CPUs offline */
        policy("policy-invalid", "6", "power", NULL);
        refresh_profile();
        check_profile("power-saver", 3, TRUE);
        g_assert_cmpint(select_mode("performance"), ==, -1);
        check_profile("performance", 3, TRUE);
        check_value(ROOT "policy4" PREF, "performance");
        g_assert_cmpuint(writes, ==, 1);
        g_assert_cmpint(select_mode("performance"), ==, -1);
        g_assert_cmpuint(writes, ==, 1);
    } else if (!strcmp(argv[2], "mixed")) {
        policy("policy0", "0", "power", MODES);
        policy("policy4", "4 5", "performance", MODES);
        refresh_profile();
        check_profile("", 3, TRUE);
        g_assert_cmpint(select_mode("performance"), ==, -1);
        check_profile("performance", 3, TRUE);
        g_assert_cmpuint(writes, ==, 1);
    } else if (!strcmp(argv[2], "unsupported")) {
        policy("policy0", "0", "power", MODES);
        policy("policy4", "4", "power", "power\tbalance_performance\n");
        refresh_profile();
        check_profile("power-saver", 2, FALSE);
        g_assert_cmpint(select_mode("performance"), ==, ERR_UNAVAILABLE);
        g_assert_cmpuint(writes, ==, 0);
        check_value(ROOT "policy0" PREF, "power");
        check_value(ROOT "policy4" PREF, "power");
    } else if (!strcmp(argv[2], "failed-write")) {
        policy("policy0", "0", "power", MODES);
        policy("policy4", "4", "power", MODES);
        rejected = ROOT "policy4" PREF;
        g_assert_cmpint(select_mode("performance"), ==, ERR_FAILED);
        check_profile("", 3, TRUE);
        check_value(ROOT "policy0" PREF, "performance");
        check_value(ROOT "policy4" PREF, "power");
        rejected = NULL;
        g_assert_cmpint(select_mode("performance"), ==, -1);
        check_profile("performance", 3, TRUE);
    } else if (!strcmp(argv[2], "active-intel") ||
               !strcmp(argv[2], "passive-intel") ||
               !strcmp(argv[2], "intel-powersave") ||
               !strcmp(argv[2], "intel-unknown-governor")) {
        gboolean passive = !strcmp(argv[2], "passive-intel");
        gboolean powersave = !strcmp(argv[2], "intel-powersave");
        gboolean unknown = !strcmp(argv[2], "intel-unknown-governor");
        const char *driver = passive ? "intel_cpufreq" : "intel_pstate";
        policy("policy0", "0", "performance", MODES);
        policy("policy4", "4", "performance", MODES);
        put(ROOT "policy0/scaling_driver", driver);
        put(ROOT "policy4/scaling_driver", driver);
        if (!unknown)
            put(ROOT "policy0/scaling_governor", powersave ? "powersave" : "performance");
        put(ROOT "policy4/scaling_governor", "powersave");
        refresh_profile();
        check_profile("performance", passive || powersave ? 3 : 1, TRUE);
        if (passive || powersave) {
            g_assert_cmpint(select_mode("power-saver"), ==, -1);
            check_profile("power-saver", 3, TRUE);
            check_value(ROOT "policy0" PREF, "power");
            check_value(ROOT "policy4" PREF, "power");
            g_assert_cmpuint(writes, ==, 2);
        } else {
            g_assert_cmpint(select_mode("power-saver"), ==, ERR_UNAVAILABLE);
            g_assert_cmpuint(writes, ==, 0);
            check_value(ROOT "policy0" PREF, "performance");
            check_value(ROOT "policy4" PREF, "performance");
        }
        check_value(ROOT "policy0/scaling_governor", unknown ? NULL : powersave ? "powersave" : "performance");
        check_value(ROOT "policy4/scaling_governor", "powersave");
    } else if (g_str_has_prefix(argv[2], "affected-")) {
        policy("policy0", "0", "power", MODES);
        policy("policy8", "8", "power", MODES);
        fault_path = ROOT "policy8/affected_cpus";
        fault_error = strstr(argv[2], "ebusy") ? EBUSY : EIO;
        if (strstr(argv[2], "partial"))
            fault_partial = 1;
        if (!strcmp(argv[2], "affected-missing")) {
            g_autofree char *p = root_path(fault_path);
            g_assert_cmpint(unlink(p), ==, 0);
            fault_path = NULL;
        }
        if (!strcmp(argv[2], "affected-ebusy")) {
            refresh_profile();
            check_profile("power-saver", 3, TRUE);
            g_assert_cmpint(select_mode("performance"), ==, -1);
            check_profile("performance", 3, TRUE);
            check_value(ROOT "policy0" PREF, "performance");
            g_assert_cmpuint(writes, ==, 1);
        } else {
            refresh_profile();
            gboolean unavailable = !*g_variant_get_string(values[1], NULL) && !g_variant_n_children(values[0]);
            int result = select_mode("performance");
            g_assert_cmpuint(writes, ==, 0);
            g_assert_cmpint(result, ==, ERR_UNAVAILABLE);
            g_assert_true(unavailable);
            check_profile("", 0, FALSE);
            check_value(ROOT "policy0" PREF, "power");
        }
        check_value(ROOT "policy8" PREF, "power");
    } else if (g_str_has_prefix(argv[2], "driver-")) {
        policy("policy0", "0", "performance", MODES);
        policy("policy8", "8", "performance", MODES);
        put(ROOT "policy0/scaling_driver", "intel_pstate");
        put(ROOT "policy0/scaling_governor", "performance");
        fault_path = ROOT "policy0/scaling_driver";
        fault_error = EIO;
        if (strstr(argv[2], "partial"))
            fault_partial = 1;
        if (!strcmp(argv[2], "driver-empty")) {
            put(fault_path, "");
            fault_path = NULL;
        } else if (!strcmp(argv[2], "driver-missing")) {
            g_autofree char *p = root_path(fault_path);
            g_assert_cmpint(unlink(p), ==, 0);
            fault_path = NULL;
        }
        refresh_profile();
        gboolean unavailable = !*g_variant_get_string(values[1], NULL) && !g_variant_n_children(values[0]);
        int result = select_mode("power-saver");
        g_assert_cmpuint(writes, ==, 0);
        g_assert_cmpint(result, ==, ERR_UNAVAILABLE);
        g_assert_true(unavailable);
        check_profile("", 0, FALSE);
        check_value(ROOT "policy0" PREF, "performance");
        check_value(ROOT "policy8" PREF, "performance");
    } else if (!strcmp(argv[2], "epp-eio") || !strcmp(argv[2], "choices-partial-eio")) {
        policy("policy0", "0", "performance", MODES);
        policy("policy8", "8", "performance", MODES);
        fault_path = !strcmp(argv[2], "epp-eio") ? ROOT "policy8" PREF : ROOT "policy8" CHOICES;
        fault_error = EIO;
        if (strstr(argv[2], "partial"))
            fault_partial = 5;
        refresh_profile();
        gboolean unavailable = !*g_variant_get_string(values[1], NULL) && !g_variant_n_children(values[0]);
        int result = select_mode("power-saver");
        g_assert_cmpuint(writes, ==, 0);
        g_assert_cmpint(result, ==, ERR_UNAVAILABLE);
        g_assert_true(unavailable);
        check_profile("", 0, FALSE);
        check_value(ROOT "policy0" PREF, "performance");
        check_value(ROOT "policy8" PREF, "performance");
    } else if (!strcmp(argv[2], "missing")) {
        policy("policy0", "0", "power", MODES);
        policy("policy4", "4", NULL, NULL);
        refresh_profile();
        check_profile("", 0, FALSE);
        g_assert_cmpint(select_mode("performance"), ==, ERR_UNAVAILABLE);
        g_assert_cmpuint(writes, ==, 0);
    } else if (!strcmp(argv[2], "firmware")) {
        policy("policy0", "0", "performance", MODES);
        put(PLATFORM "_choices", "low-power quiet balanced");
        put(PLATFORM, "quiet");
        refresh_profile();
        check_profile("power-saver", 2, FALSE);
        g_assert_cmpint(select_mode("balanced"), ==, -1);
        check_profile("balanced", 2, FALSE);
        check_value(ROOT "policy0" PREF, "performance");
        g_assert_cmpuint(writes, ==, 1);
    } else if (!strcmp(argv[2], "default")) {
        policy("policy0", "0", "default", "default " MODES);
        refresh_profile();
        check_profile("", 3, TRUE);
    } else {
        g_assert_not_reached();
    }
    g_clear_pointer(&values[0], g_variant_unref);
    g_clear_pointer(&values[1], g_variant_unref);
    return 0;
}
"""


class CpuProfiles(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        source = POWER.read_text()
        start = source.index("#define PLATFORM")
        end = source.index("/* --- sleep and power off")
        cls.tmp = tempfile.TemporaryDirectory()
        harness = Path(cls.tmp.name) / "cpu-profiles.c"
        cls.binary = Path(cls.tmp.name) / "cpu-profiles"
        util = UTIL.read_text()
        real_read = util[util.index("char *read_text("):util.index("gint64 read_int(")]
        harness.write_text(STUBS.replace("/* REAL_READ_TEXT */", real_read) + source[start:end] + MAIN)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function", "-Werror",
                        "-o", str(cls.binary), str(harness), *flags], check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_policy_modes(self):
        for case in ("nonzero", "mixed", "unsupported", "failed-write", "missing", "firmware", "default",
                     "active-intel", "passive-intel", "intel-powersave", "intel-unknown-governor",
                     "affected-ebusy", "affected-eio", "affected-partial-eio", "affected-partial-ebusy",
                     "affected-missing", "driver-eio", "driver-partial-eio", "driver-empty",
                     "driver-missing", "epp-eio", "choices-partial-eio"):
            with self.subTest(case=case), tempfile.TemporaryDirectory(dir=self.tmp.name) as root:
                result = subprocess.run([str(self.binary), root, case], capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
