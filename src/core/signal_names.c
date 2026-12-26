/* The numbers differ between systems, so this is only for signals of the one it runs on. */
#include "runtell/event.h"

#include <signal.h>

#define NAME(signal)                                                                               \
    case signal:                                                                                   \
        return #signal

const char *rt_signal_name(int signal) {
    switch (signal) {
    case 0:
        return NULL;
        NAME(SIGABRT);
        NAME(SIGFPE);
        NAME(SIGILL);
        NAME(SIGINT);
        NAME(SIGSEGV);
        NAME(SIGTERM);
#ifndef _WIN32
        NAME(SIGALRM);
        NAME(SIGBUS);
        NAME(SIGCHLD);
        NAME(SIGCONT);
        NAME(SIGHUP);
        NAME(SIGIO);
        NAME(SIGKILL);
        NAME(SIGPIPE);
        NAME(SIGPROF);
        NAME(SIGQUIT);
        NAME(SIGSTOP);
        NAME(SIGSYS);
        NAME(SIGTRAP);
        NAME(SIGTSTP);
        NAME(SIGTTIN);
        NAME(SIGTTOU);
        NAME(SIGURG);
        NAME(SIGUSR1);
        NAME(SIGUSR2);
        NAME(SIGVTALRM);
        NAME(SIGWINCH);
        NAME(SIGXCPU);
        NAME(SIGXFSZ);
#endif
#ifdef SIGEMT
        NAME(SIGEMT);
#endif
#ifdef SIGINFO
        NAME(SIGINFO);
#endif
#ifdef SIGPWR
        NAME(SIGPWR);
#endif
#ifdef SIGSTKFLT
        NAME(SIGSTKFLT);
#endif
    default:
        return "SIGRT"; /* those without a name of their own, for real-time programs */
    }
}
