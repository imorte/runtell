# Tests the checker: it must accept a good record and notice every way to spoil it.

cmake_minimum_required(VERSION 3.20)

set(here ${CMAKE_CURRENT_LIST_DIR})
file(REMOVE_RECURSE ${ROOT})
file(MAKE_DIRECTORY ${ROOT})
set(failures 0)

# check(<name> <exit code> <what the output must contain> <expectation> <options and text>)
function(check name code wanted expectation text)
  file(WRITE ${ROOT}/${name}.rec "${text}")
  execute_process(COMMAND ${CHECK} ${ARGN} ${ROOT}/${name}.rec ${expectation}
    RESULT_VARIABLE got_code OUTPUT_VARIABLE got ERROR_VARIABLE err)
  set(position 0)
  if(wanted STREQUAL "")
    set(wanted "no output")
    if(NOT "${got}${err}" STREQUAL "")
      set(position -1)
    endif()
  else()
    string(FIND "${got}${err}" "${wanted}" position)
  endif()
  if(NOT got_code STREQUAL code OR position EQUAL -1)
    message(NOTICE "FAILED: ${name}: exit code ${got_code}, expected ${code} and \"${wanted}\":\n"
      "${got}${err}")
    math(EXPR failures "${failures} + 1")
    set(failures ${failures} PARENT_SCOPE)
  endif()
endfunction()

# Fills in @END@ with the right number of events.
function(finish text code out)
  string(REGEX MATCHALL "\n" newlines "${text}")
  list(LENGTH newlines count)
  math(EXPR count "${count} - 1")
  string(REPLACE "@END@" "{\"type\":\"end\",\"events\":${count},\"code\":${code}}\n" text "${text}")
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# A raw record as observe writes it, and the same as runtell does.
set(raw [[
{"type":"header","format":2,"tool":"test","os":"raw","arch":"raw","started":"raw","cwd":".","argv":["/bin/dir/parent"],"watched":["files","net","env","children"]}
{"type":"process","proc":700,"t":0,"parent":0,"path":"/bin/dir/parent","argv":["/bin/dir/parent"],"env":["CI=1","KEY"]}
{"type":"file","proc":700,"t":5,"op":"load","result":"ok","path":"/usr/lib/libc.so"}
{"type":"env","proc":700,"t":6,"name":"HOME","set":true}
{"type":"file","proc":700,"t":10,"op":"read","result":"ok","path":"/w/dir/a.txt"}
{"type":"process","proc":650,"t":20,"parent":700,"path":"/bin/dir/child","argv":["child","two words","3"],"env":["CI=1"]}
{"type":"file","proc":650,"t":30,"op":"write","result":"ok","path":"/w/dir/with space.txt"}
{"type":"file","proc":650,"t":40,"op":"mkdir","result":"ok","path":"/w/dir/sub/..//made/"}
{"type":"net","proc":650,"t":41,"op":"connect","proto":"tcp","result":"refused","addr":"127.0.0.1","port":8080}
{"type":"net","proc":650,"t":42,"op":"resolve","result":"ok","host":"localhost","addrs":["::1","127.0.0.1"]}
{"type":"net","proc":650,"t":43,"op":"listen","proto":"unix","result":"ok","addr":"/w/dir/s.sock"}
{"type":"env","proc":650,"t":44,"name":"KEY","set":false}
{"type":"file","proc":650,"t":50,"op":"rename","result":"ok","path":"/w/dir/made/2.tmp","to":"/w/dir/made/2.txt"}
{"type":"file","proc":650,"t":50,"op":"rename","result":"ok","path":"/w/dir/made/1.tmp","to":"/w/dir/made/1.txt"}
{"type":"file","proc":650,"t":55,"op":"probe","result":"missing","path":"/w/dir/made/3.txt"}
{"type":"exit","proc":650,"t":60,"code":3}
{"type":"file","proc":700,"t":70,"op":"delete","result":"ok","path":"/t/dir/scratch"}
{"type":"file","proc":700,"t":80,"op":"list","result":"ok","path":"/w/dir"}
{"type":"exit","proc":700,"t":90,"code":0}
@END@]])
set(options --work /w/dir --home /h/dir --tmp /t/dir/ --bin /bin/dir
  --forbid /s/dir --forbid /h/dir/lib/runtell)
set(clean "${raw}")
string(REPLACE "\"os\":\"raw\",\"arch\":\"raw\",\"started\":\"raw\",\"cwd\":\".\""
  "\"os\":\"linux\",\"arch\":\"x86_64\",\"started\":\"2026-12-25T09:00:00Z\",\"cwd\":\"$PROJECT\""
  clean "${clean}")
