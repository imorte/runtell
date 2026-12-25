add_executable(test_record unit/test_record.c)
target_link_libraries(test_record PRIVATE runtell_core)
target_include_directories(test_record PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
add_test(NAME record COMMAND test_record ${CMAKE_CURRENT_SOURCE_DIR}/fixtures)

add_test(NAME cli COMMAND ${CMAKE_COMMAND}
  -DRUNTELL=$<TARGET_FILE:runtell> -DVERSION=${PROJECT_VERSION}
  -P ${CMAKE_CURRENT_SOURCE_DIR}/cli.cmake)
