/* The program that a glibc binary asks the kernel for: /lib64/ld-linux-x86-64.so.2.
 *
 * Andesite uses musl, so it has no such loader, and the kernel answers "required file
 * not found". This stub takes its place. The kernel has already mapped the program when
 * the stub gets control; the stub throws that away and starts the same file again through
 * andesite-compat, which runs it inside the compatibility layer, where the real loader is.
 *
 * Nothing runs, and nothing is registered with the kernel, until somebody starts such a
 * program. No C library: musl's start code would read the program headers of the foreign
 * program as if they were its own. */
#include <elf.h>
#include <linux/limits.h>
#include <sys/syscall.h>

#ifndef RUNNER
#define RUNNER "/usr/bin/andesite-compat"
#endif

static long sys(long n, long a, long b, long c)
{
  long r;
  __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
  return r;
}

static _Noreturn void die(const char *text, int code)
{
  long n = 0;
  while (text[n])
    n++;
  sys(SYS_write, 2, (long)text, n);
  for (;;)
    sys(SYS_exit_group, code, 0, 0);
}

__attribute__((used, visibility("hidden"))) _Noreturn void stub_main(long *stack)
{
  static char exe[PATH_MAX];
  long argc = stack[0];
  char **argv = (char **)(stack + 1), **envp = argv + argc + 1, **p = envp;
  while (*p)
    p++;
  for (Elf64_auxv_t *a = (Elf64_auxv_t *)(p + 1); a->a_type != AT_NULL; a++)
    if (a->a_type == AT_SECURE && a->a_un.a_val)
      die("andesite-compat: a program from another system cannot run with raised rights\n", 126);
  long n = sys(SYS_readlink, (long)"/proc/self/exe", (long)exe, sizeof(exe) - 1);
  if (n <= 0)
    die("andesite-compat: /proc is not mounted\n", 126);
  exe[n] = 0;
  /* RUNNER exec ARGV0 FILE ARGUMENTS..., on the stack: there is no allocator here */
  char *args[argc + 5];
  long k = 0;
  args[k++] = (char *)RUNNER;
  args[k++] = (char *)"exec";
  args[k++] = argc ? argv[0] : exe;
  args[k++] = exe;
  for (long i = 1; i < argc; i++)
    args[k++] = argv[i];
  args[k] = 0;
  sys(SYS_execve, (long)RUNNER, (long)args, (long)envp);
  die("This program was made for another Linux system. Install the package compat to run it.\n", 127);
}

__asm__(".globl _start\n.hidden _start\n_start:\n\txor %ebp,%ebp\n\tmov %rsp,%rdi\n\tand $-16,%rsp\n\tcall stub_main\n");
