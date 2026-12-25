# Checks exit codes and output of the runtell program itself.

function(expect code out_pattern err_pattern)
  execute_process(COMMAND ${RUNTELL} ${ARGN}
    RESULT_VARIABLE got_code OUTPUT_VARIABLE got_out ERROR_VARIABLE got_err)
  if(NOT got_code STREQUAL code)
    message(SEND_ERROR "runtell ${ARGN}: exit code ${got_code}, expected ${code}")
  endif()
  if(NOT got_out MATCHES "${out_pattern}")
    message(SEND_ERROR "runtell ${ARGN}: stdout does not match ${out_pattern}:\n${got_out}")
  endif()
  if(NOT got_err MATCHES "${err_pattern}")
    message(SEND_ERROR "runtell ${ARGN}: stderr does not match ${err_pattern}:\n${got_err}")
  endif()
endfunction()

string(REPLACE "." "\\." version "${VERSION}")
expect(0 "^runtell ${version}\r?\n$" "^$" --version)
expect(0 "Usage:" "^$" --help)
expect(0 "Usage:" "^$" -h)
expect(125 "^$" "Usage:")
expect(125 "^$" "unknown option --nonsense" --nonsense)
expect(125 "^$" "does not work yet" show some.rec)
expect(125 "^$" "does not work yet" -- show)
