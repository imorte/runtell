__declspec(dllimport) int gone(void);
__declspec(dllexport) int needs(void) { return gone(); }
