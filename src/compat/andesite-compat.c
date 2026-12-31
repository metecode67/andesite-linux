/* andesite-compat: programs that were made for other Linux systems.
 *
 *   andesite-compat run PROGRAM [ARGUMENTS]     a command of the layer, a file, or an AppImage
 *   andesite-compat exec ARGV0 FILE [ARGUMENTS] what ld-stub calls
 *   andesite-compat admin [--offline] COMMAND   apt and dpkg, away from the user's files
 *   andesite-compat unpack ROOT FILE.deb...     for the first set-up, before there is a dpkg
 *
 * The layer is a small Debian system in a folder of the user. Everything here runs as the
 * user; there is no privileged part and no service. See docs/compat.md. */
#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static char root[PATH_MAX];
static char **args;
static size_t nargs, room;

static _Noreturn void __attribute__((format(printf, 2, 3))) die(int code, const char *f, ...)
{
  va_list ap;
  va_start(ap, f);
  fputs("andesite-compat: ", stderr);
  vfprintf(stderr, f, ap);
  fputc('\n', stderr);
  exit(code);
}

static void add(const char *s)
{
  if (nargs + 1 >= room) {
    room = room ? room * 2 : 128;
    args = realloc(args, room * sizeof(*args));
    if (!args)
      die(126, "out of memory");
  }
  args[nargs++] = (char *)s;
  args[nargs] = NULL;
}
#define ADD(...) do { const char *l[] = { __VA_ARGS__ }; for (size_t i = 0; i < sizeof(l) / sizeof(*l); i++) add(l[i]); } while (0)

static char *fmt(const char *f, ...)
{
  char *s;
  va_list ap;
  va_start(ap, f);
  if (vasprintf(&s, f, ap) < 0)
    die(126, "out of memory");
  va_end(ap);
  return s;
}

static void bind(const char *how, const char *path)
{
  if (path && *path == '/')
    ADD(how, path, path);
}

static const char *home(void)
{
  const char *h = getenv("HOME");
  if (!h || *h != '/')
    die(126, "HOME is not set");
  return h;
}

static void find_root(void)
{
  const char *own = getenv("ANDESITE_COMPAT_ROOT"), *data = getenv("XDG_DATA_HOME");
  int n = own ? snprintf(root, sizeof(root), "%s", own)
    : data && *data == '/' ? snprintf(root, sizeof(root), "%s/andesite/compat/root", data)
    : snprintf(root, sizeof(root), "%s/.local/share/andesite/compat/root", home());
  if (n < 0 || (size_t)n >= sizeof(root) || *root != '/')
    die(126, "the path of the layer is not usable");
}

/* The parts that both ways of running share: the layer's own system folders. */
static void base(const char *how)
{
  ADD("/usr/bin/bwrap", "--unshare-user", how, fmt("%s/usr", root), "/usr", how, fmt("%s/etc", root), "/etc",
    how, fmt("%s/var", root), "/var", "--symlink", "usr/bin", "/bin", "--symlink", "usr/sbin", "/sbin",
    "--symlink", "usr/lib", "/lib", "--symlink", "usr/lib64", "/lib64", "--proc", "/proc", "--dev", "/dev");
}

/* Lets a call through as if it had worked. A user namespace without a helper that has root
 * knows one user only, so a package that gives a file to the group "mail" would fail. Those
 * owners mean nothing here: all files of the layer belong to the user. */
static int pretend_owners(void)
{
  static const unsigned calls[] = { SYS_chown, SYS_fchown, SYS_lchown, SYS_fchownat, SYS_mknod, SYS_mknodat,
    SYS_setuid, SYS_setgid, SYS_setreuid, SYS_setregid, SYS_setresuid, SYS_setresgid, SYS_setgroups };
  enum { N = sizeof(calls) / sizeof(*calls) };
  struct sock_filter code[N + 6];
  size_t k = 0;
  code[k++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch));
  code[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 0, N + 1);
  code[k++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr));
  for (size_t i = 0; i < N; i++)
    code[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, calls[i], (unsigned char)(N - i), 0);
  code[k++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
  code[k++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO);
  int fd = memfd_create("seccomp", 0);
  if (fd < 0 || write(fd, code, k * sizeof(*code)) != (ssize_t)(k * sizeof(*code)) || lseek(fd, 0, SEEK_SET))
    die(126, "seccomp: %s", strerror(errno));
  return fd;
}

static _Noreturn void start(void)
{
  execv(args[0], args);
  die(126, "%s: %s", args[0], strerror(errno));
}

