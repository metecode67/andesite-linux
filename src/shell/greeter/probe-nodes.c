/* A stalled render node must not hide a working adapter or hold up login.
 * SPDX-License-Identifier: MIT */
#include "probe-nodes.h"
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int64_t now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* A child exit just before this wait is already pending. The next loop checks
 * the clock again after an unrelated signal or coalesced SIGCHLD. */
static void wait_until(const sigset_t *set, int64_t until)
{
	int64_t left = until - now_ms();
	if (left > 0) {
		struct timespec t = { left / 1000, left % 1000 * 1000000 };
		sigtimedwait(set, NULL, &t);
	}
}

int probe_nodes(char *const nodes[], size_t count, int (*check)(const char *),
                unsigned budget_ms, unsigned stagger_ms)
{
	pid_t parent = getpid(), *pids = calloc(count, sizeof *pids);
	sigset_t set, oldset;
	struct sigaction def = { .sa_handler = SIG_DFL }, oldact;
	size_t launched = 0, active = 0;
	int good = 0;
	int64_t deadline = now_ms() + budget_ms, next = 0;
	if (!pids)
		return 0;
	sigemptyset(&set);
	sigaddset(&set, SIGCHLD);
	sigemptyset(&def.sa_mask);
	if (sigprocmask(SIG_BLOCK, &set, &oldset) < 0)
		goto done;
	if (sigaction(SIGCHLD, &def, &oldact) < 0)
		goto unmask;

	for (;;) {
		for (size_t i = 0; i < launched; i++) {
			int status;
			if (pids[i] > 0 && waitpid(pids[i], &status, WNOHANG) == pids[i]) {
				pids[i] = 0;
				active--;
				if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
					good = 1;
			}
		}
		int64_t now = now_ms();
		if (good || (!active && launched == count) || now >= deadline)
			break;
		/* In the usual case the first adapter answers before the next is
		 * touched. Hedge only a slow attempt; do not restart its clock. */
		if (launched < count && (!active || now >= next)) {
			pid_t p = fork();
			if (p == 0) {
				if (prctl(PR_SET_PDEATHSIG, SIGKILL) < 0 || getppid() != parent)
					_exit(1);
				sigprocmask(SIG_SETMASK, &oldset, NULL);
				int ok = check(nodes[launched]);
				fflush(stdout);
				_exit(ok ? 0 : 1); /* never run driver exit handlers */
			}
			pids[launched++] = p;
			if (p > 0)
				active++;
			next = now + stagger_ms;
			continue;
		}
		wait_until(&set, launched < count && next < deadline ? next : deadline);
	}

	for (size_t i = 0; i < launched; i++)
		if (pids[i] > 0)
			kill(pids[i], SIGKILL);
	/* Reap normally killable children, but never hang login waiting on an
	 * uninterruptible kernel driver. The session supervisor reaps orphans. */
	int64_t stop = now_ms() + 80;
	while (active) {
		for (size_t i = 0; i < launched; i++)
			if (pids[i] > 0 && waitpid(pids[i], NULL, WNOHANG) == pids[i]) {
				pids[i] = 0;
				active--;
			}
		if (!active || now_ms() >= stop)
			break;
		wait_until(&set, stop);
	}
	sigaction(SIGCHLD, &oldact, NULL);
unmask:
	sigprocmask(SIG_SETMASK, &oldset, NULL);
done:
	free(pids);
	return good;
}
