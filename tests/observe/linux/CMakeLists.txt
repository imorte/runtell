# The actors are ordinary programs: no sanitizers, no project options.
include(CheckCSourceCompiles)
include(CheckCSourceRuns)
find_package(Threads REQUIRED)

set(actors ${CMAKE_CURRENT_BINARY_DIR}/actors)
function(add_actor name)
  set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${actors})
  target_compile_options(${name} PRIVATE -Wall -Wextra)
endfunction()

add_executable(actor actor.c)
target_compile_definitions(actor PRIVATE _GNU_SOURCE)
target_link_libraries(actor PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
add_actor(actor)

set(CMAKE_REQUIRED_LINK_OPTIONS -static)
check_c_source_compiles("int main(void) { return 0; }" RUNTELL_CAN_LINK_STATIC)
unset(CMAKE_REQUIRED_LINK_OPTIONS)
if(RUNTELL_CAN_LINK_STATIC)
  add_executable(actor_static actor.c)
  target_compile_definitions(actor_static PRIVATE _GNU_SOURCE STATIC)
  target_link_libraries(actor_static PRIVATE Threads::Threads)
  target_link_options(actor_static PRIVATE -static)
  add_actor(actor_static)
endif()

set(raw_flags -ffreestanding -fno-stack-protector -fno-pie)
set(raw_link_flags -nostdlib -static)
add_executable(raw raw.c)
target_compile_options(raw PRIVATE ${raw_flags})
target_link_options(raw PRIVATE ${raw_link_flags})
add_actor(raw)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64)$")
  set(CMAKE_REQUIRED_FLAGS "-m32 -ffreestanding -fno-pie")
  set(CMAKE_REQUIRED_LINK_OPTIONS -m32 ${raw_link_flags})
  check_c_source_compiles("void _start(void) {} int main(void) { return 0; }" RUNTELL_CAN_BUILD_32)
  unset(CMAKE_REQUIRED_FLAGS)
  unset(CMAKE_REQUIRED_LINK_OPTIONS)
  if(RUNTELL_CAN_BUILD_32)
    add_executable(raw_32 raw.c)
    target_compile_options(raw_32 PRIVATE -m32 ${raw_flags})
    target_link_options(raw_32 PRIVATE -m32 ${raw_link_flags})
    add_actor(raw_32)
  endif()
endif()

add_library(plugin MODULE plugin.c)
set_target_properties(plugin PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY ${actors})

# The network. resolver.so knows names that no network has; one program is without it, and one
# has another C library.
add_library(resolver SHARED resolver.c)
set_target_properties(resolver PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY ${actors})
add_executable(net_actor net_actor.c)
target_link_libraries(net_actor PRIVATE resolver)
add_executable(net_actor_plain net_actor.c)
target_compile_definitions(resolver PRIVATE _GNU_SOURCE)
foreach(name net_actor net_actor_plain)
  target_compile_definitions(${name} PRIVATE _GNU_SOURCE)
  target_link_libraries(${name} PRIVATE Threads::Threads)
  add_actor(${name})
endforeach()

find_program(RUNTELL_MUSL_GCC musl-gcc)
mark_as_advanced(RUNTELL_MUSL_GCC)
function(add_musl_actor file source)
  if(NOT RUNTELL_MUSL_GCC)
    return()
  endif()
  string(MAKE_C_IDENTIFIER ${file} name)
  get_filename_component(directory ${actors}/${file} DIRECTORY)
  set(files ${ARGN})
  list(FILTER files EXCLUDE REGEX "^-")
  add_custom_command(OUTPUT ${actors}/${file}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${directory}
    COMMAND ${RUNTELL_MUSL_GCC} -D_GNU_SOURCE -o ${actors}/${file}
            ${CMAKE_CURRENT_SOURCE_DIR}/${source} ${ARGN}
    DEPENDS ${source} ${files} VERBATIM)
  add_custom_target(${name} ALL DEPENDS ${actors}/${file})
endfunction()
add_musl_actor(net_actor_musl net_actor.c)
add_musl_actor(musl/resolver.so resolver.c -shared -fPIC)
add_musl_actor(musl/net_actor net_actor.c ${actors}/musl/resolver.so)

add_executable(env_actor env_actor.c)
set(environment_actors env_actor)
foreach(library early first own_getenv)
  add_library(${library} SHARED ${library}.c)
  target_compile_definitions(${library} PRIVATE _GNU_SOURCE)
  set_target_properties(${library} PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY ${actors})
