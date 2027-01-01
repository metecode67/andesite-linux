/* getconf: print system configuration values.
 * Part of Andesite Linux, MIT licence. The tables name everything that musl's
 * sysconf(3), pathconf(3) and confstr(3) define. Names are accepted with and
 * without a leading underscore and "SC_", "PC_", "CS_" or "POSIX_". */
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct name { const char *name; int id; };

static const struct name sys[] = {
	{ "ARG_MAX", _SC_ARG_MAX },
	{ "CHILD_MAX", _SC_CHILD_MAX },
	{ "CLK_TCK", _SC_CLK_TCK },
	{ "NGROUPS_MAX", _SC_NGROUPS_MAX },
	{ "OPEN_MAX", _SC_OPEN_MAX },
	{ "STREAM_MAX", _SC_STREAM_MAX },
	{ "TZNAME_MAX", _SC_TZNAME_MAX },
	{ "JOB_CONTROL", _SC_JOB_CONTROL },
	{ "SAVED_IDS", _SC_SAVED_IDS },
	{ "REALTIME_SIGNALS", _SC_REALTIME_SIGNALS },
	{ "PRIORITY_SCHEDULING", _SC_PRIORITY_SCHEDULING },
	{ "TIMERS", _SC_TIMERS },
	{ "ASYNCHRONOUS_IO", _SC_ASYNCHRONOUS_IO },
	{ "PRIORITIZED_IO", _SC_PRIORITIZED_IO },
	{ "SYNCHRONIZED_IO", _SC_SYNCHRONIZED_IO },
	{ "FSYNC", _SC_FSYNC },
	{ "MAPPED_FILES", _SC_MAPPED_FILES },
	{ "MEMLOCK", _SC_MEMLOCK },
	{ "MEMLOCK_RANGE", _SC_MEMLOCK_RANGE },
	{ "MEMORY_PROTECTION", _SC_MEMORY_PROTECTION },
	{ "MESSAGE_PASSING", _SC_MESSAGE_PASSING },
	{ "SEMAPHORES", _SC_SEMAPHORES },
	{ "SHARED_MEMORY_OBJECTS", _SC_SHARED_MEMORY_OBJECTS },
	{ "AIO_LISTIO_MAX", _SC_AIO_LISTIO_MAX },
	{ "AIO_MAX", _SC_AIO_MAX },
	{ "AIO_PRIO_DELTA_MAX", _SC_AIO_PRIO_DELTA_MAX },
	{ "DELAYTIMER_MAX", _SC_DELAYTIMER_MAX },
	{ "MQ_OPEN_MAX", _SC_MQ_OPEN_MAX },
	{ "MQ_PRIO_MAX", _SC_MQ_PRIO_MAX },
	{ "VERSION", _SC_VERSION },
	{ "PAGE_SIZE", _SC_PAGE_SIZE },
	{ "PAGESIZE", _SC_PAGESIZE },
	{ "RTSIG_MAX", _SC_RTSIG_MAX },
	{ "SEM_NSEMS_MAX", _SC_SEM_NSEMS_MAX },
	{ "SEM_VALUE_MAX", _SC_SEM_VALUE_MAX },
	{ "SIGQUEUE_MAX", _SC_SIGQUEUE_MAX },
	{ "TIMER_MAX", _SC_TIMER_MAX },
	{ "BC_BASE_MAX", _SC_BC_BASE_MAX },
	{ "BC_DIM_MAX", _SC_BC_DIM_MAX },
	{ "BC_SCALE_MAX", _SC_BC_SCALE_MAX },
	{ "BC_STRING_MAX", _SC_BC_STRING_MAX },
	{ "COLL_WEIGHTS_MAX", _SC_COLL_WEIGHTS_MAX },
	{ "EXPR_NEST_MAX", _SC_EXPR_NEST_MAX },
	{ "LINE_MAX", _SC_LINE_MAX },
	{ "RE_DUP_MAX", _SC_RE_DUP_MAX },
	{ "2_VERSION", _SC_2_VERSION },
	{ "2_C_BIND", _SC_2_C_BIND },
	{ "2_C_DEV", _SC_2_C_DEV },
	{ "2_FORT_DEV", _SC_2_FORT_DEV },
	{ "2_FORT_RUN", _SC_2_FORT_RUN },
	{ "2_SW_DEV", _SC_2_SW_DEV },
	{ "2_LOCALEDEF", _SC_2_LOCALEDEF },
	{ "UIO_MAXIOV", _SC_UIO_MAXIOV },
	{ "IOV_MAX", _SC_IOV_MAX },
	{ "THREADS", _SC_THREADS },
	{ "THREAD_SAFE_FUNCTIONS", _SC_THREAD_SAFE_FUNCTIONS },
	{ "GETGR_R_SIZE_MAX", _SC_GETGR_R_SIZE_MAX },
	{ "GETPW_R_SIZE_MAX", _SC_GETPW_R_SIZE_MAX },
	{ "LOGIN_NAME_MAX", _SC_LOGIN_NAME_MAX },
	{ "TTY_NAME_MAX", _SC_TTY_NAME_MAX },
	{ "THREAD_DESTRUCTOR_ITERATIONS", _SC_THREAD_DESTRUCTOR_ITERATIONS },
	{ "THREAD_KEYS_MAX", _SC_THREAD_KEYS_MAX },
	{ "THREAD_STACK_MIN", _SC_THREAD_STACK_MIN },
	{ "THREAD_THREADS_MAX", _SC_THREAD_THREADS_MAX },
	{ "THREAD_ATTR_STACKADDR", _SC_THREAD_ATTR_STACKADDR },
	{ "THREAD_ATTR_STACKSIZE", _SC_THREAD_ATTR_STACKSIZE },
	{ "THREAD_PRIORITY_SCHEDULING", _SC_THREAD_PRIORITY_SCHEDULING },
	{ "THREAD_PRIO_INHERIT", _SC_THREAD_PRIO_INHERIT },
	{ "THREAD_PRIO_PROTECT", _SC_THREAD_PRIO_PROTECT },
	{ "THREAD_PROCESS_SHARED", _SC_THREAD_PROCESS_SHARED },
	{ "NPROCESSORS_CONF", _SC_NPROCESSORS_CONF },
	{ "NPROCESSORS_ONLN", _SC_NPROCESSORS_ONLN },
	{ "PHYS_PAGES", _SC_PHYS_PAGES },
	{ "AVPHYS_PAGES", _SC_AVPHYS_PAGES },
	{ "ATEXIT_MAX", _SC_ATEXIT_MAX },
	{ "PASS_MAX", _SC_PASS_MAX },
	{ "XOPEN_VERSION", _SC_XOPEN_VERSION },
	{ "XOPEN_XCU_VERSION", _SC_XOPEN_XCU_VERSION },
	{ "XOPEN_UNIX", _SC_XOPEN_UNIX },
	{ "XOPEN_CRYPT", _SC_XOPEN_CRYPT },
	{ "XOPEN_ENH_I18N", _SC_XOPEN_ENH_I18N },
	{ "XOPEN_SHM", _SC_XOPEN_SHM },
	{ "2_CHAR_TERM", _SC_2_CHAR_TERM },
	{ "2_UPE", _SC_2_UPE },
	{ "XOPEN_XPG2", _SC_XOPEN_XPG2 },
	{ "XOPEN_XPG3", _SC_XOPEN_XPG3 },
	{ "XOPEN_XPG4", _SC_XOPEN_XPG4 },
	{ "NZERO", _SC_NZERO },
	{ "XBS5_ILP32_OFF32", _SC_XBS5_ILP32_OFF32 },
	{ "XBS5_ILP32_OFFBIG", _SC_XBS5_ILP32_OFFBIG },
	{ "XBS5_LP64_OFF64", _SC_XBS5_LP64_OFF64 },
	{ "XBS5_LPBIG_OFFBIG", _SC_XBS5_LPBIG_OFFBIG },
	{ "XOPEN_LEGACY", _SC_XOPEN_LEGACY },
	{ "XOPEN_REALTIME", _SC_XOPEN_REALTIME },
	{ "XOPEN_REALTIME_THREADS", _SC_XOPEN_REALTIME_THREADS },
	{ "ADVISORY_INFO", _SC_ADVISORY_INFO },
	{ "BARRIERS", _SC_BARRIERS },
	{ "CLOCK_SELECTION", _SC_CLOCK_SELECTION },
	{ "CPUTIME", _SC_CPUTIME },
	{ "THREAD_CPUTIME", _SC_THREAD_CPUTIME },
	{ "MONOTONIC_CLOCK", _SC_MONOTONIC_CLOCK },
	{ "READER_WRITER_LOCKS", _SC_READER_WRITER_LOCKS },
	{ "SPIN_LOCKS", _SC_SPIN_LOCKS },
	{ "REGEXP", _SC_REGEXP },
	{ "SHELL", _SC_SHELL },
	{ "SPAWN", _SC_SPAWN },
	{ "SPORADIC_SERVER", _SC_SPORADIC_SERVER },
	{ "THREAD_SPORADIC_SERVER", _SC_THREAD_SPORADIC_SERVER },
	{ "TIMEOUTS", _SC_TIMEOUTS },
	{ "TYPED_MEMORY_OBJECTS", _SC_TYPED_MEMORY_OBJECTS },
	{ "2_PBS", _SC_2_PBS },
	{ "2_PBS_ACCOUNTING", _SC_2_PBS_ACCOUNTING },
	{ "2_PBS_LOCATE", _SC_2_PBS_LOCATE },
	{ "2_PBS_MESSAGE", _SC_2_PBS_MESSAGE },
	{ "2_PBS_TRACK", _SC_2_PBS_TRACK },
	{ "SYMLOOP_MAX", _SC_SYMLOOP_MAX },
	{ "STREAMS", _SC_STREAMS },
	{ "2_PBS_CHECKPOINT", _SC_2_PBS_CHECKPOINT },
	{ "V6_ILP32_OFF32", _SC_V6_ILP32_OFF32 },
	{ "V6_ILP32_OFFBIG", _SC_V6_ILP32_OFFBIG },
	{ "V6_LP64_OFF64", _SC_V6_LP64_OFF64 },
	{ "V6_LPBIG_OFFBIG", _SC_V6_LPBIG_OFFBIG },
	{ "HOST_NAME_MAX", _SC_HOST_NAME_MAX },
	{ "TRACE", _SC_TRACE },
	{ "TRACE_EVENT_FILTER", _SC_TRACE_EVENT_FILTER },
	{ "TRACE_INHERIT", _SC_TRACE_INHERIT },
	{ "TRACE_LOG", _SC_TRACE_LOG },
	{ "IPV6", _SC_IPV6 },
	{ "RAW_SOCKETS", _SC_RAW_SOCKETS },
	{ "V7_ILP32_OFF32", _SC_V7_ILP32_OFF32 },
	{ "V7_ILP32_OFFBIG", _SC_V7_ILP32_OFFBIG },
	{ "V7_LP64_OFF64", _SC_V7_LP64_OFF64 },
	{ "V7_LPBIG_OFFBIG", _SC_V7_LPBIG_OFFBIG },
	{ "SS_REPL_MAX", _SC_SS_REPL_MAX },
	{ "TRACE_EVENT_NAME_MAX", _SC_TRACE_EVENT_NAME_MAX },
	{ "TRACE_NAME_MAX", _SC_TRACE_NAME_MAX },
	{ "TRACE_SYS_MAX", _SC_TRACE_SYS_MAX },
	{ "TRACE_USER_EVENT_MAX", _SC_TRACE_USER_EVENT_MAX },
	{ "XOPEN_STREAMS", _SC_XOPEN_STREAMS },
	{ "THREAD_ROBUST_PRIO_INHERIT", _SC_THREAD_ROBUST_PRIO_INHERIT },
	{ "THREAD_ROBUST_PRIO_PROTECT", _SC_THREAD_ROBUST_PRIO_PROTECT },
	{ "MINSIGSTKSZ", _SC_MINSIGSTKSZ },
	{ "SIGSTKSZ", _SC_SIGSTKSZ },
	{ 0, 0 }
};

