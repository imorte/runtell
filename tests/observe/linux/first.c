/*
 * A library that wants to start before all others, as the one for threads does in older
 * versions of glibc. Only one can have that, so ours does not.
 */
void first(void) {
}
