# System call numbers and registers are known for these processors.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND
   CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64|aarch64|arm64)$")
  add_library(runtell_observe STATIC
    calls.c
    command.c
    follow.c
    library.c
    net.c
    observer.c
    queue.c
    remote.c
    reports.c
    signals.c
    sockets.c
    stack.c
    tasks.c
    tracer.c)

  # Loaded into other programs, with whatever C library they have. So it needs none, and no
  # sanitizer, and it must not switch off what the others are protected with.
  include(CheckCCompilerFlag)
  add_library(runtell_library SHARED library/observe.c library/symbols.c)
  target_include_directories(runtell_library PRIVATE ${PROJECT_SOURCE_DIR}/include)
  target_compile_definitions(runtell_library PRIVATE _GNU_SOURCE)
  target_compile_options(runtell_library PRIVATE -Wall -Wextra -Wshadow -Wstrict-prototypes
    -O2 -ffreestanding -fvisibility=hidden -fno-stack-protector -fasynchronous-unwind-tables
    -ftls-model=initial-exec)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
    set(flags -fcf-protection=full)
  else()
    set(flags -mbranch-protection=standard -mno-outline-atomics)
  endif()
  foreach(flag ${flags})
    string(MAKE_C_IDENTIFIER RUNTELL_KNOWS${flag} known)
    check_c_compiler_flag(${flag} ${known})
    if(${known})
      target_compile_options(runtell_library PRIVATE ${flag})
    endif()
  endforeach()
  if(RUNTELL_WERROR)
    target_compile_options(runtell_library PRIVATE -Werror)
  endif()
  # initfirst: other libraries can already copy the environment when they start.
  target_link_options(runtell_library PRIVATE -nostdlib LINKER:-z,initfirst
    LINKER:-z,defs LINKER:-z,noexecstack LINKER:-z,relro LINKER:-z,now LINKER:--hash-style=both)
  set_target_properties(runtell_library PROPERTIES
    OUTPUT_NAME runtell-observe
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY ${RUNTELL_LIBRARY_DIR})
  add_dependencies(runtell_observe runtell_library)
  install(TARGETS runtell_library LIBRARY DESTINATION lib/runtell)
else()
  add_library(runtell_observe STATIC ../unsupported.c)
endif()
target_link_libraries(runtell_observe PUBLIC runtell_core)
