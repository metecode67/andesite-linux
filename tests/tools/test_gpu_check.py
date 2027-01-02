"""Compile and exercise src/shell/greeter/gpu-check.c with stub EGL/GBM/glob."""
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import tempfile
import time
import unittest


TOP = Path(__file__).resolve().parents[2]
SOURCE = TOP / "src/shell/greeter/gpu-check.c"

EGL_H = r"""#ifndef TEST_EGL_H
#define TEST_EGL_H
#include <stdint.h>
typedef int32_t EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;
typedef intptr_t EGLAttrib;
typedef void *EGLDisplay;
typedef void *EGLContext;
typedef void *EGLSurface;
typedef void *EGLConfig;
#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_SURFACE ((EGLSurface)0)
#define EGL_NO_CONFIG_KHR ((EGLConfig)0)
#define EGL_OPENGL_ES_API 0x30A0
#define EGL_TRUE 1
#define EGL_FALSE 0
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define EGL_NONE 0x3038
EGLDisplay eglGetPlatformDisplay(EGLenum platform, void *native_display, const EGLAttrib *attrib_list);
EGLBoolean eglInitialize(EGLDisplay dpy, EGLint *major, EGLint *minor);
EGLBoolean eglBindAPI(EGLenum api);
EGLContext eglCreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context, const EGLint *attrib_list);
EGLBoolean eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx);
#endif
"""

EGLEXT_H = r"""#ifndef TEST_EGLEXT_H
#define TEST_EGLEXT_H
#include "egl.h"
#define EGL_PLATFORM_GBM_KHR 0x31DD
#endif
"""

GL2_H = r"""#ifndef TEST_GL2_H
#define TEST_GL2_H
typedef unsigned int GLenum;
typedef unsigned char GLubyte;
#define GL_RENDERER 0x1F01
const GLubyte *glGetString(GLenum name);
#endif
"""

GBM_H = r"""#ifndef TEST_GBM_H
#define TEST_GBM_H
struct gbm_device;
struct gbm_device *gbm_create_device(int fd);
#endif
"""

GLOB_H = r"""#ifndef TEST_GLOB_H
#define TEST_GLOB_H
#include <stddef.h>
typedef struct {
    size_t gl_pathc;
    char **gl_pathv;
} glob_t;
int fixture_glob(const char *pattern, int flags, int (*errfunc)(const char *, int), glob_t *pglob);
#endif
"""

STUB_C = r"""#include "EGL/egl.h"
#include "EGL/eglext.h"
#include "GLES2/gl2.h"
#include "gbm.h"
#include "glob.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct gbm_device {
    int fd;
};
static struct gbm_device gbm_device;
static char *path_list[32];
static char *path_argv[33];
static char path_storage[4096];

struct gbm_device *gbm_create_device(int fd)
{
    if (fd < 0)
        return NULL;
    gbm_device.fd = fd;
    return &gbm_device;
}

static int hangs(void)
{
    const char *value = getenv("GPU_CHECK_HANG");
    return value && *value && strcmp(value, "0") != 0;
}

EGLDisplay eglGetPlatformDisplay(EGLenum platform, void *native_display, const EGLAttrib *attrib_list)
{
    (void)platform;
    (void)attrib_list;
    if (!native_display)
        return EGL_NO_DISPLAY;
    return (EGLDisplay)native_display;
}

EGLBoolean eglInitialize(EGLDisplay dpy, EGLint *major, EGLint *minor)
{
    (void)dpy;
    (void)major;
    (void)minor;
    if (hangs())
        for (;;)
            pause();
    return EGL_TRUE;
}

EGLBoolean eglBindAPI(EGLenum api)
{
    return api == EGL_OPENGL_ES_API ? EGL_TRUE : EGL_FALSE;
}

EGLContext eglCreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context, const EGLint *attrib_list)
{
    (void)dpy;
    (void)config;
    (void)share_context;
    (void)attrib_list;
    return (EGLContext)(uintptr_t)1;
}

EGLBoolean eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx)
{
    (void)dpy;
    (void)draw;
    (void)read;
    (void)ctx;
    return EGL_TRUE;
}

const GLubyte *glGetString(GLenum name)
{
    if (name != GL_RENDERER)
        return NULL;
    const char *renderer = getenv("GPU_CHECK_RENDERER");
    return renderer && *renderer ? (const GLubyte *)renderer : NULL;
}

int fixture_glob(const char *pattern, int flags, int (*errfunc)(const char *, int), glob_t *pglob)
{
    (void)pattern;
    (void)flags;
    (void)errfunc;
    pglob->gl_pathc = 0;
    pglob->gl_pathv = NULL;
    const char *nodes = getenv("GPU_CHECK_RENDER_NODES");
    if (!nodes || !*nodes)
        return 3; /* GLOB_NOMATCH */
    if (strlen(nodes) >= sizeof path_storage)
        return 1;
    strcpy(path_storage, nodes);
    size_t count = 0;
    char *p = path_storage;
    while (*p && count < sizeof path_list / sizeof path_list[0]) {
        path_list[count] = p;
        path_argv[count] = p;
        count++;
        char *colon = strchr(p, ':');
        if (!colon)
            break;
        *colon = '\0';
        p = colon + 1;
    }
    if (count == 0)
        return 3;
    path_argv[count] = NULL;
    pglob->gl_pathc = count;
    pglob->gl_pathv = path_argv;
    return 0;
}
"""


