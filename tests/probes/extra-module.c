/* A library for load-library to load. */
#ifdef _WIN32
__declspec(dllexport)
#endif
int extra_module(void);

int extra_module(void) {
    return 42;
}