static _Noreturn void admin(int argc, char **argv)
{
  int offline = argc && !strcmp(*argv, "--offline");
  if (argc <= offline)
    die(2, "admin needs a command");
  base("--bind");
  ADD("--uid", "0", "--gid", "0", "--unshare-pid", "--unshare-ipc", "--unshare-uts", "--unshare-cgroup-try",
    "--die-with-parent", "--tmpfs", "/tmp", "--tmpfs", "/run", "--dir", "/root", "--chdir", "/",
    "--cap-add", "CAP_DAC_OVERRIDE", "--cap-add", "CAP_FOWNER", "--cap-add", "CAP_FSETID",
    "--cap-add", "CAP_SETFCAP", "--cap-add", "CAP_SYS_CHROOT", "--seccomp", fmt("%d", pretend_owners()));
  if (offline)
    add("--unshare-net");
  else
    ADD("--ro-bind-try", "/etc/resolv.conf", "/etc/resolv.conf");
  ADD("--clearenv", "--setenv", "PATH", "/usr/sbin:/usr/bin", "--setenv", "HOME", "/root", "--setenv", "LC_ALL", "C.UTF-8",
    "--setenv", "DEBIAN_FRONTEND", "noninteractive");
  static const char *const keep[] = { "http_proxy", "https_proxy", "no_proxy" };
  for (size_t i = 0; i < 3; i++)
    if (getenv(keep[i]))
      ADD("--setenv", keep[i], getenv(keep[i]));
  add("--");
  for (int i = offline; i < argc; i++)
    add(argv[i]);
  start();
}

