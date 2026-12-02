@echo off
rem Build and run the AmityLink notes-canvas test (Windows x86, MSVC 14.44).
rem notes.cpp is pulled in by #include; only the stubs and the test itself
rem are compiled here. The module uses no extra libraries.
setlocal
set VSDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
if errorlevel 1 goto novc

cd /d "%~dp0..\.."
python tools\unify_encoding.py >nul
if not exist build\notes-test mkdir build\notes-test
cd build\notes-test

cl /nologo /W3 /O2 /arch:IA32 /utf-8 /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /I "..\..\tablet\src" ^
   "..\..\tools\notes_test\notes_test.cpp" ^
   /link /out:notes_test.exe
if errorlevel 1 goto buildfail

notes_test.exe
if not %errorlevel%==0 goto testfail
goto done

:novc
echo vcvarsall.bat not found
exit /b 1
:buildfail
echo notes_test build failed
exit /b 1
:testfail
echo notes_test FAILED
exit /b 1
:done
endlocal
