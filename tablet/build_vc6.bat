@echo off
rem AmityLink tablet client: Visual C++ 6.0 command line build.
rem Target: Windows 95 / AMD Am5x86, ANSI API only, Winsock 1.1 (wsock32).
rem
rem The project sources are UTF-8. Visual C++ 6.0 does not know UTF-8, so they
rem are first copied to build\vc6\src in CP1251 by tools\vc6_to_ansi.py.
rem Run from a VC6 command prompt or point VC6_VCVARS at VCVARS32.BAT.
setlocal
cd /d "%~dp0.."

if defined VC6_VCVARS (
    if not exist "%VC6_VCVARS%" goto novc
    call "%VC6_VCVARS%" >nul
    if errorlevel 1 goto novc
    call :check_compiler
    if not errorlevel 1 goto compile
)
rem VCVARS32.BAT может отсутствовать или быть заглушкой (VC6 в TEMP):
rem тогда окружение настраиваем вручную из каталога VC98.
if defined VC6_VC98 (
    if not exist "%VC6_VC98%\BIN\CL.EXE" goto novc
    set "PATH=%VC6_VC98%\BIN;%PATH%"
    set "INCLUDE=%VC6_VC98%\INCLUDE;%VC6_VC98%\CRT\INCLUDE;%INCLUDE%"
    set "LIB=%VC6_VC98%\LIB;%VC6_VC98%\CRT\LIB;%LIB%"
    call :check_compiler
    if not errorlevel 1 goto compile
)
if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\VC98\Bin\VCVARS32.BAT" (
    call "%ProgramFiles(x86)%\Microsoft Visual Studio\VC98\Bin\VCVARS32.BAT" >nul
) else if exist "%ProgramFiles%\Microsoft Visual Studio\VC98\Bin\VCVARS32.BAT" (
    call "%ProgramFiles%\Microsoft Visual Studio\VC98\Bin\VCVARS32.BAT" >nul
)
call :check_compiler
if errorlevel 1 goto novc

:compile
python tools\vc6_to_ansi.py
if errorlevel 1 goto fail

cd build\vc6\src
if errorlevel 1 goto fail

cl /nologo /ML /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /I "." ^
   "net.cpp" "proto.cpp" "store.cpp" "notes.cpp" ^
   "file_transfer.cpp" "sha256.cpp" "alarm_sound.cpp" ^
   "main.cpp" "render.cpp" "bmp_text.cpp" ^
   /link wsock32.lib user32.lib gdi32.lib advapi32.lib comdlg32.lib winmm.lib ^
   /subsystem:windows /out:amity.exe
if errorlevel 1 goto fail

if exist "..\..\..\tablet\amity.ini" copy /y "..\..\..\tablet\amity.ini" . >nul
echo amity.exe built in %CD%
goto done

:novc
echo Visual C++ 6.0 ^(cl 12.00.x^) not found. Use a VC6 prompt or set VC6_VCVARS.
exit /b 1

:fail
echo build failed
exit /b 1

:done
endlocal
exit /b 0

:check_compiler
where cl.exe >nul 2>nul
if errorlevel 1 exit /b 1
cl 2>&1 | findstr /C:"12.00." >nul
if errorlevel 1 exit /b 1
exit /b 0
