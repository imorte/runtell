# Turns files into a C source with their contents.
# usage: cmake -DOUTPUT=x.c -DNAMES=a,b -DFILES=a.html,b.css -P embed.cmake
string(REPLACE "," ";" names "${NAMES}")
string(REPLACE "," ";" files "${FILES}")
set(source "/* Made by cmake/embed.cmake. */\n#include \"page.h\"\n")
foreach(name file IN ZIP_LISTS names files)
  file(READ ${file} bytes HEX)
  string(REGEX REPLACE "(................................)" "\\1\n" bytes "${bytes}")
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${bytes}")
  string(APPEND source "\nconst unsigned char rt_page_${name}[] = {\n${bytes}\n};\n"
    "const size_t rt_page_${name}_size = sizeof rt_page_${name};\n")
endforeach()
file(WRITE ${OUTPUT} "${source}")
