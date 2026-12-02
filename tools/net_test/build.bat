@echo off
rem Build and run the AmityLink receive-buffer test (Windows x86, MSVC 14.44).
rem net.cpp is pulled in by #include; only the stubs and the test itself
rem are compiled here. Winsock functions are referenced but never called,
rem so wsock32.lib satisfies the linker.
setlocal
set VSDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
if errorlevel 1 goto novc

cd /d "%~dp0..\.."
python tools\unify_encoding.py >nul
if not exist build\net-test mkdir build\net-test
cd build\net-test

cl /nologo /W3 /O2 /arch:IA32 /utf-8 /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /I "..\..\tablet\src" ^
   "..\..\tools\net_test\net_test.cpp" ^
   /link wsock32.lib /out:net_test.exe
if errorlevel 1 goto buildfail

net_test.exe
if not %errorlevel%==0 goto testfail
goto done

:novc
echo vcvarsall.bat not found
exit /b 1
:buildfail
echo net_test build failed
exit /b 1
:testfail
echo net_test FAILED
exit /b 1
:done
endlocal
