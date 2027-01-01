cmake_minimum_required(VERSION 3.20)

# Run the check in a separate process because it stops CMake on a mismatch.
if(DEFINED TAG)
  include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/release.cmake")
  check_release("${TAG}" "${VERSION}" "${CHANGELOG}")
  return()
endif()

set(changelog "${CMAKE_CURRENT_BINARY_DIR}/test-changelog.md")
function(expect tag version heading error)
  file(WRITE "${changelog}" "# Changelog\n\n${heading}\n\n## 1.0.0 - 2027-01-01\n")
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DTAG=${tag}" "-DVERSION=${version}"
    "-DCHANGELOG=${changelog}" -P "${CMAKE_CURRENT_LIST_FILE}"
    RESULT_VARIABLE status ERROR_VARIABLE message)
  if(error STREQUAL "")
    if(NOT status EQUAL 0)
      message(FATAL_ERROR "Rejected ${tag}: ${message}")
    endif()
  elseif(status EQUAL 0 OR NOT message MATCHES "${error}")
    message(FATAL_ERROR "Expected an error about ${error} for ${tag}, got '${message}'")
  endif()
endfunction()

set(entry "## 1.1.0 - 2027-02-01")
expect(v1.1.0 1.1.0 "${entry}" "")
expect(v1.1.1 1.1.0 "${entry}" "Tag")
expect(v1.1.0 1.1.1 "${entry}" "Tag")
# The older entry would match if the check skipped the first heading.
expect(v1.0.0 1.0.0 "${entry}" "CHANGELOG")
expect(v1.0.0 1.0.0 "  ## 1.1.0 - Unreleased" "CHANGELOG")
expect(v1.0.0 1.0.0 "##\t1.1.0 - Unreleased" "CHANGELOG")
expect(v1.1.0 1.1.0 "## 1.1.0 - Unreleased" "CHANGELOG")
expect(v1.1.0 1.1.0 "## 1.1.0" "CHANGELOG")
expect(v1.1.0-rc1 1.1.0 "${entry}" "Tag")
expect(1.1.0 1.1.0 "${entry}" "Tag")
expect(v1.1 1.1 "## 1.1 - 2027-02-01" "Tag")
file(REMOVE "${changelog}")