/* Where the file system behind an AppImage's own small program begins, or 0 */
static off_t appimage_offset(const char *file)
{
  Elf64_Ehdr h;
  int fd = open(file, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return 0;
  int ok = read(fd, &h, sizeof(h)) == sizeof(h) && !memcmp(h.e_ident, ELFMAG, SELFMAG)
    && h.e_ident[EI_CLASS] == ELFCLASS64 && !memcmp(h.e_ident + 8, "AI\2", 3);
  close(fd);
  return ok ? (off_t)(h.e_shoff + (Elf64_Off)h.e_shentsize * h.e_shnum) : 0;
}

static int run_and_wait(char *const *argv)
{
  int status;
  pid_t pid = fork();
  if (!pid) {
    execv(argv[0], argv);
    _exit(126);
  }
  return pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* Unpacks an AppImage once. Later starts read plain files, which is faster than a compressed
 * file system in user space, and needs neither FUSE nor a program with raised rights. */
static char *appimage_folder(const char *file, off_t offset)
{
  struct stat st;
  const char *cache = getenv("XDG_CACHE_HOME");
  char *top = cache && *cache == '/' ? fmt("%s/andesite", cache) : fmt("%s/.cache/andesite", home());
  if (stat(file, &st))
    die(126, "%s: %s", file, strerror(errno));
  char *dir = fmt("%s/appimage-%llx-%llx-%llx%09lx", top, (unsigned long long)st.st_dev, (unsigned long long)st.st_ino,
    (unsigned long long)st.st_mtim.tv_sec, st.st_mtim.tv_nsec);
  if (!access(dir, X_OK))
    return dir;
  char *part = fmt("%s.%d", dir, getpid());
  char *mk[] = { "/usr/bin/mkdir", "-p", top, NULL };
  char *un[] = { "/usr/bin/unsquashfs", "-q", "-n", "-no-xattrs", "-o", fmt("%lld", (long long)offset), "-d", part, (char *)file, NULL };
  if (run_and_wait(mk) || run_and_wait(un))
    die(126, "%s could not be unpacked", file);
  if (rename(part, dir) && access(dir, X_OK))
    die(126, "%s: %s", dir, strerror(errno));
  return dir;
}

static _Noreturn void run(const char *argv0, const char *program, int argc, char **argv)
{
  char cwd[PATH_MAX], *real = strchr(program, '/') ? realpath(program, NULL) : NULL, *dir = NULL;
  if (access(fmt("%s/usr/bin/dpkg", root), F_OK))
    die(127, "programs from other systems are not set up yet. Turn them on in Software, or run: andesite-compat-setup");
  off_t offset = real ? appimage_offset(real) : 0;
  if (offset)
    dir = appimage_folder(real, offset);
  base("--ro-bind");
  /* the user's own things, at their usual places */
  static const char *const own[] = { "/home", "/media", "/mnt", "/run/media", "/opt", "/srv", "/tmp" };
  for (size_t i = 0; i < sizeof(own) / sizeof(*own); i++)
    bind("--bind-try", own[i]);
  bind("--bind-try", home());
  bind("--bind-try", getenv("XDG_RUNTIME_DIR"));
  /* over files only: a package may have put a link there, and nothing can be mounted on that */
  static const char *const files[] = { "/etc/resolv.conf", "/etc/hosts", "/etc/passwd", "/etc/group", "/etc/localtime", "/etc/machine-id" };
  for (size_t i = 0; i < sizeof(files) / sizeof(*files); i++) {
    struct stat st;
    if (!lstat(fmt("%s%s", root, files[i]), &st) && S_ISREG(st.st_mode))
      bind("--ro-bind-try", files[i]);
  }
  static const char *const system[] = { "/run/dbus", "/run/udev", "/sys", "/usr/local/bin" };
  for (size_t i = 0; i < sizeof(system) / sizeof(*system); i++)
    bind("--ro-bind-try", system[i]);
  static const char *const devices[] = { "/dev/dri", "/dev/snd", "/dev/input", "/dev/kvm", "/dev/shm", "/dev/fuse" };
  for (size_t i = 0; i < sizeof(devices) / sizeof(*devices); i++)
    bind("--dev-bind-try", devices[i]);
  ADD("--ro-bind-try", "/usr/share/fonts", "/usr/local/share/fonts", "--ro-bind-try", "/usr/share/icons", "/usr/local/share/icons",
    "--ro-bind-try", "/usr/share/themes", "/usr/local/share/themes");
  /* the layer lies in the user's folder: a program must not change it behind apt's back */
  ADD("--ro-bind", root, root);
  /* where Andesite's own libraries look for their parts means nothing in the layer */
  static const char *const drop[] = { "GIO_MODULE_DIR", "GIO_EXTRA_MODULES", "GTK_PATH", "GDK_PIXBUF_MODULE_FILE", "GST_PLUGIN_PATH", "LD_PRELOAD" };
  for (size_t i = 0; i < sizeof(drop) / sizeof(*drop); i++)
    ADD("--unsetenv", drop[i]);
  ADD("--setenv", "ELECTRON_OZONE_PLATFORM_HINT", "auto", "--setenv", "ANDESITE_COMPAT", "1");
  if (dir)
    ADD("--setenv", "APPIMAGE", real, "--setenv", "APPDIR", dir, "--setenv", "ARGV0", argv0);
  if (getcwd(cwd, sizeof(cwd)))
    ADD("--chdir", cwd);
  if (!dir)
    ADD("--argv0", argv0);
  ADD("--", dir ? fmt("%s/AppRun", dir) : real ? real : program);
  for (int i = 0; i < argc; i++)
    add(argv[i]);
  start();
}

/* Writes the files of a .deb into ROOT: an ar archive whose member data.tar.* is the package. */
static void unpack(const char *deb)
{
  char h[61] = "", magic[8], comp[8] = "--xz";
  int fd = open(deb, O_RDONLY | O_CLOEXEC), status, p[2];
  long long size;
  if (fd < 0 || read(fd, magic, 8) != 8 || memcmp(magic, "!<arch>\n", 8))
    die(1, "%s is not a Debian package", deb);
  for (;;) {
    if (read(fd, h, 60) != 60 || h[58] != '`')
      die(1, "%s: there are no files in it", deb);
    h[58] = 0;
    size = atoll(h + 48);
    if (!strncmp(h, "data.tar.", 9))
      break;
    if (lseek(fd, size + (size & 1), SEEK_CUR) < 0)
      die(1, "%s: %s", deb, strerror(errno));
  }
  if (!strncmp(h + 9, "zst", 3))
    strcpy(comp, "--zstd");
  else if (!strncmp(h + 9, "gz", 2))
    strcpy(comp, "--gzip");
  if (pipe2(p, O_CLOEXEC))
    die(1, "%s", strerror(errno));
  pid_t pid = fork();
  if (!pid) {
    dup2(p[0], 0);
    execl("/usr/bin/tar", "tar", "-x", "-p", "--no-same-owner", "--keep-directory-symlink", comp, "-C", root, (char *)NULL);
    _exit(126);
  }
  close(p[0]);
  /* exactly the member: zstd rejects the byte that may follow it */
  while (size > 0) {
    ssize_t n = splice(fd, NULL, p[1], NULL, size, 0);
    if (n <= 0)
      break;
    size -= n;
  }
  close(p[1]);
  if (pid < 0 || waitpid(pid, &status, 0) != pid || status || size)
    die(1, "%s could not be unpacked", deb);
  close(fd);
}

int main(int argc, char **argv)
{
  if (!geteuid())
    die(126, "not for the administrator: programs from other systems belong to a user");
  if (argc >= 3 && !strcmp(argv[1], "unpack")) {
    signal(SIGPIPE, SIG_IGN);
    snprintf(root, sizeof(root), "%s", argv[2]);
    for (int i = 3; i < argc; i++)
      unpack(argv[i]);
    return 0;
  }
  find_root();
  if (argc >= 3 && !strcmp(argv[1], "admin"))
    admin(argc - 2, argv + 2);
  if (argc >= 3 && !strcmp(argv[1], "run"))
    run(argv[2], argv[2], argc - 3, argv + 3);
  if (argc >= 4 && !strcmp(argv[1], "exec"))
    run(argv[2], argv[3], argc - 4, argv + 4);
  fputs("Usage: andesite-compat run PROGRAM [ARGUMENTS]\n       andesite-compat admin [--offline] COMMAND\n", stderr);
  return 2;
}
