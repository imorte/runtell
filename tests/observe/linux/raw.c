/*
 * Makes system calls without any library, like Go programs do. Built for the
 * processor's own mode and, on x86_64, also as a 32-bit program.
 */
#ifdef __i386__ /* the header is often not installed for this mode */
#define __NR_open 5
#define __NR_unlink 10
#define __NR_chdir 12
#define __NR_exit_group 252
#define __NR_openat 295
#else
#include <asm/unistd.h>
#endif

#if defined(__x86_64__)
static long call(long n, long a, long b, long c, long d) {
    long result;
    register long r10 __asm__("r10") = d;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10)
                     : "rcx", "r11", "memory");
    return result;
}
/* The kernel passes the arguments on the stack. */
__asm__(".globl _start\n_start:\n mov %rsp, %rdi\n and $-16, %rsp\n call play\n");
#elif defined(__i386__)
static long call(long n, long a, long b, long c, long d) {
    long result;
    __asm__ volatile("int $0x80"
                     : "=a"(result)
                     : "a"(n), "b"(a), "c"(b), "d"(c), "S"(d)
                     : "memory");
    return result;
}
__asm__(".globl _start\n_start:\n mov %esp, %eax\n and $-16, %esp\n sub $12, %esp\n"
        " push %eax\n call play\n");
#elif defined(__aarch64__)
static long call(long n, long a, long b, long c, long d) {
    register long x8 __asm__("x8") = n;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory");
    return x0;
}
__asm__(".globl _start\n_start:\n mov x0, sp\n bl play\n");
#endif

#define AT_FDCWD (-100)
#define O_WRONLY_CREAT 0101

__attribute__((used, noreturn)) void play(long *stack) {
    char **argv = (char **)(stack + 1);
    long ok = call(__NR_chdir, (long)argv[1], 0, 0, 0) == 0;
#ifdef __NR_open
    ok &= call(__NR_open, (long)"old", O_WRONLY_CREAT, 0644, 0) >= 0;
    ok &= call(__NR_unlink, (long)"old", 0, 0, 0) == 0;
#endif
    ok &= call(__NR_openat, AT_FDCWD, (long)"raw", O_WRONLY_CREAT, 0644) >= 0;
#ifdef __x86_64__
    /* The 32-bit way from a 64-bit program. The address must fit into 32 bits. */
    long result;
    __asm__ volatile("int $0x80"
                     : "=a"(result)
                     : "a"(5L), "b"((long)"i386"), "c"((long)O_WRONLY_CREAT), "d"(0644L)
                     : "memory", "r8", "r9", "r10", "r11");
    ok &= result >= 0 || result == -38; /* the system may not support it */
#endif
    for (;;) call(__NR_exit_group, ok ? 0 : 1, 0, 0, 0);
}
