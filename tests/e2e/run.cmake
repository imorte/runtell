# Runs one command by itself and once more while it is watched, and checks that
#
# - the command did the same both times: stdout, stderr, exit code, files left behind;
# - the record holds what the expectation says (see check.c).
#
#   LEVEL     alone (no second run), observe (tests/tools/observe.c) or runtell
#   COMMAND   the command; ALONE is the same with a full path if it differs
#   EXPECT    the expectation; its "given" lines say what must exist before the run
#   FILES     optional directory that is copied to where the command runs. A
#             prepare.cmake in it is not copied but included.
#   ROOT      directory for this test
#   OBSERVER_BUILT  whether this system's observer is part of the build
#   TOOL, CHECK, PROBE_DIR, LIBRARY_DIR, SYSTEM

cmake_minimum_required(VERSION 3.20)

include(${CMAKE_CURRENT_LIST_DIR}/skip.cmake)

if(NOT ALONE)
  set(ALONE ${COMMAND})
endif()
set(work ${ROOT}/work)
set(home ${ROOT}/home)
set(tmp ${ROOT}/tmp)
set(session ${ROOT}/session)
set(record ${ROOT}/record.rec)
set(input ${ROOT}/input.txt)

# Without SHELL, macOS looks for Info.plist next to the copy of sh (see HEAP-36).
if(SYSTEM STREQUAL "macos" AND EXPECT MATCHES "/start-shell[.]expect$")
  unset(ENV{SHELL})
endif()

set(ENV{HOME} ${home})
set(ENV{USERPROFILE} ${home})
foreach(name TMPDIR TMP TEMP)
  set(ENV{${name}} ${tmp})
endforeach()

set(failed FALSE)
macro(fail text)
  message(NOTICE "FAILED: ${text}")
  set(failed TRUE)
endmacro()

file(STRINGS ${EXPECT} statements REGEX "^(given|needs|main exits|then main exits) " ENCODING UTF-8)

# Made up, and must not be in anything that Runtell writes. Probes use the second one.
set(secret "hunter2-is-secret")
set(secrets "hunter2-is-secret|also-secret")
set(variables "^given (variable|secret) ")
foreach(statement IN LISTS statements)
  if(statement MATCHES "^given variable ([A-Z_]+)=(.*)$")
    set(ENV{${CMAKE_MATCH_1}} "${CMAKE_MATCH_2}")
  elseif(statement MATCHES "^given secret ([A-Z_]+)$")
    set(ENV{${CMAKE_MATCH_1}} "${secret}")
  elseif(statement MATCHES "${variables}")
    message(FATAL_ERROR "${EXPECT}: cannot read ${statement}")
  endif()
endforeach()

function(prepare)
  file(REMOVE_RECURSE ${work} ${home} ${tmp} ${session})
  file(MAKE_DIRECTORY ${work} ${home} ${tmp} ${session})
  if(FILES)
    file(COPY ${FILES}/ DESTINATION ${work} PATTERN prepare.cmake EXCLUDE)
    if(EXISTS ${FILES}/prepare.cmake)
      include(${FILES}/prepare.cmake)
    endif()
  endif()
  foreach(statement IN LISTS statements)
    if(statement MATCHES "${variables}" OR NOT statement MATCHES "^given ([a-z-]+) (.+)$")
      continue()
    endif()
    set(kind ${CMAKE_MATCH_1})
    set(path ${work}/${CMAKE_MATCH_2})
    if(CMAKE_MATCH_2 MATCHES "^~/(.+)$")
      set(path ${home}/${CMAKE_MATCH_1})
    endif()
    if(kind STREQUAL "directory")
      file(MAKE_DIRECTORY ${path})
    else()
      file(WRITE ${path} "given\n")
      if(kind STREQUAL "read-only")
        file(CHMOD ${path} FILE_PERMISSIONS OWNER_READ GROUP_READ WORLD_READ)
      elseif(NOT kind STREQUAL "file")
        message(FATAL_ERROR "${EXPECT}: unknown kind ${kind}")
      endif()
    endif()
  endforeach()
endfunction()

