# Ordinary programs that people have installed: ctest -L real. A program that is not
# there or does not work gives a skipped test.

function(add_real_test name)
  cmake_parse_arguments(PARSE_ARGV 1 arg "" "PROGRAM;FIXTURE" "COMMAND;ALONE")
  if(NOT arg_PROGRAM)
    foreach(level observe runtell)
      add_test(NAME ${level}.real.${name} COMMAND ${CMAKE_COMMAND} -E echo
        "RUNTELL-TEST-SKIPPED: ${name} is not installed")
      set_tests_properties(${level}.real.${name} PROPERTIES
        SKIP_REGULAR_EXPRESSION RUNTELL-TEST-SKIPPED LABELS real)
    endforeach()
    return()
  endif()
  foreach(level observe runtell)
    add_e2e_test(real.${name} ${level} TIMEOUT 120 LABELS real
      COMMAND ${arg_COMMAND} ALONE ${arg_ALONE} FIXTURES ${arg_FIXTURE}
      EXPECT ${CMAKE_CURRENT_SOURCE_DIR}/${name}.expect
      FILES ${CMAKE_CURRENT_SOURCE_DIR}/${name})
  endforeach()
endfunction()

# Finds a program that can tell its version. Windows, for one, has a python3 that only
# opens the store.
function(find_working out)
  find_program(${out} NAMES ${ARGN})
  mark_as_advanced(${out})
  if(${out})
    execute_process(COMMAND ${${out}} --version RESULT_VARIABLE code OUTPUT_QUIET ERROR_QUIET)
    if(NOT code EQUAL 0)
      set(${out} "" PARENT_SCOPE)
    endif()
  endif()
endfunction()

# The commands are given the way people type them, without a path, so finding them is
# tested too.
find_working(RUNTELL_NPM npm.cmd npm)
add_real_test(npm-pack PROGRAM ${RUNTELL_NPM}
  COMMAND npm pack --dry-run ALONE ${RUNTELL_NPM} pack --dry-run)
add_real_test(npm-run PROGRAM ${RUNTELL_NPM}
  COMMAND npm run copy ALONE ${RUNTELL_NPM} run copy)

find_working(RUNTELL_GIT git)
add_real_test(git-status PROGRAM ${RUNTELL_GIT}
  COMMAND git status --short ALONE ${RUNTELL_GIT} status --short)

find_working(RUNTELL_PYTHON python3 python)
if(RUNTELL_PYTHON)
  get_filename_component(python ${RUNTELL_PYTHON} NAME_WE)
endif()
add_real_test(python PROGRAM ${RUNTELL_PYTHON}
  COMMAND ${python} task.py ALONE ${RUNTELL_PYTHON} task.py)

if(WIN32)
  add_real_test(batch PROGRAM cmd COMMAND cmd /c task.cmd)
else()
  add_real_test(shell PROGRAM sh COMMAND sh task.sh)
endif()

find_program(RUNTELL_GO go)
mark_as_advanced(RUNTELL_GO)
if(RUNTELL_GO)
  set(go_program ${build_dir}/tests/e2e/go-program${CMAKE_EXECUTABLE_SUFFIX})
  add_test(NAME build.go-program
    COMMAND ${CMAKE_COMMAND} -E env CGO_ENABLED=0 GOTOOLCHAIN=local GOFLAGS=
      ${RUNTELL_GO} build -o ${go_program} .
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/go-program)
  set_tests_properties(build.go-program PROPERTIES
    FIXTURES_SETUP go-program LABELS real TIMEOUT 300)
endif()
add_real_test(go-program PROGRAM ${RUNTELL_GO} COMMAND ${go_program} FIXTURE go-program)
