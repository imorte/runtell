add_library(runtell_observe STATIC
  command.c
  observer.c
  shared/child.c
  shared/environment.c
  shared/log.c
  shared/nt.c
  shared/text.c)
target_include_directories(runtell_observe PRIVATE shared)
target_link_libraries(runtell_observe PUBLIC runtell_options PRIVATE runtell_segment)

# The library that is loaded into observed programs is built for this architecture
# here and for the other one by a second CMake inside this build. There is none for
# ARM64 yet; Runtell then says that it could not observe the program.
if(CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
  set(bits 64)
  set(other_bits 32)
  set(other_platform Win32)
elseif(CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "X86")
  set(bits 32)
  set(other_bits 64)
  set(other_platform x64)
else()
  message(WARNING "No library for observing programs on ${CMAKE_C_COMPILER_ARCHITECTURE_ID}")
  return()
endif()

add_subdirectory(library)
add_dependencies(runtell_observe runtell${bits})
set(libraries runtell${bits}.dll)

if(CMAKE_GENERATOR MATCHES "Visual Studio")
  include(ExternalProject)
  ExternalProject_Add(runtell${other_bits}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/library
    BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/library${other_bits}
    CMAKE_GENERATOR ${CMAKE_GENERATOR}
    CMAKE_GENERATOR_PLATFORM ${other_platform}
    CMAKE_ARGS
      -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
      -DRUNTELL_LIBRARY_DIR=${PROJECT_BINARY_DIR}/lib/runtell
      -DRUNTELL_WERROR=${RUNTELL_WERROR}
    BUILD_ALWAYS ON
    INSTALL_COMMAND "")
  add_dependencies(runtell_observe runtell${other_bits})
  list(APPEND libraries runtell${other_bits}.dll)
else()
  message(WARNING "${other_bits}-bit programs will not be observed: "
    "building the library for them needs a Visual Studio generator")
endif()

list(TRANSFORM libraries PREPEND ${PROJECT_BINARY_DIR}/lib/runtell/)
install(FILES ${libraries} DESTINATION lib/runtell)
install(FILES ${PROJECT_SOURCE_DIR}/third_party/detours/LICENSE
  DESTINATION share/doc/runtell RENAME LICENSE.detours)
