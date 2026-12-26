/* Loaded by actor.c. */
#include <dlfcn.h>
#include <stddef.h>

int plugin(void);

int plugin(void) {
    return 1;
}

/* Only found if the system knows that this library is asking, not somebody else. */
int plugin_find_itself(void) {
    return dlopen("@loader_path/plugin.so", RTLD_NOW | RTLD_NOLOAD) != NULL;
}