string(REPLACE "/w/dir/sub/..//made/" "/w/dir/made" clean "${clean}")
string(REPLACE "/w/dir" "$PROJECT" clean "${clean}")
string(REPLACE "/t/dir" "$TMP" clean "${clean}")
string(REPLACE ":700," ":1," clean "${clean}")
string(REPLACE ":650," ":2," clean "${clean}")

finish("${raw}" 0 good_raw)
check(good-raw 0 "" ${here}/example.expect "${good_raw}" ${options})
finish("${clean}" 0 good_clean)
check(good-clean 0 "" ${here}/example.expect "${good_clean}" --clean linux ${options})

# spoil(raw|clean <name> <problem> <old text> <new text>...): changes the good record in
# one place, which must lead to this problem.
function(spoil kind name wanted)
  set(text "${${kind}}")
  set(changes ${ARGN})
  set(before "${text}")
  while(changes)
    list(POP_FRONT changes old new)
    if(new STREQUAL "nothing")
      set(new "")
    endif()
    string(REPLACE "NEWLINE" "\n" old "${old}")
    string(REPLACE "NEWLINE" "\n" new "${new}")
    string(REPLACE "${old}" "${new}" text "${text}")
  endwhile()
  if(text STREQUAL before)
    message(FATAL_ERROR "${name} changes nothing")
  endif()
  finish("${text}" 0 text)
  if(kind STREQUAL "clean")
    set(form --clean linux)
  endif()
  check(${name} 1 "${wanted}" ${here}/example.expect "${text}" ${form} ${options})
  set(failures ${failures} PARENT_SCOPE)
endfunction()

set(read [[{"type":"file","proc":700,"t":10,"op":"read","result":"ok","path":"/w/dir/a.txt"}]])
set(list [[{"type":"file","proc":700,"t":80,"op":"list","result":"ok","path":"/w/dir"}]])
set(start [=["path":"/bin/dir/child","argv":["child","two words","3"],"env":["CI=1"]]=])
set(connect [["result":"refused","addr":"127.0.0.1"]])

spoil(raw lost-event "expected, not seen:  main read ok a.txt" "${read}NEWLINE" nothing)
spoil(raw wrong-result "expected, not seen:  main read ok a.txt"
  [["op":"read","result":"ok"]] [["op":"read","result":"missing"]])
spoil(raw wrong-result-is-shown "seen, not expected:  main read missing a.txt"
  [["op":"read","result":"ok"]] [["op":"read","result":"missing"]])
spoil(raw wrong-operation "seen, not expected:  main read ok ." "\"op\":\"list\"" "\"op\":\"read\"")
spoil(raw wrong-name "seen, not expected:  child write ok \"with space\\xff.txt\""
  "with space.txt" "with space\\udcff.txt")
spoil(raw wrong-new-name "expected, not seen:  then child rename ok made/2.tmp -> made/2.txt"
  "\"to\":\"/w/dir/made/2.txt\"" "\"to\":\"/w/dir/made/2.tmp\"")
spoil(raw wrong-process "seen, not expected:  main write ok \"with space.txt\""
  [["proc":650,"t":30]] [["proc":700,"t":30]])
spoil(raw twice "seen too often:      main read ok a.txt" "${read}" "${read}NEWLINE${read}")
spoil(raw extra-file "seen, not expected:  main write ok b.txt"
  "${read}" "${read}NEWLINE{\"type\":\"file\",\"proc\":700,\"t\":10,\"op\":\"write\",\"result\":\"ok\",\"path\":\"/w/dir/b.txt\"}")
spoil(raw extra-in-home "seen, not expected:  main read ok ~/x"
  "/usr/lib/libc.so" "/h/dir/x" "\"load\"" "\"read\"")
spoil(raw never "must not happen:     main read missing secret.txt"
  "/usr/lib/libc.so" "/w/dir/secret.txt" [["load","result":"ok"]] [["read","result":"missing"]])
spoil(raw own-files "Runtell's own:" "/usr/lib/libc.so" "/s/dir/1.ev")
spoil(raw own-rename "Runtell's own:" "/w/dir/made/1.txt" "/s/dir/moved")
spoil(raw own-script "Runtell's own:" [["parent":700]] [["parent":700,"script":"/s/dir/script"]])
spoil(raw own-socket "Runtell's own:" "/w/dir/s.sock" "/s/dir/socket")
spoil(raw own-gap "Runtell's own:" "${list}"
  [[{"type":"gap","proc":700,"t":80,"reason":"trace","lost":["files"],"what":"/s/dir/tool"}]])
