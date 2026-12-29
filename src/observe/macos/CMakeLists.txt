add_library(runtell_observe STATIC
  copy.c
  copy_make.c
  observe.c
  plan.c
  program.c
  requests.c
  signals.c
  support.c
  timeline.c)
target_link_libraries(runtell_observe PUBLIC runtell_segment)
target_include_directories(runtell_observe PRIVATE .)

# Static libraries that need each other are named twice. The linker of Xcode 15 and
# later warns about that, although it is harmless.
include(CheckLinkerFlag)
check_linker_flag(C LINKER:-no_warn_duplicate_libraries RUNTELL_CAN_REPEAT_LIBRARIES)
if(RUNTELL_CAN_REPEAT_LIBRARIES)
  target_link_options(runtell_observe INTERFACE LINKER:-no_warn_duplicate_libraries)
endif()

# The library must fit every program it is loaded into: dyld ends a program that is
# told to load a library without code for its architecture. arm64e is for programs
# built with pointer authentication. For x86_64 there is only an empty library.
include(CheckCSourceCompiles)
foreach(architecture x86_64 arm64e)
  set(CMAKE_REQUIRED_FLAGS "-arch ${architecture} -mmacosx-version-min=11.0")
  check_c_source_compiles("int main(void) { return 0; }" RUNTELL_BUILDS_${architecture})
endforeach()
unset(CMAKE_REQUIRED_FLAGS)
set(architectures arm64)
if(RUNTELL_BUILDS_arm64e)
  list(APPEND architectures arm64e)
endif()

add_library(runtell_library SHARED
  library/address.c
  library/environment.c
  library/files.c
  library/library.c
  library/lookups.c
  library/network.c
  library/processes.c
  library/syscalls.c
  copy.c
  plan.c
  program.c
  support.c
  ../common/segment_write.c
  ../../core/signal_names.c)
target_include_directories(runtell_library PRIVATE . ../common ${PROJECT_SOURCE_DIR}/include)
# Not linked with runtell_options: sanitizers do not work in a library that is loaded
# into programs built without them. It runs on every macOS we support, not only on the
# version it is built on.
target_compile_options(runtell_library PRIVATE
  -Wall -Wextra -Wshadow -Wstrict-prototypes -mmacosx-version-min=11.0 -fvisibility=hidden)
# It uses the stacks of other people's threads. Without optimization frames are bigger.
target_compile_options(runtell_library PRIVATE
  $<$<NOT:$<CONFIG:Debug>>:-Wframe-larger-than=600>)
target_link_options(runtell_library PRIVATE -mmacosx-version-min=11.0)
if(RUNTELL_WERROR)
  target_compile_options(runtell_library PRIVATE -Werror)
endif()
# Private functions that this SDK may not know, and that an older macOS may not have.
foreach(name creat$NOCANCEL openat_dprotected_np guarded_open_np guarded_open_dprotected_np
    openat_authenticated_np openbyid_np rename_ext __fchmod_extended
    dlopen_from guarded_close_np sendmsg_x getaddrinfo_async_start DNSServiceGetAddrInfo
    DNSServiceGetAddrInfoEx dnssd_getaddrinfo_activate os_channel_create_extended)
  target_link_options(runtell_library PRIVATE "LINKER:-U,_${name}")
endforeach()
set_target_properties(runtell_library PROPERTIES
  OUTPUT_NAME runtell-observe
  PREFIX ""
  SUFFIX .dylib
  OSX_ARCHITECTURES "${architectures}"
  LIBRARY_OUTPUT_DIRECTORY ${RUNTELL_LIBRARY_DIR})
if(RUNTELL_BUILDS_x86_64)
  add_library(runtell_empty SHARED library/empty.c)
  target_compile_options(runtell_empty PRIVATE -mmacosx-version-min=11.0)
  target_link_options(runtell_empty PRIVATE -mmacosx-version-min=11.0)
  set_target_properties(runtell_empty PROPERTIES OSX_ARCHITECTURES x86_64)
  add_dependencies(runtell_library runtell_empty)
  add_custom_command(TARGET runtell_library POST_BUILD VERBATIM
    COMMAND lipo -create $<TARGET_FILE:runtell_library> $<TARGET_FILE:runtell_empty>
      -output $<TARGET_FILE:runtell_library>)
endif()

# What program.c needs to know about the library.
if(RUNTELL_BUILDS_arm64e)
  target_compile_definitions(runtell_observe PRIVATE RT_LIBRARY_ARM64E)
  target_compile_definitions(runtell_library PRIVATE RT_LIBRARY_ARM64E)
endif()
add_dependencies(runtell_observe runtell_library)

install(TARGETS runtell_library LIBRARY DESTINATION lib/runtell)
