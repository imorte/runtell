cmake_minimum_required(VERSION 3.20)

# Otherwise the result only runs on the version of macOS it is built on. The builder can
# choose another one; other systems ignore this. It has to be known before project(). FORCE,
# because a build directory from before this was here remembers an empty value.
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET AND NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET})
  set(CMAKE_OSX_DEPLOYMENT_TARGET 11.0 CACHE STRING "Oldest macOS that can run the result" FORCE)
endif()
project(runtell VERSION 1.0.0 LANGUAGES C)

if(DEFINED RUNTELL_RELEASE_TAG)
  include(cmake/release.cmake)
  check_release("${RUNTELL_RELEASE_TAG}" "${PROJECT_VERSION}" "${PROJECT_SOURCE_DIR}/CHANGELOG.md")
endif()

if(APPLE AND NOT "${CMAKE_OSX_ARCHITECTURES}" STREQUAL "arm64" AND
   NOT ("${CMAKE_OSX_ARCHITECTURES}" STREQUAL "" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64"))
  message(FATAL_ERROR "On macOS Runtell is only for Apple Silicon")
endif()

option(RUNTELL_WERROR "Treat compiler warnings as errors" OFF)
option(RUNTELL_SANITIZE "Build with address and undefined behaviour sanitizers" OFF)
option(RUNTELL_STATIC "Linux: a program that needs no C library of the system" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
# A new Windows does not have the library of Visual Studio that a program needs otherwise.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(runtell_options INTERFACE)
target_include_directories(runtell_options INTERFACE include)
if(MSVC)
  # C4200: flexible array members are standard C11.
  target_compile_options(runtell_options INTERFACE /W4 /wd4200 /utf-8)
  target_compile_definitions(runtell_options INTERFACE _CRT_SECURE_NO_WARNINGS)
  if(RUNTELL_WERROR)
    target_compile_options(runtell_options INTERFACE /WX)
  endif()
else()
  target_compile_options(runtell_options INTERFACE -Wall -Wextra -Wshadow -Wstrict-prototypes)
  # Without this -std=c11 hides everything in the system headers beyond ISO C.
  target_compile_definitions(runtell_options INTERFACE _GNU_SOURCE)
  if(RUNTELL_WERROR)
    target_compile_options(runtell_options INTERFACE -Werror)
  endif()
  if(RUNTELL_SANITIZE)
    target_compile_options(runtell_options INTERFACE
      -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(runtell_options INTERFACE -fsanitize=address,undefined)
    target_compile_definitions(runtell_options INTERFACE RT_ARENA_EXACT RT_SMALL_PIECES)
  endif()
endif()

if(RUNTELL_STATIC)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR RUNTELL_SANITIZE)
    message(FATAL_ERROR "RUNTELL_STATIC is for Linux, and not for a build with sanitizers.")
  endif()
  target_link_options(runtell_options INTERFACE -static)
  # musl-gcc of Debian and Ubuntu does not know where the headers of the kernel are. They are next
  # to those of another C library, which therefore must come last.
  include(CheckIncludeFile)
  check_include_file(linux/audit.h RUNTELL_FINDS_KERNEL_HEADERS)
  if(NOT RUNTELL_FINDS_KERNEL_HEADERS)
    add_compile_options("SHELL:-idirafter /usr/include"
      "SHELL:-idirafter /usr/include/${CMAKE_SYSTEM_PROCESSOR}-linux-gnu")
  endif()
endif()

# Other people's code, so without our warnings.
add_library(runtell_miniz STATIC
  third_party/miniz/miniz.c
  third_party/miniz/miniz_tdef.c
  third_party/miniz/miniz_tinfl.c)
target_include_directories(runtell_miniz SYSTEM PUBLIC third_party/miniz)
target_compile_definitions(runtell_miniz PUBLIC MINIZ_NO_ARCHIVE_APIS MINIZ_NO_ZLIB_APIS
  MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_USE_UNALIGNED_LOADS_AND_STORES=0)
if(RUNTELL_SANITIZE AND NOT MSVC)
  target_compile_options(runtell_miniz PRIVATE
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
endif()

add_library(runtell_core STATIC
  src/core/activity.c
  src/core/arena.c
  src/core/classify.c
  src/core/clean.c
  src/core/contents.c
  src/core/display.c
  src/core/error.c
  src/core/gzip.c
  src/core/json.c
  src/core/map.c
  src/core/names.c
  src/core/network.c
  src/core/paths.c
  src/core/programs.c
  src/core/record.c
  src/core/secret_names.c
  src/core/secret_tokens.c
  src/core/secret_tools.c
  src/core/secrets.c
  src/core/sha256.c
  src/core/shell.c
  src/core/signal_names.c
  src/core/summary.c
  src/core/text.c
  src/core/tree.c
  src/core/utf8.c
  src/core/variables.c
  src/diff/compare.c
  src/diff/files.c
  src/diff/made.c
  src/diff/names.c
  src/diff/processes.c
  src/diff/rows.c
  src/report/report.c
  src/report/trace.c
  ${PROJECT_BINARY_DIR}/report_page.c)
target_link_libraries(runtell_core PUBLIC runtell_options PRIVATE runtell_miniz)
target_include_directories(runtell_core PRIVATE src/core src/diff src/report)

# The page of a report is a part of the program.
set(page ${PROJECT_SOURCE_DIR}/src/report/report)
add_custom_command(OUTPUT ${PROJECT_BINARY_DIR}/report_page.c
  COMMAND ${CMAKE_COMMAND} -DOUTPUT=${PROJECT_BINARY_DIR}/report_page.c
    -DNAMES=html,css,js -DFILES=${page}.html,${page}.css,${page}.js
    -P ${PROJECT_SOURCE_DIR}/cmake/embed.cmake
  DEPENDS ${page}.html ${page}.css ${page}.js cmake/embed.cmake
  VERBATIM)

# The program looks for the libraries it loads into other programs in
# ../lib/runtell, both here and once installed. $<1:> keeps Visual Studio from
# adding a directory per configuration.
set(RUNTELL_BIN_DIR ${PROJECT_BINARY_DIR}/bin$<1:>)
set(RUNTELL_LIBRARY_DIR ${PROJECT_BINARY_DIR}/lib/runtell$<1:>)

# segment_write.c is also compiled into the libraries loaded into other programs.
add_library(runtell_segment STATIC
  src/observe/common/segment_read.c
  src/observe/common/segment_write.c)
target_include_directories(runtell_segment PUBLIC src/observe/common)
target_link_libraries(runtell_segment PUBLIC runtell_core)

# Each system has its own directory, which defines the runtell_observe library.
if(APPLE)
  set(observer src/observe/macos)
elseif(WIN32)
  set(observer src/observe/windows)
else()
  set(observer src/observe/linux)
endif()
if(EXISTS ${PROJECT_SOURCE_DIR}/${observer}/CMakeLists.txt)
  add_subdirectory(${observer})
else()
  add_library(runtell_observe STATIC src/observe/unsupported.c)
  target_link_libraries(runtell_observe PUBLIC runtell_options)
endif()

# Everything of the program except the observer, so that tests can bring their own.
add_library(runtell_cli STATIC src/cli/run.c
  $<IF:$<BOOL:${WIN32}>,src/cli/platform_windows.c,src/cli/platform_unix.c>)
target_include_directories(runtell_cli PUBLIC src/cli src/core src/diff src/report)
target_link_libraries(runtell_cli PUBLIC runtell_core)
target_compile_definitions(runtell_cli PUBLIC RUNTELL_VERSION="${PROJECT_VERSION}")
if(WIN32)
  target_link_libraries(runtell_cli PUBLIC advapi32)
endif()

add_executable(runtell src/cli/main.c)
target_link_libraries(runtell PRIVATE runtell_cli runtell_observe)
set_target_properties(runtell PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${RUNTELL_BIN_DIR})
if(MSVC)
  target_sources(runtell PRIVATE src/cli/runtell.manifest)
endif()

# .github/pack.py knows this list, too.
install(TARGETS runtell)
install(FILES docs/runtell.1 DESTINATION share/man/man1)
install(FILES LICENSE DESTINATION share/doc/runtell)
install(FILES third_party/miniz/LICENSE DESTINATION share/doc/runtell RENAME LICENSE.miniz)
if(RUNTELL_STATIC)
  # A static program contains musl. This is where Debian and Ubuntu keep its license.
  find_file(RUNTELL_MUSL_LICENSE copyright PATHS /usr/share/doc/musl NO_DEFAULT_PATH)
  mark_as_advanced(RUNTELL_MUSL_LICENSE)
  if(RUNTELL_MUSL_LICENSE)
    install(FILES ${RUNTELL_MUSL_LICENSE} DESTINATION share/doc/runtell RENAME LICENSE.musl)
  endif()
  include(cmake/linux-packages.cmake)
endif()

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
