@echo off
setlocal
REM Run the C++ port's tests against the current source, building first if
REM needed.
REM
REM   cpp\packaging\test_win.bat [ctest args...]
REM
REM This is the tool for testing while working: it always tests what is in the
REM working tree, never anything under dist\. Anything you pass is handed to
REM ctest, so `packaging\test_win.bat -R core` selects a single test.
REM
REM It exists for the same reason run_win.bat does. Visual Studio is a
REM multi-config generator: one build\ tree holds every configuration, so both
REM the build and the test have to name one. Forgetting -C does not fail
REM usefully - ctest reports "no tests were found" and exits, which reads like
REM a broken checkout rather than a missing flag.

cd /d "%~dp0\.."

where cmake >nul 2>&1
if errorlevel 1 (
    echo cmake is not on PATH. Run packaging\setup.bat first.
    exit /b 1
)

REM Configure on first use, and again when the compiler build\ was configured
REM with has gone. A Visual Studio update installs MSVC in a new versioned
REM folder and deletes the old one, but build\ keeps the full path to the old
REM cl.exe, so the next reconfigure - after any commit, since .git\logs\HEAD is
REM one of its inputs - fails with "is not a full path to an existing compiler
REM tool". Removing the cache and CMakeFiles\ makes CMake look for the compiler
REM again; `cmake --fresh` does the same but needs CMake 3.24, and the project
REM asks 3.19. The space after COMPILER in the pattern matches only the line
REM naming the compiler, not its neighbours such as CMAKE_CXX_COMPILER_ID.
set "CONFIGURE="
if not exist "build\CMakeCache.txt" set "CONFIGURE=Configuring build\ ..."
if not defined CONFIGURE for /d %%v in ("build\CMakeFiles\*") do (
    for %%f in ("%%~v\CMakeCXXCompiler.cmake" "%%~v\CMakeCCompiler.cmake") do (
        if exist "%%~f" for /f usebackq^ tokens^=2^ delims^=^" %%p in (`findstr /b /r /c:"set(CMAKE_CX*_COMPILER " "%%~f"`) do (
            if not exist "%%~p" set "CONFIGURE=The compiler build\ was configured with is gone; reconfiguring ..."
        )
    )
)
if defined CONFIGURE (
    echo %CONFIGURE%
    if exist "build\CMakeCache.txt" del /q "build\CMakeCache.txt"
    if exist "build\CMakeFiles" rmdir /s /q "build\CMakeFiles"
    cmake -B build || exit /b 1
)

echo Building ...
cmake --build build --config Release || exit /b 1

echo Testing ...
ctest --test-dir build --output-on-failure -C Release %*
exit /b %errorlevel%
