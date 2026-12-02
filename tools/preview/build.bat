@echo off
rem Build the AmityLink screen preview (Windows x64).
rem Shared drawing code lives in tablet\src\render.cpp and is compiled here as is,
rem so layout errors show up long before Windows 95 or the tablet is involved.
setlocal
set VSDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x64 >nul
if errorlevel 1 goto novc

cd /d "%~dp0..\.."
rem Editors on Windows may save these sources as CP1251; the compiler reads UTF-8.
python tools\unify_encoding.py >nul
if not exist build\preview mkdir build\preview
cd build\preview

cl /nologo /W3 /O2 /EHsc /utf-8 /D_CRT_SECURE_NO_WARNINGS /DAMITY_DEBUG ^
   /I "..\..\tablet\src" ^
   "..\..\tablet\src\render.cpp" "..\..\tablet\src\bmp_text.cpp" ^
   "..\..\tablet\src\notes.cpp" "..\..\tablet\src\store.cpp" ^
   "..\..\tools\preview\preview.cpp" ^
   /link user32.lib gdi32.lib advapi32.lib /out:preview.exe
if errorlevel 1 goto buildfail

preview.exe
if not %errorlevel%==0 goto runfail
goto done

:novc
echo vcvarsall.bat not found
exit /b 1
:buildfail
echo build failed
exit /b 1
:runfail
echo preview.exe failed
exit /b 1
:done
endlocal