static const struct name path[] = {
	{ "LINK_MAX", _PC_LINK_MAX },
	{ "MAX_CANON", _PC_MAX_CANON },
	{ "MAX_INPUT", _PC_MAX_INPUT },
	{ "NAME_MAX", _PC_NAME_MAX },
	{ "PATH_MAX", _PC_PATH_MAX },
	{ "PIPE_BUF", _PC_PIPE_BUF },
	{ "CHOWN_RESTRICTED", _PC_CHOWN_RESTRICTED },
	{ "NO_TRUNC", _PC_NO_TRUNC },
	{ "VDISABLE", _PC_VDISABLE },
	{ "SYNC_IO", _PC_SYNC_IO },
	{ "ASYNC_IO", _PC_ASYNC_IO },
	{ "PRIO_IO", _PC_PRIO_IO },
	{ "SOCK_MAXBUF", _PC_SOCK_MAXBUF },
	{ "FILESIZEBITS", _PC_FILESIZEBITS },
	{ "REC_INCR_XFER_SIZE", _PC_REC_INCR_XFER_SIZE },
	{ "REC_MAX_XFER_SIZE", _PC_REC_MAX_XFER_SIZE },
	{ "REC_MIN_XFER_SIZE", _PC_REC_MIN_XFER_SIZE },
	{ "REC_XFER_ALIGN", _PC_REC_XFER_ALIGN },
	{ "ALLOC_SIZE_MIN", _PC_ALLOC_SIZE_MIN },
	{ "SYMLINK_MAX", _PC_SYMLINK_MAX },
	{ "2_SYMLINKS", _PC_2_SYMLINKS },
	{ 0, 0 }
};