spoil(clean own-library "Runtell's own:" "/usr/lib/libc.so" "~/lib/runtell/observer")
spoil(clean own-session "Runtell's own:" "/usr/lib/libc.so" "$TMP/runtell-aB123x/session/1.ev")
spoil(clean own-content "Runtell's own:" "@END@"
  [[{"type":"content","path":"~/lib/runtell/observer","size":1}NEWLINE@END@]])
spoil(raw own-variable "Runtell's own:       DYLD_RUNTELL " [["CI=1","KEY"]]
  [["CI=1","KEY","DYLD_RUNTELL=private"]])
spoil(clean own-child-variable "Runtell's own:       DYLD_RUNTELL_PROGRAM"
  [=["env":["CI=1"]]=] [=["env":["CI=1","DYLD_RUNTELL_PROGRAM"]]=])
spoil(raw own-lookup "Runtell's own:       DYLD_RUNTELL_SCRIPT" [["name":"HOME"]]
  [["name":"DYLD_RUNTELL_SCRIPT"]])

# Also exercise the other systems' cleaned paths on each host.
string(REPLACE [["os":"linux"]] [["os":"macos"]] mac "${good_clean}")
string(REPLACE "/usr/lib/libc.so" "/var/cache/runtell/Info.plist" mac "${mac}")
check(own-copy 1 "Runtell's own:" ${here}/example.expect "${mac}"
  --clean macos ${options} --forbid /private/var/cache/runtell)
string(REPLACE [["os":"linux"]] [["os":"windows"]] win "${good_clean}")
file(READ ${here}/example.expect example)
file(WRITE ${ROOT}/loose.expect "others allowed\n${example}")
string(REPLACE "/usr/lib/libc.so" "$TMP/RUNTELL-1AF-1234567/runtell.lock" win "${win}")
check(own-windows-session 1 "Runtell's own:" ${ROOT}/loose.expect "${win}"
  --clean windows ${options})
string(REPLACE "RUNTELL-1AF-1234567" "RUNTELL-1AF-1234567-extra" win "${win}")
check(windows-lookalike 0 "" ${ROOT}/loose.expect "${win}"
  --clean windows ${options})

# A sibling directory, ordinary loader settings and a similar user name are fine.
string(REPLACE "/usr/lib/libc.so" "/s/dir-extra/foo" sibling "${good_raw}")
string(REPLACE [["CI=1","KEY"]]
  [["CI=1","KEY","DYLD_RUNTELL_USER","LD_PRELOAD","DYLD_INSERT_LIBRARIES"]]
  sibling "${sibling}")
check(own-lookalikes 0 "" ${here}/example.expect "${sibling}" ${options})

spoil(raw too-early "too early:" "${list}NEWLINE" nothing "${read}" "${list}NEWLINE${read}")
spoil(raw time "not in time order:   main read ok a.txt" "\"t\":10," "\"t\":4,")
spoil(raw relative "not absolute:        a.txt" "/w/dir/a.txt" "a.txt")
spoil(raw no-child "expected, not seen:  then main starts child child"
  "{\"type\":\"process\",\"proc\":650,\"t\":20,\"parent\":700,${start}}NEWLINE" nothing)
spoil(raw unknown-process "unknown process:     650 has events"
  "{\"type\":\"process\",\"proc\":650,\"t\":20,\"parent\":700,${start}}NEWLINE" nothing)
spoil(raw wrong-parent "seen, not expected:  #9 starts #650" "\"parent\":700" "\"parent\":9")
spoil(raw wrong-program "expected, not seen:  then main starts child child" "/bin/dir/child" "/bin/child")
spoil(raw wrong-arguments "seen, not expected:  main starts #650 $BIN/child argv two words 3"
  "\"two words\",\"3\"" "\"two\",\"words\",\"3\"")
spoil(raw fork-and-exec "seen, not expected:  main starts #650 $BIN/parent"
  "${read}" "${read}NEWLINE{\"type\":\"process\",\"proc\":650,\"t\":15,\"parent\":700,\"path\":\"/bin/dir/parent\"}")
spoil(raw second-command "second command:" "\"parent\":700" "\"parent\":0")
spoil(raw no-exit "expected, not seen:  main exits 0"
  "{\"type\":\"exit\",\"proc\":700,\"t\":90,\"code\":0}NEWLINE" nothing)
