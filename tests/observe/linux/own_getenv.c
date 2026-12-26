/* Some libraries have a getenv of their own, which knows more than the environment. */
#include <stdlib.h>
#include <string.h>

extern char **environ;

/*
 * Sanitizers are in front of this function, and theirs does not work before they have started.
 * Our library starts earlier.
 */
int dl_iterate_phdr(void *callback, void *context) {
    (void)callback, (void)context;
    abort();
}

static char *find(const char *name, const char *own) {
    size_t length = strlen(name);
    if (strcmp(name, "TEST_OWN") == 0) return (char *)own;
    for (char **e = environ; e && *e; e++) {
        if (strncmp(*e, name, length) == 0 && (*e)[length] == '=') return *e + length + 1;
    }
    return NULL;
}

char *getenv(const char *name) {
    return find(name, "own");
}

char *secure_getenv(const char *name) {
    return find(name, "secure");
}
