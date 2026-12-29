/*
 * The half of the library for Intel processors, which observes nothing. The one who starts a
 * universal program decides which half of it runs, and dyld ends a program that is told to load a
 * library without code for its architecture.
 */
extern const char rt_empty[];
const char rt_empty[] = "Programs for Intel processors are not observed.";
