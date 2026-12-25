# Tests for parts that do not exist yet are skipped, which CTest shows as such. Only
# the exact answers of the unfinished programs count; anything else is a failure.
#
# Needs LEVEL, TOOL, COMMAND and OBSERVER_BUILT, see run.cmake.

macro(skip reason)
  message(NOTICE "RUNTELL-TEST-SKIPPED: ${reason}")
  set(skipped TRUE)
endmacro()

# Asks the tool again, with nothing but the command. Called only after the tool has
# failed, so this costs nothing once everything is there.
macro(skip_if_not_ready)
  set(skipped FALSE)
  if(LEVEL STREQUAL "observe")
    set(question ${LIBRARY_DIR} ${session} ${record} ${COMMAND})
  else()
    set(question -- ${COMMAND})
  endif()
  execute_process(COMMAND ${TOOL} ${question}
    RESULT_VARIABLE answer_code OUTPUT_VARIABLE answer_out ERROR_VARIABLE answer)
  if("${answer_code}" STREQUAL "125" AND "${answer_out}" STREQUAL "")
    if("${answer}" MATCHES "^observe: no observer for this system\r?\n$" OR
       "${answer}" MATCHES "^runtell: running commands on this system does not work yet\r?\n$")
      if(OBSERVER_BUILT)
        message(FATAL_ERROR "The observer was built but is not used: ${answer}")
      endif()
      skip("${answer}")
    elseif("${answer}" MATCHES "^runtell: running commands does not work yet\r?\n$")
      skip("${answer}")
    endif()
  endif()
endmacro()
