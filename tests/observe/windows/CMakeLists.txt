if(NOT TARGET runtell64 AND NOT TARGET runtell32)
  return() # nothing can be observed on this architecture yet
endif()

# `observe` takes its arguments in UTF-8, like the runtell program.
target_sources(observe PRIVATE ${PROJECT_SOURCE_DIR}/src/cli/runtell.manifest)

set(tests
  addresses arguments changes control crash damaged deleted directory disk existed files killed
  leave libraries lookup names network orphans processes programs real relative scripts secret
  services shell signed split threads typed unfinished variables waiting watching)

# The program that is observed, for this architecture and for the other one.
set(PROBE_DIR ${CMAKE_CURRENT_BINARY_DIR}/bin)
add_subdirectory(probe)
if(CMAKE_GENERATOR MATCHES "Visual Studio")
  if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(other_platform Win32)
  else()
    set(other_platform x64)
  endif()
  include(ExternalProject)
  ExternalProject_Add(probe_other
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/probe
    BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/probe-other
    CMAKE_GENERATOR ${CMAKE_GENERATOR}
    CMAKE_GENERATOR_PLATFORM ${other_platform}
    CMAKE_ARGS
      -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
      -DPROBE_DIR=${PROBE_DIR}
      -DRUNTELL_WERROR=${RUNTELL_WERROR}
    BUILD_ALWAYS ON
    INSTALL_COMMAND "")
  list(APPEND tests library network32 policies restricted wow64)
endif()

add_executable(test_windows
  run.c
  test_network.c
  test_variables.c
  test_windows.c
  ${PROJECT_SOURCE_DIR}/src/observe/windows/library/addresses.c
  ${PROJECT_SOURCE_DIR}/src/observe/windows/shared/text.c)
target_include_directories(test_windows PRIVATE
  ${PROJECT_SOURCE_DIR}/src/observe/windows/library
  ${PROJECT_SOURCE_DIR}/src/observe/windows/shared)
target_link_libraries(test_windows PRIVATE runtell_core advapi32 ntdll shell32 ws2_32)
add_dependencies(test_windows observe runtell)
foreach(target IN ITEMS probe32 probe64 probe_other)
  if(TARGET ${target})
    add_dependencies(test_windows ${target})
  endif()
endforeach()

foreach(name IN LISTS tests)
  add_test(NAME windows-${name} COMMAND test_windows ${name}
    $<TARGET_FILE:observe> ${RUNTELL_LIBRARY_DIR} ${PROBE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/scratch)
  set_tests_properties(windows-${name} PROPERTIES TIMEOUT 240)
endforeach()
# They measure time, or keep all processors busy with new processes.
set_tests_properties(windows-orphans windows-real windows-waiting PROPERTIES RUN_SERIAL TRUE)
# It stops a service that other tests need.
set_tests_properties(windows-services PROPERTIES RUN_SERIAL TRUE)
