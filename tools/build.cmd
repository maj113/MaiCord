@echo off
rem The build: tools\build.cpp with the rules in rules\. AGENTS.md lists its options (-Test or --test, and so on). The
rem tool of the tree, else the last one any checkout compiled, finds Visual Studio, the SDK and the toolchain, takes the
rem build directory's lock and compiles or takes from its cache the tool of this checkout. Without a tool, or without
rem the pinned toolchain (exit code 100), this script fetches the toolchain of tools\llvm_toolchain.json into
rem %LOCALAPPDATA%\MaiCord-toolchain\TAG (curl and tar, the SHA-256 checked) and compiles the tool.
setlocal
for %%i in ("%~dp0..") do set "checkout=%%~fi"
set "cache=%LOCALAPPDATA%\MaiCord-toolchain"
set "tool=%checkout%\..\MaiCord-build\Release\tree\launcher.exe"
if not exist "%tool%" set "tool=%cache%\build-tool\launcher.exe"
if not exist "%tool%" goto fetch
"%tool%" --checkout "%checkout%" %*
if not errorlevel 100 exit /b %errorlevel%
:fetch
for %%f in (repository tag asset sha256) do (
    for /f "tokens=2 delims=:, " %%v in ('findstr /c:"\"%%f\"" "%~dp0llvm_toolchain.json"') do (
        if not defined %%f set "%%f=%%~v"
    )
)
set "bin=%cache%\%tag%\bin"
if defined MAICORD_LLVM_BIN set "bin=%MAICORD_LLVM_BIN%"
set "staging=%cache%\%tag%.download"
if not exist "%bin%\clang-cl.exe" (
    echo build: fetching the pinned LLVM toolchain %tag%
    rd /s /q "%staging%" 2>nul
    md "%staging%\toolchain" || exit /b 1
    "%SystemRoot%\System32\curl.exe" -fsSL -o "%staging%\%asset%" "https://github.com/%repository%/releases/download/%tag%/%asset%" || exit /b 1
    certutil -hashfile "%staging%\%asset%" SHA256 | findstr /i /x "%sha256%" >nul || (
        echo build: %asset% does not have the pinned SHA-256 %sha256%
        exit /b 1
    )
    "%SystemRoot%\System32\tar.exe" -xf "%staging%\%asset%" -C "%staging%\toolchain" || exit /b 1
    move "%staging%\toolchain" "%cache%\%tag%" >nul || exit /b 1
    rd /s /q "%staging%"
)
rem The build's drivers are clang-cl.exe under the names that select their modes: clang.exe and clang++.exe (GNU style),
rem llvm-ar.exe (llvm-lib.exe), and ld.lld.exe (lld-link.exe: the release carries lld once).
set "links=clang:clang-cl clang++:clang-cl llvm-ar:llvm-lib ld.lld:lld-link"
for %%n in (%links%) do for /f "tokens=1,2 delims=:" %%a in ("%%n") do (
    if not exist "%bin%\%%a.exe" mklink /h "%bin%\%%a.exe" "%bin%\%%b.exe" >nul
)
md "%cache%\build-tool" 2>nul
rem A toolchain that ships the build tool (a Zap release's bin\zap-build.exe) is the launcher: it hands the run to
rem this checkout's tool when that is another source, and compiles nothing when it is the same.
if not exist "%bin%\zap-build.exe" goto compile
copy /y "%bin%\zap-build.exe" "%cache%\build-tool\launcher.exe" >nul || exit /b 1
goto run
:compile
rem The first compile, with the options of build.cpp's run_checkout_tool: that tool compiles its cached successor.
"%bin%\clang.exe" -Oz -std=c++23 -nostdinc -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector ^
    -mno-stack-arg-probe -fno-vectorize -fno-slp-vectorize -fno-unroll-loops -Wall -Wextra -I "%checkout%\include" ^
    -fuse-ld=lld -nostdlib -Wl,/entry:start,/subsystem:console,ntdll.lib,kernel32.lib ^
    -o "%cache%\build-tool\launcher.exe" "%~dp0build.cpp" || exit /b 1
:run
"%cache%\build-tool\launcher.exe" --checkout "%checkout%" %*
exit /b %errorlevel%
