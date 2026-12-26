# Detours

Microsoft Detours 4.0.1, from <https://github.com/microsoft/Detours>, commit
`8ec477064c39a260fb6d9916c3e602168e63c0a4` (2026-12-08). The files are unchanged except for
one check in `DetourFindPayload` (`modules.cpp`), marked with "Runtell": if a program was ended
while it wrote a payload into a new process, the search for it there never ended.

Only what the Windows observer needs is here: `src/detours.cpp`, `modules.cpp`,
`disasm.cpp`, `creatwth.cpp`, `uimports.cpp` (included by `creatwth.cpp`) and
`detours.h`. MIT license, see `LICENSE`.
