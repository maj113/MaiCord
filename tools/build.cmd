@echo off
rem The build: the build tool zap-build of the Zap toolchain pinned in tools\llvm_toolchain.json, with the rules in
rem rules\. AGENTS.md lists its options (-Test or --test, and so on). The tool finds Visual Studio, the SDK and the
rem toolchain and takes the build directory's lock. This script fetches the pinned toolchain into
rem %LOCALAPPDATA%\MaiCord-toolchain\TAG when it is missing (curl and tar, the SHA-256 checked). The release zip
rem carries each image once; the script adds the names the Linux and Android builds run as hard links: clang++.exe
rem (clang.exe) and ld.lld.exe (lld-link.exe). MAICORD_LLVM_BIN (or -LlvmBin DIR) names another LLVM; one that ships
rem zap-build.exe (a Zap toolchain) also supplies the tool.
setlocal
for %%i in ("%~dp0..") do set "checkout=%%~fi"
set "cache=%LOCALAPPDATA%\MaiCord-toolchain"
set "next="
for %%a in (%*) do (
    if defined next set "MAICORD_LLVM_BIN=%%~fa"
    set "next="
    if /i "%%~a"=="-LlvmBin" set "next=1"
    if /i "%%~a"=="--llvm-bin" set "next=1"
)
rem An llvm-pe release in MAICORD_LLVM_BIN (it has llvm-lib.exe) ships clang-cl.exe, llvm-lib.exe and lld-link.exe of
rem MSVC-style options; the build's drivers are those under the names that select their modes: clang.exe and
rem clang++.exe (GNU style), llvm-ar.exe (llvm-lib.exe), and ld.lld.exe (lld-link.exe: the release carries lld once).
if not defined MAICORD_LLVM_BIN goto pin
if not exist "%MAICORD_LLVM_BIN%\llvm-lib.exe" goto own
set "links=clang:clang-cl clang++:clang-cl llvm-ar:llvm-lib ld.lld:lld-link"
for %%n in (%links%) do for /f "tokens=1,2 delims=:" %%a in ("%%n") do (
    if not exist "%MAICORD_LLVM_BIN%\%%a.exe" mklink /h "%MAICORD_LLVM_BIN%\%%a.exe" "%MAICORD_LLVM_BIN%\%%b.exe" >nul
)
:own
set "bin=%MAICORD_LLVM_BIN%"
if exist "%bin%\zap-build.exe" goto run
:pin
rem Clear the names first: an environment variable such as a workflow's TAG would otherwise take the pin's place.
for %%f in (repository tag asset sha256) do set "%%f="
for %%f in (repository tag asset sha256) do (
    for /f "tokens=2 delims=:, " %%v in ('findstr /c:"\"%%f\"" "%~dp0llvm_toolchain.json"') do (
        if not defined %%f set "%%f=%%~v"
    )
)
set "bin=%cache%\%tag%\bin"
set "staging=%cache%\%tag%.download"
if not exist "%bin%\zap-build.exe" (
    echo build: fetching the pinned LLVM toolchain %tag%
    rd /s /q "%staging%" 2>nul
    md "%staging%\toolchain" || exit /b 1
    "%SystemRoot%\System32\curl.exe" -fsSL -o "%staging%\%asset%" "https://github.com/%repository%/releases/download/%tag%/%asset%" || exit /b 1
    certutil -hashfile "%staging%\%asset%" SHA256 | findstr /i /x "%sha256%" >nul || (
        echo build: %asset% does not have the pinned SHA-256 %sha256%
        exit /b 1
    )
    "%SystemRoot%\System32\tar.exe" -xf "%staging%\%asset%" -C "%staging%\toolchain" || exit /b 1
    for %%n in (clang++:clang ld.lld:lld-link) do for /f "tokens=1,2 delims=:" %%a in ("%%n") do (
        if not exist "%staging%\toolchain\bin\%%a.exe" (
            mklink /h "%staging%\toolchain\bin\%%a.exe" "%staging%\toolchain\bin\%%b.exe" >nul || exit /b 1
        )
    )
    move "%staging%\toolchain" "%cache%\%tag%" >nul || exit /b 1
    rd /s /q "%staging%"
)
:run
"%bin%\zap-build.exe" --checkout "%checkout%" --pin "%~dp0llvm_toolchain.json" %*
if errorlevel 100 if not errorlevel 101 echo build: no Visual Studio C++ toolset, Windows SDK or LLVM toolchain found
exit /b %errorlevel%
