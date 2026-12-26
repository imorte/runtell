# Built twice, for 64-bit and 32-bit programs: as a part of Runtell and on its own.
cmake_minimum_required(VERSION 3.20)
project(runtell_library LANGUAGES C CXX)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(name runtell64)
else()
  set(name runtell32)
endif()

get_filename_component(root ${CMAKE_CURRENT_SOURCE_DIR}/../../../.. ABSOLUTE)

# The library brings its own C runtime: observed programs may have another one or none.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Programs that insist on Control Flow Guard accept only libraries that have it, too.
add_compile_options(/guard:cf)
add_link_options(/guard:cf)

add_library(detours STATIC
  ${root}/third_party/detours/creatwth.cpp
  ${root}/third_party/detours/detours.cpp
  ${root}/third_party/detours/disasm.cpp
  ${root}/third_party/detours/modules.cpp)
target_include_directories(detours SYSTEM INTERFACE ${root}/third_party/detours)
target_compile_definitions(detours PRIVATE WIN32_LEAN_AND_MEAN)

add_library(${name} SHARED
  addresses.c
  cygwin.c
  exports.def
  files.c
  import32.c
  inject.c
  lookups.c
  main.c
  modules.c
  network.c
  paths.c
  processes.c
  seen.c
  services.c
  variables.c
  ../shared/child.c
  ../shared/environment.c
  ../shared/log.c
  ../shared/nt.c
  ../shared/text.c
  ${root}/src/observe/common/segment_write.c)
target_include_directories(${name} PRIVATE
  ../shared ${root}/src/observe/common ${root}/include)
# C4152: Detours takes functions as void pointers.
target_compile_options(${name} PRIVATE
  /W4 /wd4152 /wd4200 /utf-8 $<$<BOOL:${RUNTELL_WERROR}>:/WX>)
target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(${name} PRIVATE detours)
# It is loaded into every process, so keep it small.
target_link_options(${name} PRIVATE /INCREMENTAL:NO /OPT:REF /OPT:ICF)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  # Programs that insist on shadow stacks accept only libraries with this mark.
  target_link_options(${name} PRIVATE /CETCOMPAT)
endif()
# $<1:> keeps Visual Studio from adding a directory per configuration.
set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${RUNTELL_LIBRARY_DIR}$<1:>)
