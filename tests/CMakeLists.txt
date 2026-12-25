add_executable(test_record unit/test_record.c)
target_link_libraries(test_record PRIVATE runtell_core)
target_include_directories(test_record PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
add_test(NAME record COMMAND test_record ${CMAKE_CURRENT_SOURCE_DIR}/fixtures)

add_test(NAME cli COMMAND ${CMAKE_COMMAND}
  -DRUNTELL=$<TARGET_FILE:runtell> -DVERSION=${PROJECT_VERSION}
  -P ${CMAKE_CURRENT_SOURCE_DIR}/cli.cmake)

add_executable(test_segment unit/test_segment.c)
target_link_libraries(test_segment PRIVATE runtell_segment)
if(NOT WIN32)
  find_package(Threads REQUIRED)
  target_link_libraries(test_segment PRIVATE Threads::Threads)
endif()
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/segments)
add_test(NAME segment COMMAND test_segment ${CMAKE_CURRENT_BINARY_DIR}/segments)

add_executable(observe tools/observe.c)
target_link_libraries(observe PRIVATE runtell_core runtell_observe)

# Each part adds its tests in its own directory.
if(APPLE)
  set(system macos)
elseif(WIN32)
  set(system windows)
else()
  set(system linux)
endif()
foreach(directory observe/${system} probes e2e)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${directory}/CMakeLists.txt)
    add_subdirectory(${directory})
  endif()
endforeach()
