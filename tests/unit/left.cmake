# Gives test_left an empty directory of its own.
file(REMOVE_RECURSE ${DIRECTORY})
file(MAKE_DIRECTORY ${DIRECTORY})
execute_process(COMMAND ${TEST} ${RUNTELL} ${COMMAND} ${DIRECTORY} RESULT_VARIABLE code)
if(NOT code EQUAL 0)
  message(FATAL_ERROR "test_left failed: ${code}")
endif()
