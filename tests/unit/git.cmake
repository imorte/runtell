# git tries a URL as the name of a directory first. The password in it must not get into
# the record that way, or into what Runtell prints.
#
# Needs RUNTELL, GIT and an own DIRECTORY.

file(REMOVE_RECURSE ${DIRECTORY})
file(MAKE_DIRECTORY ${DIRECTORY}/home ${DIRECTORY}/tmp ${DIRECTORY}/work)
foreach(name TMPDIR TMP TEMP)
  set(ENV{${name}} ${DIRECTORY}/tmp)
endforeach()
set(ENV{HOME} ${DIRECTORY}/home)
set(ENV{USERPROFILE} ${DIRECTORY}/home)
set(ENV{GIT_CONFIG_NOSYSTEM} 1)
set(ENV{GIT_TERMINAL_PROMPT} 0)
execute_process(COMMAND ${GIT} init -q ${DIRECTORY}/work RESULT_VARIABLE code
  OUTPUT_QUIET ERROR_QUIET)
if(NOT code EQUAL 0)
  message(NOTICE "RUNTELL-TEST-SKIPPED: git does not work")
  return()
endif()

function(check)
  # Nothing listens on port 1, so git fails after it has tried everything.
  execute_process(COMMAND ${RUNTELL} -o ${DIRECTORY}/x.rec ${GIT} ${ARGN}
    WORKING_DIRECTORY ${DIRECTORY}/work OUTPUT_QUIET ERROR_VARIABLE printed)
  if(printed MATCHES "^runtell: running commands on this system does not work yet")
    message(NOTICE "RUNTELL-TEST-SKIPPED: there is no observer")
    return()
  endif()
  file(READ ${DIRECTORY}/x.rec record)
  # git's own message has the URL, too. That is not ours to change.
  string(FIND "${printed}" "\nruntell: " begin)
  string(SUBSTRING "${printed}" ${begin} -1 summary)
  foreach(text record summary)
    if("${${text}}" MATCHES "S3CRET")
      message(SEND_ERROR "git ${ARGN}: the password is in the ${text}:\n${${text}}")
    endif()
    if(NOT "${${text}}" MATCHES "user:\\*\\*\\*@localhost")
      message(SEND_ERROR "git ${ARGN}: the URL is not in the ${text}:\n${${text}}")
    endif()
  endforeach()
endfunction()

check(clone https://user:S3CRET@localhost:1/a/b.git x)
check(submodule add https://user:S3CRET@localhost:1/a/b.git y)