static const struct name str[] = {
	{ "PATH", _CS_PATH },
	{ "POSIX_V6_WIDTH_RESTRICTED_ENVS", _CS_POSIX_V6_WIDTH_RESTRICTED_ENVS },
	{ "GNU_LIBC_VERSION", _CS_GNU_LIBC_VERSION },
	{ "GNU_LIBPTHREAD_VERSION", _CS_GNU_LIBPTHREAD_VERSION },
	{ "POSIX_V5_WIDTH_RESTRICTED_ENVS", _CS_POSIX_V5_WIDTH_RESTRICTED_ENVS },
	{ "POSIX_V7_WIDTH_RESTRICTED_ENVS", _CS_POSIX_V7_WIDTH_RESTRICTED_ENVS },
	{ "POSIX_V6_ILP32_OFF32_CFLAGS", _CS_POSIX_V6_ILP32_OFF32_CFLAGS },
	{ "POSIX_V6_ILP32_OFF32_LDFLAGS", _CS_POSIX_V6_ILP32_OFF32_LDFLAGS },
	{ "POSIX_V6_ILP32_OFF32_LIBS", _CS_POSIX_V6_ILP32_OFF32_LIBS },
	{ "POSIX_V6_ILP32_OFF32_LINTFLAGS", _CS_POSIX_V6_ILP32_OFF32_LINTFLAGS },
	{ "POSIX_V6_ILP32_OFFBIG_CFLAGS", _CS_POSIX_V6_ILP32_OFFBIG_CFLAGS },
	{ "POSIX_V6_ILP32_OFFBIG_LDFLAGS", _CS_POSIX_V6_ILP32_OFFBIG_LDFLAGS },
	{ "POSIX_V6_ILP32_OFFBIG_LIBS", _CS_POSIX_V6_ILP32_OFFBIG_LIBS },
	{ "POSIX_V6_ILP32_OFFBIG_LINTFLAGS", _CS_POSIX_V6_ILP32_OFFBIG_LINTFLAGS },
	{ "POSIX_V6_LP64_OFF64_CFLAGS", _CS_POSIX_V6_LP64_OFF64_CFLAGS },
	{ "POSIX_V6_LP64_OFF64_LDFLAGS", _CS_POSIX_V6_LP64_OFF64_LDFLAGS },
	{ "POSIX_V6_LP64_OFF64_LIBS", _CS_POSIX_V6_LP64_OFF64_LIBS },
	{ "POSIX_V6_LP64_OFF64_LINTFLAGS", _CS_POSIX_V6_LP64_OFF64_LINTFLAGS },
	{ "POSIX_V6_LPBIG_OFFBIG_CFLAGS", _CS_POSIX_V6_LPBIG_OFFBIG_CFLAGS },
	{ "POSIX_V6_LPBIG_OFFBIG_LDFLAGS", _CS_POSIX_V6_LPBIG_OFFBIG_LDFLAGS },
	{ "POSIX_V6_LPBIG_OFFBIG_LIBS", _CS_POSIX_V6_LPBIG_OFFBIG_LIBS },
	{ "POSIX_V6_LPBIG_OFFBIG_LINTFLAGS", _CS_POSIX_V6_LPBIG_OFFBIG_LINTFLAGS },
	{ "POSIX_V7_ILP32_OFF32_CFLAGS", _CS_POSIX_V7_ILP32_OFF32_CFLAGS },
	{ "POSIX_V7_ILP32_OFF32_LDFLAGS", _CS_POSIX_V7_ILP32_OFF32_LDFLAGS },
	{ "POSIX_V7_ILP32_OFF32_LIBS", _CS_POSIX_V7_ILP32_OFF32_LIBS },
	{ "POSIX_V7_ILP32_OFF32_LINTFLAGS", _CS_POSIX_V7_ILP32_OFF32_LINTFLAGS },
	{ "POSIX_V7_ILP32_OFFBIG_CFLAGS", _CS_POSIX_V7_ILP32_OFFBIG_CFLAGS },
	{ "POSIX_V7_ILP32_OFFBIG_LDFLAGS", _CS_POSIX_V7_ILP32_OFFBIG_LDFLAGS },
	{ "POSIX_V7_ILP32_OFFBIG_LIBS", _CS_POSIX_V7_ILP32_OFFBIG_LIBS },
	{ "POSIX_V7_ILP32_OFFBIG_LINTFLAGS", _CS_POSIX_V7_ILP32_OFFBIG_LINTFLAGS },
	{ "POSIX_V7_LP64_OFF64_CFLAGS", _CS_POSIX_V7_LP64_OFF64_CFLAGS },
	{ "POSIX_V7_LP64_OFF64_LDFLAGS", _CS_POSIX_V7_LP64_OFF64_LDFLAGS },
	{ "POSIX_V7_LP64_OFF64_LIBS", _CS_POSIX_V7_LP64_OFF64_LIBS },
	{ "POSIX_V7_LP64_OFF64_LINTFLAGS", _CS_POSIX_V7_LP64_OFF64_LINTFLAGS },
	{ "POSIX_V7_LPBIG_OFFBIG_CFLAGS", _CS_POSIX_V7_LPBIG_OFFBIG_CFLAGS },
	{ "POSIX_V7_LPBIG_OFFBIG_LDFLAGS", _CS_POSIX_V7_LPBIG_OFFBIG_LDFLAGS },
	{ "POSIX_V7_LPBIG_OFFBIG_LIBS", _CS_POSIX_V7_LPBIG_OFFBIG_LIBS },
	{ "POSIX_V7_LPBIG_OFFBIG_LINTFLAGS", _CS_POSIX_V7_LPBIG_OFFBIG_LINTFLAGS },
	{ "V6_ENV", _CS_V6_ENV },
	{ "V7_ENV", _CS_V7_ENV },
	{ "POSIX_V7_THREADS_CFLAGS", _CS_POSIX_V7_THREADS_CFLAGS },
	{ "POSIX_V7_THREADS_LDFLAGS", _CS_POSIX_V7_THREADS_LDFLAGS },
	{ 0, 0 }
};

