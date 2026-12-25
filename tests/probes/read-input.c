/* Copies stdin to stdout. */
#include "probe.h"

#include <stdio.h>

int main(void) {
    int c, count = 0;
    while ((c = getchar()) != EOF) {
        putchar(c);
        count++;
    }
    if (count == 0) broken("stdin is empty");
    return 0;
}