@unittest.skipUnless(shutil.which("cc"), "needs a host C compiler")
class GpuCheck(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.scratch = tempfile.TemporaryDirectory(prefix="andesite-gpu-check.")
        root = Path(cls.scratch.name)
        stubs = root / "stubs"
        for directory in ("EGL", "GLES2"):
            (stubs / directory).mkdir(parents=True)
        (stubs / "EGL/egl.h").write_text(EGL_H)
        (stubs / "EGL/eglext.h").write_text(EGLEXT_H)
        (stubs / "GLES2/gl2.h").write_text(GL2_H)
        (stubs / "gbm.h").write_text(GBM_H)
        (stubs / "glob.h").write_text(GLOB_H)
        stub = root / "stub.c"
        stub.write_text(STUB_C)
        cls.binary = root / "gpu-check"
        subprocess.run(
            ["cc", "-D_GNU_SOURCE", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
             "-I", str(stubs), "-Dglob=fixture_glob", "-DSECONDS=2", str(SOURCE), str(stub),
             "-o", str(cls.binary)],
            check=True, capture_output=True, text=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        cls.scratch.cleanup()

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="andesite-gpu-check-run.")
        self.addCleanup(self.tmp.cleanup)
        self.nodes_dir = Path(self.tmp.name) / "dri"
        self.nodes_dir.mkdir()

    def run_gpu_check(self, nodes=("renderD128",), renderer="Mesa Intel(R) UHD Graphics",
                      hang=False, timeout=6):
        paths = []
        for node in nodes:
            path = self.nodes_dir / node
            path.write_text("fixture render node\n")
            paths.append(str(path))
        env = dict(os.environ,
                   GPU_CHECK_RENDER_NODES=":".join(paths),
                   GPU_CHECK_RENDERER=renderer)
        if hang:
            env["GPU_CHECK_HANG"] = "1"
        else:
            env.pop("GPU_CHECK_HANG", None)
        began = time.monotonic()
        try:
            result = subprocess.run([str(self.binary)], env=env, capture_output=True,
                                    text=True, timeout=timeout)
        except subprocess.TimeoutExpired:
            self.fail("gpu-check did not exit within the alarm bound")
        return result, time.monotonic() - began, paths

    def test_hardware_renderer_exits_zero(self):
        result, _, paths = self.run_gpu_check(renderer="Mesa Intel(R) UHD Graphics")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(f"{paths[0]}: Mesa Intel(R) UHD Graphics", result.stdout)

    def test_each_software_renderer_exits_one(self):
        for name in ("llvmpipe", "softpipe", "swrast", "lavapipe", "Software"):
            for renderer in (name, f"Mesa {name} (LLVM 20.1.0)"):
                with self.subTest(renderer=renderer):
                    result, _, paths = self.run_gpu_check(renderer=renderer)
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertIn(f"{paths[0]}: {renderer}", result.stdout)

    def test_no_render_node_exits_one(self):
        result, _, _ = self.run_gpu_check(nodes=())
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(result.stdout, "")

    def test_missing_renderer_name_exits_one(self):
        result, _, paths = self.run_gpu_check(renderer="")
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn(f"{paths[0]}: no OpenGL ES", result.stdout)

    def test_limit_leaves_time_for_a_slow_disk(self):
        limit = int(re.search(r"^#define SECONDS (\d+)$", SOURCE.read_text(), re.M)[1])
        self.assertTrue(10 <= limit <= 20, limit)

    def test_hanging_egl_call_is_killed_within_alarm_bound(self):
        result, elapsed, _ = self.run_gpu_check(hang=True, timeout=5)
        self.assertEqual(result.returncode, -signal.SIGALRM,
                         "gpu-check did not die from its 2 second SIGALRM")
        self.assertLess(elapsed, 4.0, "gpu-check took too long to honour its alarm")
        self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    unittest.main()
