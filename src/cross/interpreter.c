/* An x86-64 PT_INTERP entry. No libc, dynamic relocations or environment
 * lookup here. The kernel gives us the application's original stack. */
#ifndef DISPATCH
#define DISPATCH "/usr/bin/andesite-cross"
#endif

typedef unsigned long word;

static inline long call(long nr, long a, long b, long c)
{
    long result;
    __asm__ volatile ("syscall" : "=a"(result) : "a"(nr), "D"(a), "S"(b), "d"(c)
                      : "rcx", "r11", "memory");
    return result;
}

__attribute__((noreturn)) static void fail(void)
{
    static const char msg[] = "Andesite cannot start this foreign executable\n";
    call(1, 2, (long)msg, sizeof(msg) - 1);
    call(60, 126, 0, 0);
    __builtin_unreachable();
}

__attribute__((used, visibility("hidden"), noreturn))
void dispatch(word *stack)
{
    word argc = *stack;
    char **argv = (char **)(stack + 1);
    char **env = argv + argc + 1;
    char **end = env;
    while (*end)
        ++end;
    for (word *aux = (word *)(end + 1); aux[0]; aux += 2)
        if (aux[0] == 23 && aux[1]) /* AT_SECURE */
            fail();
    if (!argc || argc > 65536 || call(102, 0, 0, 0) == 0 || call(107, 0, 0, 0) == 0)
        fail();

    char binary[4096];
    long n = call(89, (long)"/proc/self/exe", (long)binary, sizeof(binary));
    if (n <= 0 || n >= (long)sizeof(binary))
        fail();
    binary[n] = 0;
    /* Scalar stores avoid a vector of pointers requiring dynamic relocation. */
    char *volatile next[argc + 4];
    next[0] = DISPATCH;
    next[1] = "direct";
    next[2] = binary;
    for (word i = 0; i <= argc; i++)
        next[3 + i] = argv[i];
    call(59, (long)DISPATCH, (long)next, (long)env);
    fail();
}

__asm__(".global _start\n_start:\n mov %rsp,%rdi\n and $-16,%rsp\n call dispatch\n");
