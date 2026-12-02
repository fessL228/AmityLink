@echo off
rem Build and run the AmityLink alarm-sound WAV test (Windows x86, MSVC 14.44).
rem Only alarm_sound_build is exercised; start/stop/poll are not called, but
rem winmm.lib and user32.lib satisfy the PlaySoundA/MessageBeep references.
setlocal
set VSDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
if errorlevel 1 goto novc

cd /d "%~dp0..\.."
python tools\unify_encoding.py >nul
if not exist build\alarm-test mkdir build\alarm-test
cd build\alarm-test

cl /nologo /W3 /O2 /arch:IA32 /utf-8 /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /I "..\..\tablet\src" ^
   "..\..\tablet\src\alarm_sound.cpp" "..\..\tools\alarm_test\alarm_test.cpp" ^
   /link winmm.lib user32.lib /out:alarm_test.exe
if errorlevel 1 goto buildfail

alarm_test.exe
if not %errorlevel%==0 goto testfail
goto done

:novc
echo vcvarsall.bat not found
exit /b 1
:buildfail
echo alarm_test build failed
exit /b 1
:testfail
echo alarm_test FAILED
exit /b 1
:done
endlocal