spoil(raw wrong-exit "seen, not expected:  child exits 4" "\"code\":3" "\"code\":4")
spoil(raw after-exit "after its exit:      #650 delete ok" "\"proc\":700,\"t\":70" "\"proc\":650,\"t\":70")
spoil(raw gap "seen, not expected:  child has a gap: static, lost files of x"
  "${list}" "{\"type\":\"gap\",\"proc\":650,\"t\":80,\"reason\":\"static\",\"lost\":[\"files\"],\"what\":\"x\"}")
spoil(raw no-connect "expected, not seen:  child connect refused tcp 127.0.0.1 *"
  "\"port\":8080" "\"port\":0")
spoil(raw other-address "seen, not expected:  child connect refused tcp 127.0.0.2 8080"
  "${connect}" [["result":"refused","addr":"127.0.0.2"]])
spoil(raw other-outcome "seen, not expected:  child connect ok tcp 127.0.0.1 8080"
  "${connect}" [["result":"ok","addr":"127.0.0.1"]])
spoil(raw other-socket "seen, not expected:  child listen ok unix t.sock" "s.sock" "t.sock")
spoil(raw other-host "seen, not expected:  child resolve ok local ::1 127.0.0.1"
  "\"localhost\"" "\"local\"")
spoil(raw no-address "expected, not seen:  child resolve ok localhost 127.0.0.1"
  "\"::1\",\"127.0.0.1\"" "\"::1\"")
spoil(raw no-lookup "expected, not seen:  child looks-up KEY unset"
  "\"name\":\"KEY\",\"set\":false" "\"name\":\"KEY\",\"set\":true")
spoil(raw variable-lost "expected, not seen:  main has KEY" "[\"CI=1\",\"KEY\"]" "[\"CI=1\"]")
spoil(raw variable-too-many "expected, not seen:  child lacks KEY"
  "\"env\":[\"CI=1\"]" "\"same_env\":true")
spoil(raw variables-unknown "expected, not seen:  child lacks KEY"
  ",\"env\":[\"CI=1\"]" nothing)
spoil(raw other-value "expected, not seen:  child has CI=1"
  "\"env\":[\"CI=1\"]" "\"env\":[\"CI=12\"]")
spoil(clean absolute-path "path not shortened:  /w/dir/a.txt" "$PROJECT/a.txt" "/w/dir/a.txt")
spoil(clean unclean-path "unclean path:        $PROJECT/./a.txt" "$PROJECT/a.txt" "$PROJECT/./a.txt")
spoil(clean numbers "wrong number:        process 5 appears after 1" "\"proc\":2," "\"proc\":5,")
spoil(clean header-os "wrong header:        os is macos" "\"linux\"" "\"macos\"")
spoil(clean header-arch "wrong header:        arch is amd64" "x86_64" "amd64")
spoil(clean header-started "wrong header:        started is" "09:00:00Z" "09:00:00")
spoil(clean header-cwd "wrong header:        cwd is /" "\"cwd\":\"$PROJECT\"" "\"cwd\":\"/\"")

spoil(clean argument "path not shortened:  /w/dir/x in the arguments" "\"two words\"" "\"/w/dir/x\"")
spoil(clean header-argument "path not shortened:  --file=/h/dir/x in the arguments"
  "\"argv\":[\"/bin/dir/parent\"],\"watched\":[\"files\",\"net\",\"env\",\"children\"]}NEWLINE{\"type\":\"process\",\"proc\":1"
  "\"argv\":[\"x\",\"--file=/h/dir/x\"],\"watched\":[\"files\",\"net\",\"env\",\"children\"]}NEWLINE{\"type\":\"process\",\"proc\":1")

