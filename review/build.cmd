@echo off
cd /d %~dp0
mkdir bin obj
for /f "delims=" %%i in ('"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath') do set "vs=%%i"
call "%vs%\VC\Auxiliary\Build\vcvars64.bat" >nul
set "cc=cl /nologo /W3 /wd4702 /wd4717 /O1 /std:c11 /MT /Foobj\ "
%cc% /guard:cf rv.c /Fe:bin\rv.exe /link /GUARD:CF /CETCOMPAT
%cc% rv.c /Fe:bin\v-plain.exe
%cc% rv.c /Fe:bin\v-nolaa.exe /link /LARGEADDRESSAWARE:NO /DYNAMICBASE:NO
%cc% rv.c /Fe:bin\v-fixed.exe /link /FIXED
%cc% rv.c /Fe:bin\v-loadflag.exe /link /DEPENDENTLOADFLAG:0x800
%cc% rv.c /Fe:bin\v-merged.exe /link /MERGE:.rdata=.text /MERGE:.data=.text /SECTION:.text,ERW
%cc% rv.c /Fe:bin\v-align.exe /link /ALIGN:512 /FILEALIGN:512
%cc% rv.c /Fe:bin\v-smallstack.exe /link /STACK:65536
%cc% sections.c /Fe:bin\v-sections.exe
cl /nologo /O1 /GS- /Foobj\ bare.c /Fe:bin\v-bare.exe /link /NODEFAULTLIB /ENTRY:start /SUBSYSTEM:CONSOLE
cl /nologo /LD /MT /Foobj\ gone.c /Fe:bin\gone.dll
cl /nologo /LD /MT /Foobj\ needs.c bin\gone.lib /Fe:bin\needs.dll
del bin\gone.dll
setlocal
call "%vs%\VC\Auxiliary\Build\vcvarsall.bat" x64_x86 >nul
%cc% rv.c /Fe:bin\rv32.exe
%cc% rv.c /Fe:bin\v-x86.exe
%cc% rv.c /Fe:bin\v-x86-high.exe /link /BASE:0x7E000000 /FIXED
%cc% rv.c /Fe:bin\v-x86-laa.exe /link /LARGEADDRESSAWARE
%cc% sections.c /Fe:bin\v-x86-sections.exe
cl /nologo /O1 /GS- /Foobj\ bare.c /Fe:bin\v-x86-bare.exe /link /NODEFAULTLIB /ENTRY:start /SUBSYSTEM:CONSOLE
endlocal
choco install upx -y --no-progress >nul
upx -q -obin\v-upx.exe bin\v-plain.exe >nul
upx -q -obin\v-upx32.exe bin\v-x86.exe >nul
dir /b bin
