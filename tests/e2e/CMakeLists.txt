# Every probe runs three times: alone, to test the probe itself; under the observer,
# to test the raw events; and under runtell. ctest -R rename runs all three.

add_executable(check check.c)
target_link_libraries(check PRIVATE runtell_core)
target_include_directories(check PRIVATE ${PROJECT_SOURCE_DIR}/src/core)

if(EXISTS ${PROJECT_SOURCE_DIR}/src/observe/${system}/CMakeLists.txt)
  set(observer_built ON)
else()
  set(observer_built OFF)
endif()

# Records hold real paths, so the tests must know them too.
file(REAL_PATH ${PROJECT_BINARY_DIR} build_dir)
set(run_dir ${build_dir}/tests/e2e/run)
set(probe_dir ${build_dir}/tests/probes/bin)
set(library_dir ${build_dir}/lib/runtell)

function(add_e2e_test name level)
  cmake_parse_arguments(PARSE_ARGV 2 arg "" "EXPECT;FILES;TIMEOUT" "COMMAND;ALONE;LABELS;FIXTURES")
  if(level STREQUAL "observe")
    set(tool $<TARGET_FILE:observe>)
  else()
    set(tool $<TARGET_FILE:runtell>)
  endif()
  add_test(NAME ${level}.${name} COMMAND ${CMAKE_COMMAND}
    -DLEVEL=${level}
    "-DCOMMAND=${arg_COMMAND}"
    "-DALONE=${arg_ALONE}"
    -DEXPECT=${arg_EXPECT}
    -DFILES=${arg_FILES}
    -DROOT=${run_dir}/${level}.${name}
    -DTOOL=${tool}
    -DCHECK=$<TARGET_FILE:check>
    -DPROBE_DIR=${probe_dir}
    -DLIBRARY_DIR=${library_dir}
    -DSYSTEM=${system}
    -DOBSERVER_BUILT=${observer_built}
    -P ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/run.cmake)
  set_tests_properties(${level}.${name} PROPERTIES
    SKIP_REGULAR_EXPRESSION RUNTELL-TEST-SKIPPED
    TIMEOUT ${arg_TIMEOUT}
    LABELS "${arg_LABELS}"
    FIXTURES_REQUIRED "${arg_FIXTURES}")
endfunction()

set(arguments_of_fork one "two words")

foreach(probe IN LISTS PROBES)
  foreach(level alone observe runtell)
    add_e2e_test(${probe} ${level} TIMEOUT 60 LABELS probe
      COMMAND ${probe_dir}/${probe}${CMAKE_EXECUTABLE_SUFFIX} ${arguments_of_${probe}}
      EXPECT ${PROJECT_SOURCE_DIR}/tests/probes/${probe}.expect)
  endforeach()
endforeach()

add_test(NAME checker COMMAND ${CMAKE_COMMAND}
  -DCHECK=$<TARGET_FILE:check>
  -DFIXTURES=${PROJECT_SOURCE_DIR}/tests/fixtures
  -DROOT=${run_dir}/checker
  -P ${CMAKE_CURRENT_SOURCE_DIR}/checker/test.cmake)

add_test(NAME runtell.contract COMMAND ${CMAKE_COMMAND}
  -DTOOL=$<TARGET_FILE:runtell>
  -DPROBE_DIR=${probe_dir}
  -DSUFFIX=${CMAKE_EXECUTABLE_SUFFIX}
  -DFIXTURES=${PROJECT_SOURCE_DIR}/tests/fixtures
  -DROOT=${run_dir}/runtell.contract
  -DSYSTEM=${system}
  -DOBSERVER_BUILT=${observer_built}
  -P ${CMAKE_CURRENT_SOURCE_DIR}/contract.cmake)
add_test(NAME runtell.show COMMAND ${CMAKE_COMMAND}
  -DTOOL=$<TARGET_FILE:runtell>
  -DFIXTURES=${PROJECT_SOURCE_DIR}/tests/fixtures
  -DROOT=${run_dir}/runtell.show
  -P ${CMAKE_CURRENT_SOURCE_DIR}/show.cmake)
add_test(NAME runtell.diff COMMAND ${CMAKE_COMMAND}
  -DTOOL=$<TARGET_FILE:runtell>
  -DROOT=${run_dir}/runtell.diff
  -DOBSERVER_BUILT=${observer_built}
  -P ${CMAKE_CURRENT_SOURCE_DIR}/diff.cmake)
set_tests_properties(runtell.contract runtell.show runtell.diff PROPERTIES
  SKIP_REGULAR_EXPRESSION RUNTELL-TEST-SKIPPED TIMEOUT 60)

add_subdirectory(real)
