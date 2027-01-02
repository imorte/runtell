# CPack runs this on its private staging tree, after cmake --install.
set(root "${CPACK_TEMPORARY_DIRECTORY}/usr")
set(doc "${root}/share/doc/runtell")
if(NOT EXISTS "${doc}/LICENSE.musl")
  message(FATAL_ERROR "The static program needs the musl license")
endif()

execute_process(COMMAND gzip -9n "${root}/share/man/man1/runtell.1" COMMAND_ERROR_IS_FATAL ANY)
string(TIMESTAMP epoch "%s" UTC)
set(ENV{LC_ALL} C)
if(CPACK_GENERATOR STREQUAL "DEB")
  foreach(license LICENSE LICENSE.miniz LICENSE.musl)
    file(READ "${doc}/${license}" text)
    file(APPEND "${doc}/copyright" "${license}\n\n${text}\n")
    file(REMOVE "${doc}/${license}")
  endforeach()
  configure_file("${CMAKE_CURRENT_LIST_DIR}/../CHANGELOG.md" "${doc}/changelog" COPYONLY)
  execute_process(COMMAND date -Ru -d "@${epoch}" OUTPUT_VARIABLE date COMMAND_ERROR_IS_FATAL ANY)
  file(WRITE "${doc}/changelog.Debian"
    "runtell (${CPACK_PACKAGE_VERSION}-${CPACK_DEBIAN_PACKAGE_RELEASE}) unstable; urgency=medium\n\n"
    "  * Package the upstream static build.\n\n -- ${CPACK_PACKAGE_CONTACT}  ${date}")
  execute_process(COMMAND gzip -9n "${doc}/changelog" "${doc}/changelog.Debian"
    COMMAND_ERROR_IS_FATAL ANY)
elseif(CPACK_GENERATOR STREQUAL "RPM")
  execute_process(COMMAND date -u -d "@${epoch}" "+%a %b %d %Y"
    OUTPUT_VARIABLE date OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  set(CPACK_RPM_CHANGELOG_FILE "${CPACK_TOPLEVEL_DIRECTORY}/changelog")
  file(WRITE "${CPACK_RPM_CHANGELOG_FILE}"
    "* ${date} ${CPACK_PACKAGE_CONTACT} - ${CPACK_PACKAGE_VERSION}-1\n- Package the upstream static build.\n")

  # Fedora and AlmaLinux keep 64-bit libraries under lib64. The executable
  # always finds its private observer relative to bin, at ../lib/runtell.
  file(MAKE_DIRECTORY "${root}/lib64")
  file(RENAME "${root}/lib/runtell" "${root}/lib64/runtell")
  file(CREATE_LINK "../lib64/runtell" "${root}/lib/runtell" SYMBOLIC)
endif()
