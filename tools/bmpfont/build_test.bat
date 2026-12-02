@echo off
rem Build and run the bitmap-text renderer test (no images needed).
rem Verifies bmp_text_render/bmp_text_width against the reference glyphs
rem produced from the same BDF parse as tablet\src\bitmap_font.h.
setlocal
set VSDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
if errorlevel 1 goto novc

cd /d "%~dp0"
if not exist build mkdir build
cd build

cl /nologo /W3 /O2 /EHsc /utf-8 /D_CRT_SECURE_NO_WARNINGS ^
   /I "..\..\..\tablet\src" /I "." ^
   "..\test_bmp_text.cpp" "..\..\..\tablet\src\bmp_text.cpp" ^
   /link /out:test_bmp_text.exe
if errorlevel 1 goto buildfail

test_bmp_text.exe
if errorlevel 1 goto runfail
goto done

:novc
echo vcvarsall.bat not found
exit /b 1
:buildfail
echo build failed
exit /b 1
:runfail
echo test failed
exit /b 1
:done
endlocal
