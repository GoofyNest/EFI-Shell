@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin\clang.exe" ^
    -fshort-wchar -fno-builtin -O0 -Wall -Wextra -Werror ^
    -I "%~dp0include" -I "%~dp0include\X64" ^
    "%~dp0menu-tests.c" -o "%~dp0build\menu-tests.exe"
if errorlevel 1 exit /b 1
"%~dp0build\menu-tests.exe"

