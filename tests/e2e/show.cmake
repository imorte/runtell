# Checks what docs/format.md promises about reading records with "runtell show". This
# needs no observer, so it runs as soon as the command line is there.

cmake_minimum_required(VERSION 3.20)

include(${CMAKE_CURRENT_LIST_DIR}/skip.cmake)

execute_process(COMMAND ${TOOL} show ${FIXTURES}/ok.rec
  RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(code STREQUAL "125" AND out STREQUAL "" AND
   err MATCHES "^runtell: show does not work yet\r?\n$")
  skip("${err}")
  return()
endif()

file(REMOVE_RECURSE ${ROOT})
file(MAKE_DIRECTORY ${ROOT})
set(failures 0)

# show(<exit code> <file> <options and patterns>...): every pattern must be in what is
# printed, no matter whether on stdout or stderr. "not" turns the next one around.
function(show code file)
  set(patterns ${ARGN})
  set(options "")
  if(ARGN MATCHES "^--all")
    list(POP_FRONT patterns options)
  endif()
  execute_process(COMMAND ${TOOL} show ${file} ${options}
    RESULT_VARIABLE got_code OUTPUT_VARIABLE out ERROR_VARIABLE err)
  set(problem "")
  if(NOT got_code STREQUAL code)
    set(problem "exit code ${got_code}, expected ${code}")
  endif()
  set(turned FALSE)
  foreach(pattern IN LISTS patterns)
    if(pattern STREQUAL "not")
      set(turned TRUE)
      continue()
    endif()
    string(TOLOWER "${out}${err}" text)
    if(text MATCHES "${pattern}")
      set(found TRUE)
    else()
      set(found FALSE)
    endif()
    if(found STREQUAL turned)
      string(APPEND problem "\nexpected to match: ${pattern} (turned around: ${turned})")
    endif()
    set(turned FALSE)
  endforeach()
  if(problem)
    message(NOTICE "FAILED: runtell show ${file} ${options}: ${problem}\n${out}${err}")
    math(EXPR failures "${failures} + 1")
    set(failures ${failures} PARENT_SCOPE)
  endif()
endfunction()

show(0 ${FIXTURES}/ok.rec "npm" not "incomplete|truncated")
show(0 ${FIXTURES}/ok.rec --all "package\\.json" "\\.env\\.local" "\\.npmrc" "dash" "node" "debug-0\\.log")
show(0 ${FIXTURES}/fail.rec "1")
show(0 ${FIXTURES}/fail.rec --all "\\.env\\.local")

# What could not be seen is said, with the program.
show(0 ${FIXTURES}/gaps.rec "/bin/sh|sh")
show(0 ${FIXTURES}/gaps.rec --all "/bin/sh" "grep" "out\\.js" "bad")

# Unknown events are counted. A gap counts as one even if its reason is unknown.
show(0 ${FIXTURES}/newer.rec "3 unknown events" "incomplete recording: helper")

# A record that was cut short is shown, and said to be incomplete.
file(READ ${FIXTURES}/ok.rec text)
string(REGEX REPLACE "{\"type\":\"end\"[^\n]*\n" "" cut "${text}")
file(WRITE ${ROOT}/cut.rec "${cut}")
show(0 ${ROOT}/cut.rec "npm" "truncated")
string(REPLACE "\"events\":19" "\"events\":20" cut "${text}")
file(WRITE ${ROOT}/count.rec "${cut}")
show(0 ${ROOT}/count.rec "npm" "truncated")

# A record of a newer format is refused.
string(REPLACE "\"format\":2" "\"format\":3" newer "${text}")
file(WRITE ${ROOT}/format2.rec "${newer}")
show(125 ${ROOT}/format2.rec "newer")
file(WRITE ${ROOT}/garbage.rec "hello\n")
show(125 ${ROOT}/garbage.rec ".")
show(125 ${ROOT}/no-such.rec "no-such\\.rec")

if(NOT failures EQUAL 0)
  message(FATAL_ERROR "${failures} checks failed")
endif()
