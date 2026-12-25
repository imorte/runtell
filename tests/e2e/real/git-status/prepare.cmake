execute_process(COMMAND git init -q WORKING_DIRECTORY ${work} COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND git add tracked.txt WORKING_DIRECTORY ${work} COMMAND_ERROR_IS_FATAL ANY)
