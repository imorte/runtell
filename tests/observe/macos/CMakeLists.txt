# The programs that are observed are built without sanitizers, like any program that
# a user would run.
set(programs ${CMAKE_CURRENT_BINARY_DIR}/programs)
function(add_program name source)
  add_executable(${name} ${source})
  target_compile_options(${name} PRIVATE -Wall -Wextra)
  set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${programs})
endfunction()

foreach(program actor talker)
  add_program(${program} ${program}.c)
  if(RUNTELL_BUILDS_arm64e)
    add_program(${program}-arm64e ${program}.c)
    set_target_properties(${program}-arm64e PROPERTIES OSX_ARCHITECTURES arm64e)
  endif()
endforeach()
if(RUNTELL_BUILDS_x86_64)
  add_program(actor-intel actor.c)
  add_program(actor-universal actor.c)
  set_target_properties(actor-intel PROPERTIES OSX_ARCHITECTURES x86_64)
  set_target_properties(actor-universal PROPERTIES OSX_ARCHITECTURES "x86_64;arm64")
endif()
add_program(framework framework.c)
target_link_libraries(framework PRIVATE "-framework Network")

add_library(plugin MODULE plugin.c)
add_library(inserted SHARED plugin.c) # dyld does not insert the other kind
set_target_properties(plugin inserted PROPERTIES PREFIX ""
  LIBRARY_OUTPUT_DIRECTORY ${programs})
# Without System Integrity Protection dyld also inserts it into the programs of macOS.
set(architectures arm64)
if(RUNTELL_BUILDS_arm64e)
  list(APPEND architectures arm64e)
endif()
set_target_properties(inserted PROPERTIES OSX_ARCHITECTURES "${architectures}")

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

function(add_observe_tests program)
  add_executable(${program} ${program}.c harness.c)
  target_link_libraries(${program} PRIVATE runtell_core)
  foreach(name ${ARGN})
    add_test(NAME macos-${name} COMMAND ${program} ${tested_observe}
      ${tested_libraries} ${programs} ${CMAKE_CURRENT_BINARY_DIR}/work ${name})
    set_tests_properties(macos-${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
  endforeach()
endfunction()

add_observe_tests(test_observe
    open probe list change copy existed every-call newer-calls syscall deep load
    load-missing descriptors bind spawn spawn-open exec fork shell-functions failures
    sh no-copies kept-copies waiting-copy file-tools file-tools-same
    developer-tools developer-tools-same sh-same bash-same zsh-same dash-same ksh-same scripts-same startup-files
    shell-options signal-to-shell env
    signed arm64e intel never-ran
    sandbox close-all threads end-busy kill-unnoticed no-descriptors file-limit small-stack outlive background background-shell
    wrecked-session killed stopped signals alone stop terminal
    npm git python)
add_observe_tests(test_copies side-by-side plain-copies emptied-copies killed-while-copying)
add_observe_tests(test_network
    tcp connectx net-syscall later never-asked undecided net-threads listen datagrams unix
    resolve give-up framework net-arm64e getenv names own-insert secret
    real-node real-python real-git)

add_executable(test_address test_address.c
  ${PROJECT_SOURCE_DIR}/src/observe/macos/library/address.c)
target_include_directories(test_address PRIVATE ${PROJECT_SOURCE_DIR}/src/observe/macos/library)
target_link_libraries(test_address PRIVATE runtell_options)
add_test(NAME macos-address COMMAND test_address)

add_executable(test_timeline test_timeline.c)
target_include_directories(test_timeline PRIVATE ${PROJECT_SOURCE_DIR}/src/observe/macos)
target_link_libraries(test_timeline PRIVATE runtell_observe)
add_test(NAME macos-timeline COMMAND test_timeline ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(macos-timeline PROPERTIES TIMEOUT 60)

add_test(NAME macos-oldest-system COMMAND ${CMAKE_COMMAND}
  -DPROGRAM=${tested_runtell} -DPROGRAM_OLDEST=${CMAKE_OSX_DEPLOYMENT_TARGET}
  -DLIBRARY=${tested_libraries}/runtell-observe.dylib -DLIBRARY_OLDEST=11.0
  -P ${CMAKE_CURRENT_SOURCE_DIR}/oldest.cmake)
