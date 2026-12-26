# Small programs that each do one documented thing. What must be recorded about
# <name>.c is in <name>.expect; the language is described in tests/e2e/check.c.

set(probes
  append-file arguments change-directory check-path clean-environment connect connect-later
  connect-refused delete denied home-and-tmp list-directory listen-in-use load-library
  make-directory many-files odd-names open-both output path-arguments read-file read-input
  read-missing rename resolve send-datagrams start-child start-failing start-grandchild
  start-missing start-shell take-turns threads variables write-file)
if(WIN32)
  list(APPEND probes file-calls-windows start-calls-windows)
else()
  list(APPEND probes close-descriptors exec file-calls-unix fork killed start-calls-unix
    start-killed unix-socket)
endif()

set(PROBE_DIR ${CMAKE_CURRENT_BINARY_DIR}/bin$<1:>)

# Not runtell_options: observed programs are ordinary ones, never built with sanitizers.
add_library(probe_common STATIC probe_common.c)
if(MSVC)
  target_compile_options(probe_common PUBLIC /W4 /utf-8 $<$<BOOL:${RUNTELL_WERROR}>:/WX>)
  target_compile_definitions(probe_common PUBLIC _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(probe_common PUBLIC -Wall -Wextra -Wshadow -Wstrict-prototypes
    $<$<BOOL:${RUNTELL_WERROR}>:-Werror>)
  target_compile_definitions(probe_common PUBLIC _GNU_SOURCE)
endif()

find_package(Threads REQUIRED)

function(add_probe name source)
  add_executable(probe-${name} ${source})
  target_link_libraries(probe-${name} PRIVATE probe_common Threads::Threads ${CMAKE_DL_LIBS})
  set_target_properties(probe-${name} PROPERTIES
    OUTPUT_NAME ${name} RUNTIME_OUTPUT_DIRECTORY ${PROBE_DIR})
endfunction()

foreach(name IN LISTS probes ITEMS child)
  add_probe(${name} ${name}.c)
endforeach()

# The same name on every system, so that one expectation fits all.
add_library(extra-module MODULE extra-module.c)
set_target_properties(extra-module PROPERTIES PREFIX "" SUFFIX ".so"
  LIBRARY_OUTPUT_DIRECTORY ${PROBE_DIR})
add_dependencies(probe-load-library extra-module)

# Programs without shared libraries, as Go and Rust often make them.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  include(CheckCSourceCompiles)
  set(CMAKE_REQUIRED_LINK_OPTIONS -static)
  check_c_source_compiles("int main(void) { return 0; }" RUNTELL_CAN_LINK_STATIC)
  unset(CMAKE_REQUIRED_LINK_OPTIONS)
  if(RUNTELL_CAN_LINK_STATIC)
    add_probe(static static.c)
    target_link_options(probe-static PRIVATE -static)
    list(APPEND probes static)
  endif()
endif()

# The others do not load Winsock, as most programs do not.
foreach(name IN ITEMS connect connect-later connect-refused listen-in-use resolve send-datagrams)
  target_sources(probe-${name} PRIVATE net.c)
  target_link_libraries(probe-${name} PRIVATE $<$<BOOL:${WIN32}>:ws2_32>)
endforeach()

set(PROBES ${probes} PARENT_SCOPE)
