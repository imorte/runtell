# Checks what CONTRIBUTING.md promises about running commands with runtell, apart from
# the record: exit codes, stdin, and nothing left behind.

cmake_minimum_required(VERSION 3.20)

include(${CMAKE_CURRENT_LIST_DIR}/skip.cmake)

set(LEVEL runtell)
set(COMMAND ${PROBE_DIR}/child${SUFFIX})
file(REMOVE_RECURSE ${ROOT})
file(MAKE_DIRECTORY ${ROOT}/work ${ROOT}/tmp)
foreach(name TMPDIR TMP TEMP)
  set(ENV{${name}} ${ROOT}/tmp)
endforeach()

skip_if_not_ready()
if(skipped)
  return()
endif()

set(failures 0)
# expect(<exit code> <stdout pattern> <stderr pattern> <arguments of runtell>...)
function(expect code out_pattern err_pattern)
  execute_process(COMMAND ${TOOL} ${ARGN} WORKING_DIRECTORY ${ROOT}/work
    RESULT_VARIABLE got_code OUTPUT_VARIABLE got_out ERROR_VARIABLE got_err)
  if(NOT got_code STREQUAL code OR NOT got_out MATCHES "${out_pattern}" OR
     NOT got_err MATCHES "${err_pattern}")
    message(NOTICE "FAILED: runtell ${ARGN}\n"
      "exit code ${got_code}, expected ${code}\n"
      "stdout, expected to match ${out_pattern}:\n${got_out}\n"
      "stderr, expected to match ${err_pattern}:\n${got_err}")
    math(EXPR failures "${failures} + 1")
    set(failures ${failures} PARENT_SCOPE)
  endif()
endfunction()

# The summary goes to stderr, so stdout stays empty.
expect(0 "^$" "." ${COMMAND})
expect(0 "^$" "." -- ${COMMAND})
expect(0 "^$" "." --all -- ${COMMAND})
expect(5 "^$" "." -- ${COMMAND} written.txt 5)
expect(0 "^$" "written.txt" --all -- ${COMMAND} written.txt 0)
# The file can be opened but every write fails with ENOSPC.
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND EXISTS "/dev/full")
  expect(23 "^$" "cannot write the record" -o /dev/full -- ${COMMAND} written.txt 23)
endif()
file(REMOVE ${ROOT}/work/written.txt)

# Options after the command belong to the command.
expect(0 "^$" "." ${COMMAND} --all)
expect(0 "^$" "." -- ${COMMAND} --all -o nothing.rec)

file(GLOB left ${ROOT}/work/* ${ROOT}/work/.* ${ROOT}/tmp/*)
if(left)
  message(NOTICE "FAILED: runtell left files behind: ${left}")
  math(EXPR failures "${failures} + 1")
endif()

expect(127 "^$" "." -- no-such-program-anywhere)
expect(127 "^$" "." -- ${ROOT}/work/no-such-program)
file(WRITE ${ROOT}/plain.txt "not a program\n")
file(CHMOD ${ROOT}/plain.txt FILE_PERMISSIONS OWNER_READ OWNER_WRITE)
# Not only that it cannot be started, but why.
expect(126 "^$" "[Pp]ermission denied|not a program" -- ${ROOT}/plain.txt)
expect(126 "^$" "[Pp]ermission denied|[Ii]s a directory" -- ${ROOT}/work)

expect(125 "^$" "." --)
expect(125 "^$" "." -o)
expect(125 "^$" "." -o ${ROOT}/a.rec)
expect(125 "^$" "." --nonsense -- ${COMMAND})
expect(125 "^$" "." -o ${ROOT}/no-such-directory/a.rec -- ${COMMAND})

if(NOT failures EQUAL 0)
  message(FATAL_ERROR "${failures} checks failed")
endif()
