/* Stands in on systems that have no observer yet. */
#include "runtell/observer.h"

#include <stddef.h>

const rt_observer *rt_observer_native(void) {
    return NULL;
}
