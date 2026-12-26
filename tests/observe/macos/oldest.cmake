# Fails if the program or the library asks for a newer macOS than it was built for.
#
#   cmake -DPROGRAM=... -DPROGRAM_OLDEST=... -DLIBRARY=... -DLIBRARY_OLDEST=... -P oldest.cmake
foreach(file PROGRAM LIBRARY)
  execute_process(COMMAND otool -l ${${file}} OUTPUT_VARIABLE commands RESULT_VARIABLE status)
  string(REGEX MATCHALL "minos [0-9.]+" found "${commands}")
  list(REMOVE_DUPLICATES found)
  if(NOT status EQUAL 0 OR NOT found STREQUAL "minos ${${file}_OLDEST}")
    message(FATAL_ERROR "${${file}}: '${found}' instead of 'minos ${${file}_OLDEST}'")
  endif()
endforeach()