function(list_files out)
  file(GLOB_RECURSE in_work LIST_DIRECTORIES true RELATIVE ${work} ${work}/*)
  file(GLOB_RECURSE in_tmp LIST_DIRECTORIES true RELATIVE ${tmp} ${tmp}/*)
  if(FILES)
    set(in_tmp "") # Real programs keep caches there.
  endif()
  set(${out} "${in_work} and in the temporary directory: ${in_tmp}" PARENT_SCOPE)
endfunction()

function(run name)
  execute_process(COMMAND ${ARGN} WORKING_DIRECTORY ${work} INPUT_FILE ${input}
    OUTPUT_FILE ${ROOT}/${name}.out ERROR_FILE ${ROOT}/${name}.err RESULT_VARIABLE code)
  set(${name}_code "${code}" PARENT_SCOPE)
  list_files(files)
  set(${name}_files "${files}" PARENT_SCOPE)
endfunction()

function(show_output name)
  file(READ ${ROOT}/${name}.err text LIMIT 4000)
  message(NOTICE "stderr of this run:\n${text}")
endfunction()

# What the command must exit with, and what a shell would make of it.
set(expected_code 0)
set(killed FALSE)
foreach(statement IN LISTS statements)
  if(statement MATCHES "main exits ([0-9]+)$")
    set(expected_code ${CMAKE_MATCH_1})
  elseif(statement MATCHES "main exits signal SIGKILL$") # the only one so far
    set(expected_code 137)
    set(killed TRUE)
  elseif(statement STREQUAL "needs ordinary-user" AND NOT SYSTEM STREQUAL "windows")
    execute_process(COMMAND id -u OUTPUT_VARIABLE user OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(user STREQUAL "0")
      skip("root is never denied anything")
      return()
    endif()
  endif()
endforeach()

file(REMOVE_RECURSE ${ROOT})
file(WRITE ${input} "first line of stdin\nsecond line, without a newline at the end")

prepare()
run(alone ${ALONE})
if(killed AND alone_code MATCHES "^[0-9]+$" OR NOT killed AND NOT alone_code STREQUAL expected_code)
  show_output(alone)
  message(FATAL_ERROR
    "The command does not work even by itself: ${alone_code} instead of ${expected_code}")
endif()
if(LEVEL STREQUAL "alone")
  return()
endif()

prepare()
if(LEVEL STREQUAL "observe")
  run(watched ${TOOL} ${LIBRARY_DIR} ${session} ${record} ${COMMAND})
  set(expected_code 0)
  set(form "")
else()
  run(watched ${TOOL} -o ${record} -- ${COMMAND})
  set(form --clean ${SYSTEM})
endif()

if(watched_code STREQUAL "125")
  skip_if_not_ready()
  if(skipped)
    return()
  endif()
endif()

if(NOT watched_code STREQUAL expected_code)
  show_output(watched)
  fail("the exit code is ${watched_code} instead of ${expected_code}")
endif()

# Runtell may add its summary to stderr, but only after what the command wrote.
foreach(stream out err)
  file(READ ${ROOT}/alone.${stream} wanted HEX)
  file(READ ${ROOT}/watched.${stream} got HEX)
  string(LENGTH "${wanted}" length)
  if(LEVEL STREQUAL "runtell" AND stream STREQUAL "err")
    string(SUBSTRING "${got}" 0 ${length} got)
  endif()
  if(NOT "x${got}" STREQUAL "x${wanted}")
    fail("std${stream} is different: compare ${ROOT}/alone.${stream} and watched.${stream}")
  endif()
endforeach()

if(NOT watched_files STREQUAL alone_files)
  fail("different files were left behind")
  message(NOTICE "  alone:   ${alone_files}\n  watched: ${watched_files}")
endif()

if(NOT EXISTS ${record})
  show_output(watched)
  message(FATAL_ERROR "There is no record")
endif()
# With `observe` the files of the session are still there.
file(GLOB_RECURSE written ${session}/*)
foreach(file IN LISTS written ITEMS ${record} ${ROOT}/watched.err)
  file(STRINGS ${file} found REGEX "${secrets}" LIMIT_COUNT 1)
  if(found)
    fail("the value of a variable is in ${file}")
  endif()
endforeach()

set(forbidden --forbid ${session} --forbid ${LIBRARY_DIR})
if(SYSTEM STREQUAL "macos")
  # Kept copies are outside both the session and the test's temporary directory.
  execute_process(COMMAND /usr/bin/getconf DARWIN_USER_CACHE_DIR
    OUTPUT_VARIABLE cache OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  list(APPEND forbidden --forbid "${cache}/runtell")
endif()
execute_process(RESULT_VARIABLE code COMMAND ${CHECK} ${form}
  --work ${work} --home ${home} --tmp ${tmp} --bin ${PROBE_DIR}
  ${forbidden} ${record} ${EXPECT})
if(NOT code EQUAL 0)
  fail("the record is wrong")
endif()
if(failed)
  message(FATAL_ERROR "The test failed. Its files are in ${ROOT}")
endif()
