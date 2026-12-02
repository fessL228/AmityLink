@echo off
rem AmityLink Win95 launcher: Visual C++ 6.0 command line build.
rem Target: Windows 95 / AMD Am5x86, ANSI API only, no Winsock, no SSE.
rem Sources are ASCII only (no codepage conversion needed).
rem
rem Output: build\launcher\AMITY.EXE (the loader) plus test stubs
rem         build\launcher\stub_ready.exe / stub_crash.exe / stub_hang.exe.
rem
rem Run from a VC6 command prompt, or set VC6_VCVARS to VCVARS32.BAT.
rem The toolchain at %TEMP%\opencode\amity-vc6-sp3\VC98 is used when found.
rem
rem Optional: set AMITY_PUBKEY_H to a generated header
rem (tools/update_package.py public-header) to compile in the real key.
rem The header is copied build-locally into build\launcher\pubkey and is used
rem only by this build; the tracked placeholder pubkey\amity_update_public_key.h
rem is never modified, so a later plain build always uses the placeholder.
setlocal
cd /d "%~dp0..\.."

if defined VC6_VCVARS (
    if not exist "%VC6_VCVARS%" goto novc
    call "%VC6_VCVARS%" >nul
    if errorlevel 1 goto novc
)
call :check_compiler
if not errorlevel 1 goto compile
if exist "%TEMP%\opencode\amity-vc6-sp3\VC98\BIN\cl.exe" goto manualvc
goto installedvc

:manualvc
rem The amity-vc6-sp3 copy ships a placeholder VCVARS32.BAT, so the
rem environment is set up directly from its layout.
set "VC6ROOT=%TEMP%\opencode\amity-vc6-sp3\VC98"
set "PATH=%VC6ROOT%\BIN;%PATH%"
set "INCLUDE=%VC6ROOT%\INCLUDE"
set "LIB=%VC6ROOT%\LIB"
call :check_compiler
if not errorlevel 1 goto compile

:installedvc
if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\VC98\Bin\VCVARS32.BAT" (
    call "%ProgramFiles(x86)%\Microsoft Visual Studio\VC98\Bin\VCVARS32.BAT" >nul
) else if exist "%ProgramFiles%\Microsoft Visual Studio\VC98\Bin\VCVARS32.BAT" (
    call "%ProgramFiles%\Microsoft Visual Studio\VC98\Bin\VCVARS32.BAT" >nul
)
call :check_compiler
if errorlevel 1 goto novc

:compile
rem Build-local public key override. AMITY_PUBKEY_H is copied into
rem build\launcher\pubkey\amity_update_public_key.h and that directory is the
rem only public-key include for this build: the tracked placeholder
rem tablet\launcher\pubkey\amity_update_public_key.h is never overwritten.
rem A build without AMITY_PUBKEY_H always compiles the checked-in placeholder.
set PUBKEY_INC=/I "pubkey"
if defined AMITY_PUBKEY_H (
    if not exist "%AMITY_PUBKEY_H%" goto nokey
    if not exist build\launcher mkdir build\launcher
    if not exist build\launcher\pubkey mkdir build\launcher\pubkey
    copy /y "%AMITY_PUBKEY_H%" "build\launcher\pubkey\amity_update_public_key.h" >nul
    if errorlevel 1 goto fail
    echo launcher: using public key header "%AMITY_PUBKEY_H%" ^(build-local^)
    set PUBKEY_INC=/I "..\..\build\launcher\pubkey"
) else (
    echo launcher: using placeholder public key pubkey\amity_update_public_key.h
)
if not exist build\launcher mkdir build\launcher
cd tablet\launcher
set INC=/I "." /I "third_party\ed25519" /I "third_party\sha256" %PUBKEY_INC%
set OBJDIR=/Fo..\..\build\launcher\
set COMMON=/nologo /ML /O1 /W3 /DWIN32_LEAN_AND_MEAN %OBJDIR% %INC%

cl %COMMON% main.c amu.c state.c third_party\sha256\amy_sha256.c ^
   third_party\ed25519\verify.c third_party\ed25519\ge.c third_party\ed25519\fe.c ^
   third_party\ed25519\sc.c third_party\ed25519\sha512.c ^
   /link user32.lib kernel32.lib /subsystem:windows /out:..\..\build\launcher\AMITY.EXE
if errorlevel 1 goto fail

cl %COMMON% test\ready_stub.c /DSTUB_MODE_READY ^
   /link user32.lib kernel32.lib /subsystem:windows /out:..\..\build\launcher\stub_ready.exe
if errorlevel 1 goto fail
cl %COMMON% test\ready_stub.c /DSTUB_MODE_CRASH ^
   /link user32.lib kernel32.lib /subsystem:windows /out:..\..\build\launcher\stub_crash.exe
if errorlevel 1 goto fail
cl %COMMON% test\ready_stub.c /DSTUB_MODE_HANG ^
   /link user32.lib kernel32.lib /subsystem:windows /out:..\..\build\launcher\stub_hang.exe
if errorlevel 1 goto fail

cl %COMMON% test\sha256_selftest.c third_party\sha256\amy_sha256.c ^
   /link /subsystem:console /out:..\..\build\launcher\sha256_selftest.exe
if errorlevel 1 goto fail

echo launcher built: build\launcher\AMITY.EXE (+ test stubs + sha256_selftest.exe)
goto done

:nokey
echo AMITY_PUBKEY_H set but file not found: "%AMITY_PUBKEY_H%"
exit /b 1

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
