@echo off
rem ClipVault - build script for Windows (cmd.exe)
rem
rem   build.bat                configure if needed, build Release, run the tests
rem   build.bat Debug          the same, in the Debug configuration
rem   build.bat /clean         drop build\ first, then do a full build
rem   build.bat /notest        skip ctest
rem   build.bat /run           start the app when the build succeeded
rem
rem Needs: Visual Studio 2022 with "Desktop development with C++", CMake 3.14+,
rem        and git once, only to fetch CUI into vendor\CUI.
rem Set CUI_REPO to fetch CUI from a fork, a mirror or an offline copy.

setlocal EnableExtensions
rem shift also moves %0, so the script's own folder has to be captured before
rem any argument is consumed - %~dp0 would silently become the bare drive after
rem the first shift.
set "ROOT=%~dp0"
cd /d "%ROOT%"

rem ProgramFiles(x86) cannot be expanded inside a parenthesised block - the )
rem in the name would close the block - so it is resolved here, up front.
set "PF86=%ProgramFiles(x86)%"

set "CFG=Release"
set "CLEAN="
set "NOTEST="
set "RUN="

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="Debug"   ( set "CFG=Debug"   & shift & goto parse )
if /i "%~1"=="Release" ( set "CFG=Release" & shift & goto parse )
if /i "%~1"=="/clean"  ( set "CLEAN=1"     & shift & goto parse )
if /i "%~1"=="/notest" ( set "NOTEST=1"    & shift & goto parse )
if /i "%~1"=="/run"    ( set "RUN=1"       & shift & goto parse )
if /i "%~1"=="/?" goto usage
if /i "%~1"=="-h" goto usage
if /i "%~1"=="--help" goto usage
echo Unknown option: %~1
goto usage
:parsed

rem ---------------------------------------------------------------- cmake ----
where cmake >nul 2>&1
if errorlevel 1 (
    if exist "%ProgramFiles%\CMake\bin\cmake.exe" (
        set "PATH=%ProgramFiles%\CMake\bin;%PATH%"
    ) else if exist "%PF86%\CMake\bin\cmake.exe" (
        set "PATH=%PF86%\CMake\bin;%PATH%"
    ) else (
        echo [error] cmake is not on PATH.
        echo         Install CMake 3.14 or newer, or run this script from the
        echo         x64 Native Tools Command Prompt for VS 2022.
        goto fail
    )
)

rem ----------------------------------------------------------------- CUI ----
rem CUI is not committed; it is cloned next to the build. Keep the proxy
rem variables alive for this step, they may be how the network is reached.
rem Set CUI_REPO to clone from a fork, a mirror or an offline copy instead.
if not defined CUI_REPO set "CUI_REPO=https://github.com/yappologistic/CUI.git"
if exist "vendor\CUI\CMakeLists.txt" goto have_cui
echo == fetching CUI into vendor\CUI ==
echo    from %CUI_REPO%
where git >nul 2>&1
if errorlevel 1 (
    echo [error] vendor\CUI is missing and git is not on PATH.
    echo         Clone %CUI_REPO% into vendor\CUI by hand, or install git
    echo         and run this script again.
    goto fail
)
if not exist vendor mkdir vendor
git clone --depth 1 "%CUI_REPO%" vendor\CUI
if errorlevel 1 (
    if exist "vendor\CUI" rmdir /s /q "vendor\CUI"
    echo [error] git clone failed. Check the network or the proxy, then retry.
    goto fail
)
:have_cui

rem --------------------------------------------------------------- proxy -----
rem MSBuild reads the environment as UTF-16 keys and dies with MSB6001 when it
rem gets HTTP_PROXY and http_proxy at the same time, which is exactly what a
rem POSIX shell exports. Windows variable names are case-insensitive, so one
rem clear per name covers both spellings. Do it after the clone above: the
rem clone may well need them.
set "HTTP_PROXY="
set "HTTPS_PROXY="
set "ALL_PROXY="
set "NO_PROXY="

rem --------------------------------------------------------------- clean -----
if not defined CLEAN goto configure
if not exist build goto configure
echo == removing build\ ==
rmdir /s /q build
if exist build (
    echo [error] build\ is still there - something holds a file in it
    echo         ^(run ClipVault, or close the folder in Explorer^) and retry.
    goto fail
)

rem ----------------------------------------------------------- configure -----
:configure
set "NEED_CFG=1"
if not exist "build\CMakeCache.txt" goto do_configure
findstr /i /c:"CMAKE_GENERATOR:INTERNAL=Visual Studio 17 2022" "build\CMakeCache.txt" >nul 2>&1
if errorlevel 1 (
    echo == build\ was made by another generator, starting it over ==
    rmdir /s /q build
) else (
    set "NEED_CFG="
)

:do_configure
if not defined NEED_CFG goto build
echo == configuring (Visual Studio 17 2022, x64) ==
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
if errorlevel 1 goto cfg_failed

rem --------------------------------------------------------------- build -----
:build
echo == building %CFG% ==
cmake --build build --config %CFG% --parallel
if errorlevel 1 goto build_failed

rem --------------------------------------------------------------- tests -----
if defined NOTEST goto report
echo == running the tests ==
pushd build
ctest -C %CFG% --output-on-failure
set "RC=%ERRORLEVEL%"
popd
if not "%RC%"=="0" goto test_failed

rem -------------------------------------------------------------- report -----
:report
set "EXE=build\%CFG%\ClipVault.exe"
if not exist "%EXE%" (
    echo [error] %EXE% was not produced. Look at the build output above.
    goto fail
)
for %%F in ("%EXE%") do set "BYTES=%%~zF"
echo.
echo   ok: %EXE%  ^(%BYTES% bytes^)

if not defined RUN goto done
echo == starting %EXE% ==
rem Start-Process goes through ShellExecute, so the app gets its own handles.
rem With "start" instead, the window would inherit this script's stdout, and
rem anything reading the build output through a pipe would wait for the
rem window to be closed before it saw the end of the build.
set "EXE_ABS=%ROOT%build\%CFG%\ClipVault.exe"
powershell -NoProfile -NonInteractive -Command "Start-Process -FilePath '%EXE_ABS%'"

:done
endlocal
exit /b 0

rem -------------------------------------------------------------- errors -----
:cfg_failed
echo.
echo [error] cmake could not configure the project.
echo         Expected: Visual Studio 2022 with "Desktop development with C++",
echo         and a complete CUI checkout in vendor\CUI.
endlocal
exit /b 1

:build_failed
echo.
echo [error] the build failed - the compiler errors are above.
endlocal
exit /b 1

:test_failed
echo.
echo [error] %RC% test failure^(s^).
endlocal
exit /b 1

:fail
endlocal
exit /b 1

:usage
echo Usage: build.bat [Debug^|Release] [/clean] [/notest] [/run]
echo.
echo   Debug     build the Debug configuration instead of Release
echo   /clean    delete build\ and configure from scratch
echo   /notest   skip the store tests
echo   /run      start the app once it built
exit /b 2
