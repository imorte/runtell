cmake_minimum_required(VERSION 3.20)
project(runtell VERSION 0.0.1 LANGUAGES C)

option(RUNTELL_WERROR "Treat compiler warnings as errors" OFF)
option(RUNTELL_SANITIZE "Build with address and undefined behaviour sanitizers" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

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
    target_compile_definitions(runtell_options INTERFACE RT_ARENA_EXACT)
  endif()
endif()

add_library(runtell_core STATIC
  src/core/arena.c
  src/core/error.c
  src/core/json.c
  src/core/names.c
  src/core/record.c)
target_link_libraries(runtell_core PUBLIC runtell_options)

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

add_executable(runtell src/cli/main.c)
target_link_libraries(runtell PRIVATE runtell_core runtell_observe)
target_compile_definitions(runtell PRIVATE RUNTELL_VERSION="${PROJECT_VERSION}")
set_target_properties(runtell PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${RUNTELL_BIN_DIR})
if(MSVC)
  target_sources(runtell PRIVATE src/cli/runtell.manifest)
endif()

install(TARGETS runtell)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
