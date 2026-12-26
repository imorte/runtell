# Runs a small program several times under Runtell and compares the records: twice the same must
# be no difference, although temporary files, logs and the time have other names, and whatever
# is changed on purpose must be among the first lines.
#
#   TOOL, ROOT, OBSERVER_BUILT, as in run.cmake

cmake_minimum_required(VERSION 3.20)

set(work ${ROOT}/work)
set(program ${ROOT}/program.cmake)
file(REMOVE_RECURSE ${ROOT})
file(MAKE_DIRECTORY ${ROOT}/home ${ROOT}/tmp)
set(ENV{HOME} ${ROOT}/home)
set(ENV{USERPROFILE} ${ROOT}/home)
foreach(name TMPDIR TMP TEMP)
  set(ENV{${name}} ${ROOT}/tmp)
endforeach()
unset(ENV{APP_MODE})

# CMake itself is the only program that is there on every system.
file(WRITE ${program} [=[
string(RANDOM LENGTH 8 random)
string(TIMESTAMP now "%Y-%m-%dT%H-%M-%S")
file(WRITE $ENV{TMPDIR}/app-${random}/data "1")
file(WRITE logs/run-${now}-${random}.log "1")
file(READ $ENV{TMPDIR}/app-${random}/data ignored)
file(READ config.json config)
if(EXISTS .env)
  file(READ .env ignored)
endif()
include(part.cmake)
execute_process(COMMAND ${CMAKE_COMMAND} -E touch $ENV{TMPDIR}/app-${random}/child)
file(REMOVE_RECURSE $ENV{TMPDIR}/app-${random})
if(NOT config MATCHES "good" OR NOT EXISTS .env OR DEFINED ENV{APP_MODE})
  message(FATAL_ERROR "does not work")
endif()
]=])

function(prepare)
  file(REMOVE_RECURSE ${work})
  file(MAKE_DIRECTORY ${work})
  file(WRITE ${work}/config.json "{\"mode\": \"good\"}\n")
  file(WRITE ${work}/.env "KEY=hunter2-is-secret") # no newline, on Windows it is longer
  file(WRITE ${work}/part.cmake "set(part 1)\n")
endfunction()

function(record name)
  execute_process(COMMAND ${TOOL} -o ${ROOT}/${name}.rec -- ${CMAKE_COMMAND} -P ${program}
    WORKING_DIRECTORY ${work} RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(code EQUAL 125 AND NOT OBSERVER_BUILT)
    message(NOTICE "RUNTELL-TEST-SKIPPED: ${err}")
    set(skipped TRUE PARENT_SCOPE)
    return()
  endif()
  if(NOT EXISTS ${ROOT}/${name}.rec)
    message(FATAL_ERROR "${name}: there is no record, exit code ${code}\n${out}${err}")
  endif()
endfunction()

# The first five lines must match the pattern.
function(expect name code pattern)
  execute_process(COMMAND ${TOOL} diff ${ROOT}/first.rec ${ROOT}/${name}.rec
    RESULT_VARIABLE got OUTPUT_VARIABLE out ERROR_VARIABLE err)
  string(REGEX MATCH "^([^\n]*\n)?([^\n]*\n)?([^\n]*\n)?([^\n]*\n)?([^\n]*\n)?" start "${out}")
  if(NOT got EQUAL code)
    message(SEND_ERROR "${name}: exit code ${got} instead of ${code}\n${out}${err}")
  elseif(NOT start MATCHES "${pattern}")
    message(SEND_ERROR "${name}: ${pattern} is not in the first lines\n${out}${err}")
  endif()
endfunction()

prepare()
record(first)
if(skipped)
  return()
endif()

prepare()
record(again)
expect(again 0 "\nNo differences that matter")

prepare()
file(WRITE ${work}/config.json "{\"mode\": \"evil\"}\n")
record(config)
expect(config 1 "\n  \\./config\\.json +other contents")

prepare()
file(REMOVE ${work}/.env)
record(env)
expect(env 1 "\n  \\./\\.env +read in A, not found in B")

prepare()
file(WRITE ${work}/part.cmake "set(part 1) # changed\n")
record(part)
expect(part 1 "\n  \\./part\\.cmake +other contents")

prepare()
set(ENV{APP_MODE} "x")
record(variable)
expect(variable 1 "\n  APP_MODE +not set in A, set in B")

# Nothing of the file with secrets but its size.
file(STRINGS ${ROOT}/first.rec line REGEX "\"content\".*/\\.env\"")
if(NOT line MATCHES "\"size\":21}$")
  message(SEND_ERROR "the record says about .env: ${line}")
endif()
