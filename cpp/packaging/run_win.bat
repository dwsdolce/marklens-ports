@echo off
setlocal
REM Run the C++ port from the current source, building first if needed.
REM
REM   cpp\packaging\run_win.bat [document.md] [args...]
REM
REM This is the tool for iterating on the code: it always runs what is in the
REM working tree, never anything under dist\. Use packaging\build_win.bat when
REM you want the packaged artefact instead.

cd /d "%~dp0\.."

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

set "EXE="
for %%c in ("build\Release\marklens-cpp.exe" "build\marklens-cpp.exe") do (
    if not defined EXE if exist "%%~c" set "EXE=%%~c"
)
if not defined EXE (
    echo Built, but no executable found under build\
    exit /b 1
)

REM A development build has no Qt beside it, so it exits silently with no window
REM and no error unless the DLLs are reachable. Ask CMake which Qt it used:
REM Qt6_DIR is <kit>\lib\cmake\Qt6, putting bin\ three levels up.
where windeployqt.exe >nul 2>&1
if errorlevel 1 (
    for /f "tokens=2 delims==" %%d in ('findstr /b "Qt6_DIR:PATH=" "build\CMakeCache.txt" 2^>nul') do (
        for %%a in ("%%~dpd.") do for %%b in ("%%~dpa.") do for %%g in ("%%~dpb.") do (
            if exist "%%~fg\bin\Qt6Core.dll" set "PATH=%%~fg\bin;%PATH%"
        )
    )
)

echo Running %EXE%
"%EXE%" %*
exit /b %errorlevel%
