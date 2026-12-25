add_library(runtell_observe STATIC
  observe.c
  plan.c
  program.c
  shell.c
  support.c
  timeline.c
  unreported.c
  watch.c)
target_link_libraries(runtell_observe PUBLIC runtell_segment)
target_include_directories(runtell_observe PRIVATE .)

# The library must fit every program it is loaded into: dyld ends a program that is
# told to load a library without code for its architecture. arm64e is for programs
# built with pointer authentication.
include(CheckCSourceCompiles)
set(architectures arm64)
foreach(architecture x86_64 arm64e)
  set(CMAKE_REQUIRED_FLAGS "-arch ${architecture} -mmacosx-version-min=11.0")
  check_c_source_compiles("int main(void) { return 0; }" RUNTELL_BUILDS_${architecture})
  if(RUNTELL_BUILDS_${architecture})
    list(APPEND architectures ${architecture})
  endif()
endforeach()
unset(CMAKE_REQUIRED_FLAGS)

# Not linked with runtell_options: sanitizers do not work in a library that is loaded
# into programs built without them. Both files run on every macOS we support, not
# only on the version they are built on.
add_library(runtell_injected INTERFACE)
target_include_directories(runtell_injected INTERFACE
  . ../common ${PROJECT_SOURCE_DIR}/include)
target_compile_options(runtell_injected INTERFACE
  -Wall -Wextra -Wshadow -Wstrict-prototypes -mmacosx-version-min=11.0 -fvisibility=hidden)
target_link_options(runtell_injected INTERFACE -mmacosx-version-min=11.0)
if(RUNTELL_WERROR)
  target_compile_options(runtell_injected INTERFACE -Werror)
endif()

add_library(runtell_library SHARED
  library/files.c
  library/library.c
  library/processes.c
  plan.c
  program.c
  shell.c
  support.c
  ../common/segment_write.c)
target_link_libraries(runtell_library PRIVATE runtell_injected)
# Private functions that this SDK may not know, and that an older macOS may not have.
foreach(name creat$NOCANCEL openat_dprotected_np guarded_open_np guarded_open_dprotected_np
    openat_authenticated_np openbyid_np rename_ext)
  target_link_options(runtell_library PRIVATE "LINKER:-U,_${name}")
endforeach()
set_target_properties(runtell_library PROPERTIES
  OUTPUT_NAME runtell-observe
  PREFIX ""
  SUFFIX .dylib
  OSX_ARCHITECTURES "${architectures}"
  LIBRARY_OUTPUT_DIRECTORY ${RUNTELL_LIBRARY_DIR})

add_executable(runtell_start library/start.c support.c)
target_link_libraries(runtell_start PRIVATE runtell_injected)
list(REMOVE_ITEM architectures arm64e)
set_target_properties(runtell_start PROPERTIES
  OUTPUT_NAME runtell-start
  OSX_ARCHITECTURES "${architectures}"
  RUNTIME_OUTPUT_DIRECTORY ${RUNTELL_LIBRARY_DIR})

# What program.c needs to know about the library.
foreach(target runtell_observe runtell_library)
  if(RUNTELL_BUILDS_x86_64)
    target_compile_definitions(${target} PRIVATE RT_LIBRARY_X86_64)
  endif()
  if(RUNTELL_BUILDS_arm64e)
    target_compile_definitions(${target} PRIVATE RT_LIBRARY_ARM64E)
  endif()
endforeach()
add_dependencies(runtell_observe runtell_library runtell_start)

install(TARGETS runtell_library runtell_start
  LIBRARY DESTINATION lib/runtell
  RUNTIME DESTINATION lib/runtell)
