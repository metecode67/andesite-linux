/* gpu-check: exit 0 when a graphics processor can really draw with OpenGL ES.
 *
 * The render node says little: virtual cards have one without 3D, and a real
 * card may have no driver in Mesa. The login screen and the session ask this
 * program and draw with the CPU otherwise. A program of its own, so that a crash
 * in a driver is an answer as well.
 * SPDX-License-Identifier: MIT */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <fcntl.h>
#include <gbm.h>
#include <glob.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Far above what reading the driver from a slow disk takes: too little would leave a
 * computer with a good graphics processor without it. */
#ifndef SECONDS
#define SECONDS 15
#endif

static int check(const char *node)
{
	static const EGLint config[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	static const char *software[] = { "llvmpipe", "softpipe", "swrast", "lavapipe", "Software" };
	int fd = open(node, O_RDWR | O_CLOEXEC), good = 0;
	struct gbm_device *gbm = fd < 0 ? NULL : gbm_create_device(fd);
	EGLDisplay d = gbm ? eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL) : EGL_NO_DISPLAY;
	if (d != EGL_NO_DISPLAY && eglInitialize(d, NULL, NULL) && eglBindAPI(EGL_OPENGL_ES_API)) {
		EGLContext c = eglCreateContext(d, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, config);
		if (c != EGL_NO_CONTEXT && eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c)) {
			const char *name = (const char *)glGetString(GL_RENDERER);
			good = name != NULL;
			for (size_t i = 0; name && i < sizeof software / sizeof *software; i++)
				if (strstr(name, software[i]))
					good = 0;
			printf("%s: %s\n", node, name ? name : "no OpenGL ES");
		}
	}
	return good;
}

int main(void)
{
	/* A driver can hang inside open or EGL instead of failing. This deadline
	 * covers only work after main starts, not process startup or the dynamic
	 * loader; a caller that needs a whole-process bound must time the process.
	 * End by signal without the driver's exit handlers, like a crash. */
	sigset_t alarm_set;
	sigemptyset(&alarm_set);
	sigaddset(&alarm_set, SIGALRM);
	sigprocmask(SIG_UNBLOCK, &alarm_set, NULL);
	signal(SIGALRM, SIG_DFL);
	alarm(SECONDS);
	glob_t g;
	if (glob("/dev/dri/renderD*", 0, NULL, &g))
		return 1;
	for (size_t i = 0; i < g.gl_pathc; i++)
		if (check(g.gl_pathv[i])) {
			fflush(stdout);
			_exit(0); /* without the exit handlers of the driver */
		}
	fflush(stdout);
	_exit(1);
}
