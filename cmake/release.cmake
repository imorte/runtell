# Only the newest entry counts. A heading marked Unreleased must stop a release.
function(check_release tag version changelog)
  if(NOT version MATCHES "^[0-9]+[.][0-9]+[.][0-9]+$" OR NOT tag STREQUAL "v${version}")
    message(FATAL_ERROR
      "Tag '${tag}' must be vMAJOR.MINOR.PATCH and match CMakeLists.txt (${version})")
  endif()
  # Find the first heading even if its spacing is wrong. Never fall back to an older entry.
  file(STRINGS "${changelog}" heading REGEX "^[ \t]*##([^#]|$)" LIMIT_COUNT 1 ENCODING UTF-8)
  if(NOT heading MATCHES "^## ([0-9.]+) - [0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]$"
     OR NOT CMAKE_MATCH_1 STREQUAL version)
    message(FATAL_ERROR
      "Expected '## ${version} - YYYY-MM-DD' first in CHANGELOG.md, got '${heading}'")
  endif()
endfunction()