static const struct { const char *name; long long value; } fixed[] = {
	{ "CHAR_BIT", CHAR_BIT }, { "CHAR_MAX", CHAR_MAX }, { "CHAR_MIN", CHAR_MIN },
	{ "INT_MAX", INT_MAX }, { "INT_MIN", INT_MIN }, { "LONG_BIT", LONG_BIT },
	{ "LONG_MAX", LONG_MAX }, { "LONG_MIN", LONG_MIN }, { "SCHAR_MAX", SCHAR_MAX },
	{ "SCHAR_MIN", SCHAR_MIN }, { "SHRT_MAX", SHRT_MAX }, { "SHRT_MIN", SHRT_MIN },
	{ "SSIZE_MAX", SSIZE_MAX }, { "UCHAR_MAX", UCHAR_MAX }, { "UINT_MAX", UINT_MAX },
	{ "USHRT_MAX", USHRT_MAX }, { "WORD_BIT", WORD_BIT }, { "NL_ARGMAX", NL_ARGMAX },
	{ "NL_LANGMAX", NL_LANGMAX }, { "NL_MSGMAX", NL_MSGMAX }, { "NL_SETMAX", NL_SETMAX },
	{ "NL_TEXTMAX", NL_TEXTMAX }, { "NZERO", NZERO }, { "TMP_MAX", 10000 },
	{ "_POSIX_PATH_MAX", _POSIX_PATH_MAX }, { "_POSIX_NAME_MAX", _POSIX_NAME_MAX },
	{ "_POSIX_ARG_MAX", _POSIX_ARG_MAX }, { "_POSIX_OPEN_MAX", _POSIX_OPEN_MAX },
	{ "_POSIX_PIPE_BUF", _POSIX_PIPE_BUF }, { "_POSIX2_LINE_MAX", _POSIX2_LINE_MAX },
	{ 0, 0 }
};

