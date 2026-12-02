@echo off
rem AmityLink client compatibility check build.
rem Purpose: compile the Windows 95 sources with the available MSVC 14.44 in
rem 32-bit mode, with warnings on, without /EHsc and without C++ runtime extras.
rem The real target build is tablet\build_vc6.bat (Visual C++ 6.0).
setlocal
set VSDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
if errorlevel 1 goto novc

cd /d "%~dp0.."
python tools\unify_encoding.py >nul
if not exist build\client-check mkdir build\client-check
cd build\client-check

cl /nologo /W3 /O2 /arch:IA32 /utf-8 /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /I "..\..\tablet\src" ^
   "..\..\tablet\src\net.cpp" "..\..\tablet\src\proto.cpp" "..\..\tablet\src\store.cpp" "..\..\tablet\src\notes.cpp" ^
   "..\..\tablet\src\file_transfer.cpp" "..\..\tablet\src\sha256.cpp" "..\..\tablet\src\alarm_sound.cpp" ^
   "..\..\tablet\src\main.cpp" "..\..\tablet\src\render.cpp" "..\..\tablet\src\bmp_text.cpp" ^
   /link wsock32.lib user32.lib gdi32.lib advapi32.lib comdlg32.lib winmm.lib /subsystem:windows /out:amity.exe
if errorlevel 1 goto buildfail

echo build_check: OK
goto done

:novc
echo vcvarsall.bat not found
exit /b 1
:buildfail
echo build_check: FAILED
exit /b 1
:done
endlocal
