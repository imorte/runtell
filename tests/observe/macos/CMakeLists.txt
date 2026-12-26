# The programs that are observed are built without sanitizers, like any program that
# a user would run.
set(programs ${CMAKE_CURRENT_BINARY_DIR}/programs)
function(add_program name)
  add_executable(${name} actor.c)
  target_compile_options(${name} PRIVATE -Wall -Wextra)
  set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${programs})
endfunction()

add_program(actor)
foreach(architecture x86_64 arm64e)
  if(RUNTELL_BUILDS_${architecture})
    add_program(actor-${architecture})
    set_target_properties(actor-${architecture} PROPERTIES OSX_ARCHITECTURES ${architecture})
  endif()
endforeach()

add_library(plugin MODULE plugin.c)
set_target_properties(plugin PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY ${programs})

# The same program with the protections of macOS.
function(add_signed name)
  add_custom_command(OUTPUT ${programs}/actor-${name}
    COMMAND ${CMAKE_COMMAND} -E copy ${programs}/actor ${programs}/actor-${name}
    COMMAND codesign --force --sign - ${ARGN} ${programs}/actor-${name}
    DEPENDS actor runtime.entitlements VERBATIM)
  set_property(GLOBAL APPEND PROPERTY runtell_signed ${programs}/actor-${name})
endfunction()

add_signed(runtime --options runtime)
add_signed(library-validation --options library)
add_signed(restrict --options restrict)
add_signed(entitled --options runtime
  --entitlements ${CMAKE_CURRENT_SOURCE_DIR}/runtime.entitlements)
add_custom_command(OUTPUT ${programs}/actor-setuid
  COMMAND ${CMAKE_COMMAND} -E copy ${programs}/actor ${programs}/actor-setuid
  COMMAND chmod u+s ${programs}/actor-setuid
  DEPENDS actor VERBATIM)
get_property(signed GLOBAL PROPERTY runtell_signed)
add_custom_target(runtell_signed_programs ALL DEPENDS ${signed} ${programs}/actor-setuid)

add_executable(test_macos_observe test_observe.c harness.c)
target_link_libraries(test_macos_observe PRIVATE runtell_core)
foreach(name
    open probe list change copy existed every-call newer-calls syscall deep load
    load-missing descriptors bind spawn spawn-open exec fork shell-functions failures
    sh no-copies file-tools file-tools-same sh-same bash-same zsh-same dash-same ksh-same scripts-same startup-files
    shell-options signal-to-shell env
    signed architectures never-ran
    sandbox close-all threads end-busy kill-unnoticed no-descriptors file-limit small-stack outlive background background-shell
    wrecked-session killed stopped signals alone stop terminal
    npm git python)
  add_test(NAME macos-${name} COMMAND test_macos_observe $<TARGET_FILE:observe>
    ${RUNTELL_LIBRARY_DIR} ${programs} ${CMAKE_CURRENT_BINARY_DIR}/work ${name})
  set_tests_properties(macos-${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
endforeach()

add_test(NAME macos-oldest-system COMMAND ${CMAKE_COMMAND}
  -DPROGRAM=$<TARGET_FILE:runtell> -DPROGRAM_OLDEST=${CMAKE_OSX_DEPLOYMENT_TARGET}
  -DLIBRARY=$<TARGET_FILE:runtell_library> -DLIBRARY_OLDEST=11.0
  -P ${CMAKE_CURRENT_SOURCE_DIR}/oldest.cmake)