static const char *bare(const char *s)
{
	static const char *const prefix[] = { "SC_", "PC_", "CS_", "POSIX_" };
	while (*s == '_') s++;
	for (size_t i = 0; i < sizeof prefix / sizeof *prefix; i++)
		if (!strncmp(s, prefix[i], strlen(prefix[i]))) s += strlen(prefix[i]);
	return s;
}

static const struct name *find(const struct name *t, const char *want)
{
	for (; t->name; t++)
		if (!strcmp(bare(t->name), want)) return t;
	return 0;
}

static void number(long v, int error)
{
	if (v == -1 && !error) puts("undefined");
	else printf("%ld\n", v);
}

static int show(const char *arg, const char *file, int quiet)
{
	const struct name *n;
	const char *want = bare(arg);
	for (size_t i = 0; fixed[i].name; i++)
		if (!strcmp(fixed[i].name, arg)) return printf("%lld\n", fixed[i].value) < 0;
	if (!strcmp(arg, "ULONG_MAX")) return printf("%lu\n", ULONG_MAX) < 0;
	if (!file) {
		if ((n = find(sys, want))) {
			errno = 0;
			long v = sysconf(n->id);
			if (v == -1 && errno) { perror(arg); return 1; }
			number(v, errno);
			return 0;
		}
		if ((n = find(str, want))) {
			size_t len = confstr(n->id, 0, 0);
			char *buf = len ? malloc(len) : 0;
			if (buf) confstr(n->id, buf, len);
			puts(buf ? buf : "");
			free(buf);
			return 0;
		}
	}
	if ((n = find(path, want))) {
		if (!file) {
			if (!quiet) fprintf(stderr, "getconf: %s needs a path\n", arg);
			return 1;
		}
		errno = 0;
		long v = pathconf(file, n->id);
		if (v == -1 && errno) { perror(file); return 1; }
		number(v, errno);
		return 0;
	}
	if (!quiet) fprintf(stderr, "getconf: unknown variable: %s\n", arg);
	return 1;
}

