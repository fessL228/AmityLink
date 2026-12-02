@echo off
rem Build and run the AmityLink protocol parser test (Windows x86, MSVC 14.44).
rem Only tablet\src\proto.cpp is compiled: the parser has no network or file code.
setlocal
set VSDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
if errorlevel 1 goto novc

cd /d "%~dp0..\.."
python tools\unify_encoding.py >nul
if not exist build\proto-test mkdir build\proto-test
cd build\proto-test

cl /nologo /W3 /O2 /arch:IA32 /utf-8 /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /I "..\..\tablet\src" ^
   "..\..\tablet\src\proto.cpp" "..\..\tools\proto_test\proto_test.cpp" ^
   /link /out:proto_test.exe
if errorlevel 1 goto buildfail

proto_test.exe
if not %errorlevel%==0 goto testfail
goto done

:novc
echo vcvarsall.bat not found
exit /b 1
:buildfail
echo proto_test build failed
exit /b 1
:testfail
echo proto_test FAILED
exit /b 1
:done
endlocal