# Directories in arguments: real ones in raw events, short names in a record of runtell.
file(WRITE ${ROOT}/arguments.expect "others allowed
main runs parent
main starts child child needs-argv $PROJECT/a ~/b --c=$TMP/c
child exits 3
")
string(REPLACE "\"two words\",\"3\"" "\"/w/dir/a\",\"/h/dir/b\",\"--c=/t/dir/c\"" text "${raw}")
finish("${text}" 0 text)
check(arguments-raw 0 "" ${ROOT}/arguments.expect "${text}" ${options})
string(REPLACE "\"two words\",\"3\"" "\"$PROJECT/a\",\"~/b\",\"--c=$TMP/c\"" text "${clean}")
finish("${text}" 0 text)
check(arguments-clean 0 "" ${ROOT}/arguments.expect "${text}" --clean linux ${options})
check(arguments-mixed 1 "wrong arguments:" ${ROOT}/arguments.expect "${good_raw}" ${options})

finish("${raw}" 3 text)
check(wrong-end 1 "wrong last line:     code 3" ${here}/example.expect "${text}" ${options})
string(REPLACE "@END@" "" text "${raw}")
check(cut-short 1 "cut short:" ${here}/example.expect "${text}" ${options})
check(empty 1 "not a valid record:" ${here}/example.expect "" ${options})
check(garbage 1 "not a valid record:" ${here}/example.expect "hello\n" ${options})
string(REPLACE "\"op\":\"load\"" "\"op\":\"chmod\"" text "${good_raw}")
check(unknown-events 1 "unknown events:      1" ${here}/example.expect "${text}" ${options})

# An event may be missing only if the record admits that it could not see it.
file(WRITE ${ROOT}/gaps.expect "gaps allowed
main runs parent
main read ok a.txt
main starts child child
then child write ok x.txt
")
set(head "{\"type\":\"header\",\"format\":2,\"tool\":\"t\",\"os\":\"raw\",\"arch\":\"raw\",\"started\":\"raw\",\"cwd\":\".\",\"argv\":[\"x\"],\"watched\":[\"files\"]}
{\"type\":\"process\",\"proc\":1,\"t\":0,\"parent\":0,\"path\":\"/bin/dir/parent\"}\n")
set(tail "{\"type\":\"exit\",\"proc\":1,\"t\":9,\"code\":0}\n@END@")
function(gap_case name code wanted gaps)
  finish("${head}${gaps}${tail}" 0 text)
  file(WRITE ${ROOT}/${name}.rec "${text}")
  execute_process(COMMAND ${CHECK} ${options} ${ROOT}/${name}.rec ${ROOT}/gaps.expect
    RESULT_VARIABLE got_code OUTPUT_VARIABLE got)
  string(FIND "${got}" "${wanted}" position)
  if(NOT got_code STREQUAL code OR position EQUAL -1)
    message(NOTICE "FAILED: ${name}: exit code ${got_code}, expected ${code}:\n${got}")
    math(EXPR failures "${failures} + 1")
    set(failures ${failures} PARENT_SCOPE)
  endif()
endfunction()
gap_case(gap-silent 1 "expected, not seen:  main read ok a.txt" "")
gap_case(gap-admitted 0 "not seen, but admitted: then child write ok x.txt"
  "{\"type\":\"gap\",\"proc\":1,\"t\":1,\"reason\":\"static\",\"lost\":[\"files\",\"children\"]}\n")
gap_case(gap-of-another-kind 1 "expected, not seen:  main starts child child"
  "{\"type\":\"gap\",\"proc\":1,\"t\":1,\"reason\":\"static\",\"lost\":[\"files\",\"net\"]}\n")

# The example records of the format.
set(options --bin /usr/bin)
file(READ ${FIXTURES}/ok.rec ok)
check(fixture-ok 0 "" ${here}/ok.expect "${ok}" ${options} --clean linux)
file(READ ${FIXTURES}/fail.rec text)
check(fixture-fail 1 "seen, not expected:  test exits 1" ${here}/ok.expect "${text}" ${options} --clean linux)
file(READ ${FIXTURES}/newer.rec text)
check(fixture-newer 1 "unknown events:      3" ${here}/ok.expect "${text}" ${options})
execute_process(COMMAND ${CHECK} --clean macos ${FIXTURES}/gaps.rec ${here}/gaps.expect
  RESULT_VARIABLE code OUTPUT_VARIABLE text ERROR_VARIABLE text)
if(NOT code EQUAL 0)
  message(NOTICE "FAILED: gaps.rec: ${text}")
  math(EXPR failures "${failures} + 1")
endif()

# Mistakes in an expectation must not pass for a good record.
function(bad_expectation name text)
  file(WRITE ${ROOT}/${name}.expect "${text}\n")
  check(${name} 2 "${name}.expect:" ${ROOT}/${name}.expect "${good_raw}" ${options})
  set(failures ${failures} PARENT_SCOPE)
endfunction()
bad_expectation(bad-verb "main raed ok a.txt")
bad_expectation(bad-result "main read good a.txt")
bad_expectation(bad-process "chidl read ok a.txt")
bad_expectation(bad-range "main read ok {1..3}.txt")
bad_expectation(bad-quote "main read ok \"a.txt")
bad_expectation(bad-rest "main read ok a.txt b.txt")
bad_expectation(bad-protocol "main connect ok 127.0.0.1 80")
bad_expectation(bad-variable "never main has KEY")
bad_expectation(bad-lookup "main looks-up KEY")
bad_expectation(bad-system "@beos main read ok a.txt")

if(NOT failures EQUAL 0)
  message(FATAL_ERROR "${failures} checks failed")
endif()
