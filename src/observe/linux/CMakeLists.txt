# System call numbers and registers are known for these processors.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND
   CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64|aarch64|arm64)$")
  add_library(runtell_observe STATIC
    calls.c
    command.c
    follow.c
    observer.c
    queue.c
    remote.c
    signals.c
    tasks.c
    tracer.c)
else()
  add_library(runtell_observe STATIC ../unsupported.c)
endif()
target_link_libraries(runtell_observe PUBLIC runtell_core)
