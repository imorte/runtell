@echo off
mkdir made
type input.txt > made\output.txt
move made\output.txt made\moved.txt > nul
del made\moved.txt
exit /b 3
