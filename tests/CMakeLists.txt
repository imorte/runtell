# The tests can start the programs of another build: those of a static one, for example, together
# with small programs that an ordinary compiler has made. Or they take the program and its library
# from an unpacked archive, and only the test tool from a build.
set(RUNTELL_TESTED_BUILD "" CACHE PATH "Build directory whose programs are tested instead")
set(RUNTELL_TESTED_FILES "" CACHE PATH "Directory with bin and lib that are tested instead")
file(REAL_PATH ${PROJECT_BINARY_DIR} tested)
set(tested_runtell $<TARGET_FILE:runtell>)
set(tested_observe $<TARGET_FILE:observe>)
if(RUNTELL_TESTED_BUILD)
  file(REAL_PATH ${RUNTELL_TESTED_BUILD} tested)
  set(tested_runtell ${tested}/bin/runtell${CMAKE_EXECUTABLE_SUFFIX})
  set(tested_observe ${tested}/tests/tools/observe${CMAKE_EXECUTABLE_SUFFIX})
endif()
if(RUNTELL_TESTED_FILES)
  file(REAL_PATH ${RUNTELL_TESTED_FILES} tested)
  set(tested_runtell ${tested}/bin/runtell${CMAKE_EXECUTABLE_SUFFIX})
endif()
set(tested_libraries ${tested}/lib/runtell)

