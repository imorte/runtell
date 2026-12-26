# Built twice, as a 64-bit and a 32-bit program.
cmake_minimum_required(VERSION 3.20)
project(runtell_probe LANGUAGES C)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(bits 64)
else()
  set(bits 32)
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
add_executable(probe${bits} probe.c)
target_link_libraries(probe${bits} PRIVATE advapi32 ntdll ole32 shell32)
add_executable(reload${bits} reload.c)
foreach(name probe${bits} reload${bits})
  target_compile_options(${name} PRIVATE /W4 /utf-8 $<$<BOOL:${RUNTELL_WERROR}>:/WX>)
  target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
  set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROBE_DIR}$<1:>)
endforeach()