static int in_fixed(const char *name)
{
	for (size_t i = 0; fixed[i].name; i++)
		if (!strcmp(fixed[i].name, name))
			return 1;
	return 0;
}

static int all(const char *file)
{
	for (size_t i = 0; fixed[i].name; i++) {
		printf("%-34s ", fixed[i].name);
		show(fixed[i].name, 0, 1);
	}
	printf("%-34s ", "ULONG_MAX");
	show("ULONG_MAX", 0, 1);
	for (const struct name *n = sys; n->name; n++) {
		if (in_fixed(n->name))
			continue;
		printf("%-34s ", n->name);
		show(n->name, 0, 1);
	}
	for (const struct name *n = str; n->name; n++) { printf("%-34s ", n->name); show(n->name, 0, 1); }
	for (const struct name *n = path; n->name; n++) { printf("%-34s ", n->name); show(n->name, file, 1); }
	return 0;
}

int main(int argc, char **argv)
{
	int rc, c;
	int list = 0;
	while ((c = getopt(argc, argv, "+av:")) != -1) switch (c) {
	case 'a': list = 1; break;
	case 'v': break; /* only one programming environment exists */
	default: goto usage;
	}
	argc -= optind;
	argv += optind;
	if (list && argc <= 1) rc = all(argc ? argv[0] : "/");
	else if (!list && (argc == 1 || argc == 2)) rc = show(argv[0], argv[1], 0);
	else {
usage:
		fprintf(stderr, "usage: getconf [-v specification] name [path]\n       getconf -a [path]\n");
		return 2;
	}
	if (fflush(stdout)) { perror("getconf"); return 1; }
	return rc;
}