add_executable(test_record unit/test_record.c)
target_link_libraries(test_record PRIVATE runtell_core)
target_include_directories(test_record PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
add_test(NAME record COMMAND test_record ${CMAKE_CURRENT_SOURCE_DIR}/fixtures)

foreach(name shell secrets leaks paths clean classify contents tree variables summary diff made report)
  add_executable(test_${name} unit/test_${name}.c)
  target_link_libraries(test_${name} PRIVATE runtell_core)
  target_include_directories(test_${name} PRIVATE
    ${PROJECT_SOURCE_DIR}/src/core ${PROJECT_SOURCE_DIR}/src/diff
    ${PROJECT_SOURCE_DIR}/src/report)
endforeach()
add_test(NAME shell COMMAND test_shell)
add_test(NAME secrets COMMAND test_secrets)
add_test(NAME leaks COMMAND test_leaks)
add_test(NAME paths COMMAND test_paths)
add_test(NAME clean COMMAND test_clean)
add_test(NAME classify COMMAND test_classify)
add_test(NAME contents COMMAND test_contents)
add_test(NAME tree COMMAND test_tree)
add_test(NAME variables COMMAND test_variables)
# To accept a new look of the summary, run test_summary with --update at the end.
add_test(NAME summary COMMAND test_summary
  ${CMAKE_CURRENT_SOURCE_DIR}/fixtures ${CMAKE_CURRENT_SOURCE_DIR}/unit/summary)
add_test(NAME diff COMMAND test_diff
  ${CMAKE_CURRENT_SOURCE_DIR}/unit/diff ${CMAKE_CURRENT_SOURCE_DIR}/unit/summary)
add_test(NAME report COMMAND test_report
  ${CMAKE_CURRENT_SOURCE_DIR}/unit/report ${CMAKE_CURRENT_SOURCE_DIR}/unit/summary
  ${CMAKE_CURRENT_SOURCE_DIR}/unit/diff)
set_tests_properties(summary diff report PROPERTIES TIMEOUT 60)

# Needs Chrome or a relative of it, and starts it without a window and with a profile of its own.
set(RUNTELL_BROWSER "" CACHE FILEPATH "Browser to test the page of a report with")
find_program(RUNTELL_NODE node)
mark_as_advanced(RUNTELL_NODE)
if(RUNTELL_BROWSER AND RUNTELL_NODE)
  add_test(NAME page COMMAND ${RUNTELL_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/page/test.mjs
    ${tested_runtell} ${RUNTELL_BROWSER} ${CMAKE_CURRENT_SOURCE_DIR}/unit
    ${CMAKE_CURRENT_BINARY_DIR}/page)
  set_tests_properties(page PROPERTIES TIMEOUT 90)
endif()
add_test(NAME made COMMAND test_made)

add_test(NAME release-version COMMAND ${CMAKE_COMMAND}
  -P ${CMAKE_CURRENT_SOURCE_DIR}/release/version.cmake)

add_test(NAME cli COMMAND ${CMAKE_COMMAND}
  -DRUNTELL=${tested_runtell} -DVERSION=${PROJECT_VERSION}
  -DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures -DDIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/cli
  -DMANUAL=${PROJECT_SOURCE_DIR}/docs/runtell.1 -P ${CMAKE_CURRENT_SOURCE_DIR}/cli.cmake)

# The whole program with an observer that needs nothing from the system.
add_executable(runtell_fake ${PROJECT_SOURCE_DIR}/src/cli/main.c unit/fake_observer.c)
target_link_libraries(runtell_fake PRIVATE runtell_cli)
add_executable(command unit/command.c)
target_link_libraries(command PRIVATE runtell_options)
add_executable(test_interrupt unit/test_interrupt.c)
target_link_libraries(test_interrupt PRIVATE runtell_options)
add_test(NAME run COMMAND ${CMAKE_COMMAND}
  -DRUNTELL=$<TARGET_FILE:runtell_fake> -DCOMMAND=$<TARGET_FILE:command>
  -DDIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/run
  -P ${CMAKE_CURRENT_SOURCE_DIR}/unit/run.cmake)
find_program(RUNTELL_GIT git)
mark_as_advanced(RUNTELL_GIT)
if(RUNTELL_GIT)
  add_test(NAME git COMMAND ${CMAKE_COMMAND}
    -DRUNTELL=${tested_runtell} -DGIT=${RUNTELL_GIT}
    -DDIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/git
    -P ${CMAKE_CURRENT_SOURCE_DIR}/unit/git.cmake)
  set_tests_properties(git PROPERTIES SKIP_REGULAR_EXPRESSION RUNTELL-TEST-SKIPPED TIMEOUT 60)
endif()
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/interrupt/tmp)
add_test(NAME interrupt COMMAND test_interrupt
  $<TARGET_FILE:runtell_fake> $<TARGET_FILE:command> ${CMAKE_CURRENT_BINARY_DIR}/interrupt)
set_tests_properties(interrupt PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
add_executable(test_left unit/test_left.c)
target_link_libraries(test_left PRIVATE runtell_options)
if(WIN32)
  target_link_libraries(test_left PRIVATE advapi32)
endif()
add_test(NAME left COMMAND ${CMAKE_COMMAND}
  -DTEST=$<TARGET_FILE:test_left> -DRUNTELL=$<TARGET_FILE:runtell_fake>
  -DCOMMAND=$<TARGET_FILE:command> -DDIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/left
  -P ${CMAKE_CURRENT_SOURCE_DIR}/unit/left.cmake)
set_tests_properties(left PROPERTIES TIMEOUT 120)

add_executable(test_segment unit/test_segment.c)
target_link_libraries(test_segment PRIVATE runtell_segment)
if(NOT WIN32)
  find_package(Threads REQUIRED)
  target_link_libraries(test_segment PRIVATE Threads::Threads)
endif()
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/segments)
add_test(NAME segment COMMAND test_segment ${CMAKE_CURRENT_BINARY_DIR}/segments)

add_executable(observe tools/observe.c)
target_link_libraries(observe PRIVATE runtell_core runtell_observe)
# Not next to this file's other programs: there it would clash with the directory observe.
set_target_properties(observe PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/tools$<1:>)

# Each part adds its tests in its own directory.
if(APPLE)
  set(system macos)
elseif(WIN32)
  set(system windows)
else()
  set(system linux)
endif()
foreach(directory observe/${system} probes e2e)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${directory}/CMakeLists.txt)
    add_subdirectory(${directory})
  endif()
endforeach()