endforeach()
target_link_options(first PRIVATE -Wl,-z,initfirst)
function(add_env_actor name)
  add_executable(${name} env_actor.c)
  target_link_libraries(${name} PRIVATE -Wl,--no-as-needed ${ARGN})
  set(environment_actors ${environment_actors} ${name} PARENT_SCOPE)
endfunction()
add_env_actor(early_actor early first)
add_env_actor(copying_actor early)
add_env_actor(own_actor own_getenv)
if(RUNTELL_CAN_LINK_STATIC)
  add_executable(env_actor_static env_actor.c)
  target_link_options(env_actor_static PRIVATE -static)
  list(APPEND environment_actors env_actor_static)
endif()
set(CMAKE_REQUIRED_FLAGS -fsanitize=address)
set(CMAKE_REQUIRED_LINK_OPTIONS -fsanitize=address)
check_c_source_runs("int main(void) { return 0; }" RUNTELL_CAN_RUN_ASAN)
unset(CMAKE_REQUIRED_FLAGS)
unset(CMAKE_REQUIRED_LINK_OPTIONS)
if(RUNTELL_CAN_RUN_ASAN) # with musl-gcc it can be built, but not started
  add_executable(env_actor_asan env_actor.c)
  target_compile_options(env_actor_asan PRIVATE -fsanitize=address)
  target_link_options(env_actor_asan PRIVATE -fsanitize=address)
  list(APPEND environment_actors env_actor_asan)
endif()
foreach(name ${environment_actors})
  target_compile_definitions(${name} PRIVATE _GNU_SOURCE)
  target_link_libraries(${name} PRIVATE Threads::Threads)
  add_actor(${name})
endforeach()
add_musl_actor(env_actor_musl env_actor.c)

function(add_scene_test name)
  add_executable(${name} ${name}.c harness.c)
  target_link_libraries(${name} PRIVATE runtell_core)
  target_compile_definitions(${name} PRIVATE RUNTELL_LIBRARIES="${tested_libraries}")
endfunction()
add_scene_test(test_observer)
add_scene_test(test_net)
add_scene_test(test_env)

foreach(name files static descriptors existed every-call no-files addresses deep own-root
        own-view denied library interrupted no-descriptors raw raw-32 forks ignores-children
        executes long-arguments signaled ends-busy threads many untraced leaves-behind
        killed-observer starting
        signals blocked-signal group-signals ignored-signal alarm stopping low-memory terminal
        traces listener ring forbidden nested other-user unreadable privileges)
  add_test(NAME linux-${name} COMMAND test_observer ${tested_observe} ${actors} ${name})
  set_tests_properties(linux-${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
endforeach()

foreach(name tcp ipv6 pending unasked thread-asks thread-leaves other-network own-descriptors
        gives-up interrupted hangs fails threads fast-open datagrams unix not-borrowed
        not-borrowed-more silent other names impatient filtered forks real-names musl)
  add_test(NAME linux-net-${name} COMMAND test_net ${tested_observe} ${actors} ${name})
  set_tests_properties(linux-net-${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
endforeach()

foreach(name asks threads many-names own-getenv forks levels levels-static scripts secret
        clean same early filters vforks restricted sanitizer musl private mounts odd-directory
        late-loader)
  add_test(NAME linux-env-${name} COMMAND test_env ${tested_observe} ${actors} ${name})
  set_tests_properties(linux-env-${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
endforeach()

# The same with an unusual order of events, see order.c.
add_executable(observe_order ${PROJECT_SOURCE_DIR}/tests/tools/observe.c order.c)
target_link_libraries(observe_order PRIVATE runtell_core runtell_observe)
target_link_options(observe_order PRIVATE -Wl,--wrap=waitpid)
function(add_order_test order name)
  set(test linux-${name}-${order})
  add_test(NAME ${test} COMMAND test_observer $<TARGET_FILE:observe_order> ${actors} ${name})
  set_tests_properties(${test} PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 90 ENVIRONMENT RUNTELL_TEST_ORDER=${order})
endfunction()
foreach(order parent-last parent-first random)
  foreach(name forks ignores-children executes signaled ends-busy threads untraced interrupted
          leaves-behind killed-children killed-parents killed-family)
    add_order_test(${order} ${name})
  endforeach()
endforeach()
add_order_test(random many)
add_order_test(random ends-unseen)

foreach(name incomplete shell npm git python go busybox strace gdb sudo node-net python-net go-net
        git-net curl)
  add_test(NAME linux-command-${name} COMMAND
    sh ${CMAKE_CURRENT_SOURCE_DIR}/commands.sh ${tested_observe} ${tested_libraries} ${name})
  set_tests_properties(linux-command-${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
endforeach()
