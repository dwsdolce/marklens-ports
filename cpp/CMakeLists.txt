cmake_minimum_required(VERSION 3.19)

# Single-config generators (Makefiles, Ninja) need a build type; multi-config
# ones (Visual Studio, Xcode) choose it at build time with --config and warn
# that a CMAKE_BUILD_TYPE went unused. Defaulting it here rather than passing
# it from the build scripts keeps that warning out of every Windows build.
get_property(_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _multi_config AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
# C as well as C++: md4c is a C library, and when it is not installed on the
# system this build compiles its sources directly (see below).
project(marklens VERSION 0.1.0 LANGUAGES CXX C)

# The four-part version. The packaging scripts pass it in from
# tools/gen_version_build.py; anything else asks git for the same number, so a
# plain `cmake -B build` reports what the packaged build would rather than 0.
#
# Deliberately not a cache variable. Cached, the first configure would win and
# the reported build number would stay behind every commit made since, which is
# exactly the confusion this replaces. -D still overrides, because that defines
# the variable before this runs.
# A tree configured before this stopped being a cache variable still holds its
# first answer, and a cache entry counts as defined - so without this the build
# number would stay frozen at whatever that configure saw. The old entry is
# recognisable by the help string it was created with; a -D on the command line
# gets a different one and survives, as it should.
get_property(_marklens_help CACHE MARKLENS_FULL_VERSION PROPERTY HELPSTRING)
if(_marklens_help STREQUAL "Four-part version stamped into the Windows executable resource")
    unset(MARKLENS_FULL_VERSION CACHE)
endif()

if(NOT DEFINED MARKLENS_FULL_VERSION)
    set(_marklens_build 0)
    find_package(Git QUIET)
    if(GIT_FOUND)
        # Where .git actually is, and which branch, so the right files can be
        # watched below. A worktree or submodule puts .git elsewhere.
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" rev-parse --absolute-git-dir
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE _marklens_git_dir
            OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET
        )
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" rev-parse --abbrev-ref HEAD
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE _marklens_branch
            OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET
        )
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" rev-list --count HEAD
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE _marklens_count
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _marklens_git_rc
        )
        if(_marklens_git_rc EQUAL 0 AND _marklens_count)
            set(_marklens_build "${_marklens_count}")
        endif()
    endif()
    set(MARKLENS_FULL_VERSION "${PROJECT_VERSION}.${_marklens_build}")

    # The number above is fixed at configure time, and nothing would re-run
    # configure after a commit - so the build kept reporting whatever count the
    # last configure saw. Watching the right files fixes that for every build,
    # not just the ones that happen to reconfigure.
    #
    # NOT .git/HEAD: that names the current branch and is untouched by
    # committing. The reflog and the branch ref are what actually move.
    foreach(_git_witness "logs/HEAD" "refs/heads/${_marklens_branch}")
        if(EXISTS "${_marklens_git_dir}/${_git_witness}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                         "${_marklens_git_dir}/${_git_witness}")
        endif()
    endforeach()
endif()
message(STATUS "Marklens version ${MARKLENS_FULL_VERSION}")

# The last component is the build number - the git commit count that
# tools/gen_version_build.py stamps. Split back out so the About box can
# render "0.1.0 (4)", the same way the other two ports do.
string(REGEX REPLACE "\\.[^.]*$" "" MARKLENS_BASE_VERSION "${MARKLENS_FULL_VERSION}")
string(REGEX REPLACE "^.*\\." "" MARKLENS_BUILD "${MARKLENS_FULL_VERSION}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# --- find the dependencies where they normally land -------------------------
# Configuring should work from a clean checkout with Qt and md4c installed in
# their usual places, without the caller exporting anything first. An explicit
# CMAKE_PREFIX_PATH, QTDIR or MD4C_ROOT always wins over what is guessed here.
#
# A Qt from a package manager - Homebrew, apt - lands where the default search
# already looks. A Qt from the online installer does not, on any platform: it
# unpacks a versioned tree of its own, under C:/Qt on Windows and ~/Qt
# elsewhere. Those are searched here so that neither case needs an exported
# CMAKE_PREFIX_PATH.
if(NOT CMAKE_PREFIX_PATH AND NOT DEFINED ENV{CMAKE_PREFIX_PATH})
    set(_qt_hint "$ENV{QTDIR}")
    if(NOT _qt_hint)
        # <root>/<version>/<kit>, newest version first, and only a kit that
        # actually carries WebEngine - a separate, optional download whose
        # absence is the whole reason this checks rather than assumes.
        if(WIN32)
            file(GLOB _qt_kits "C:/Qt/*/msvc*_64" "C:/Qt/*/mingw*_64")
        elseif(APPLE)
            file(GLOB _qt_kits "$ENV{HOME}/Qt/*/macos" "/opt/Qt/*/macos")
        else()
            file(GLOB _qt_kits "$ENV{HOME}/Qt/*/gcc_64" "/opt/Qt/*/gcc_64")
        endif()
        list(SORT _qt_kits COMPARE NATURAL ORDER DESCENDING)
        foreach(_kit IN LISTS _qt_kits)
            if(EXISTS "${_kit}/lib/cmake/Qt6WebEngineWidgets")
                set(_qt_hint "${_kit}")
                break()
            endif()
        endforeach()
    endif()
    if(_qt_hint)
        message(STATUS "Found Qt: ${_qt_hint}")
        list(APPEND CMAKE_PREFIX_PATH "${_qt_hint}")
    endif()
endif()

# Svg is here for the toolbar glyphs: QIcon renders an .svg only when the qsvg
# image-format plugin is present, and linking the module is what gets that
# plugin deployed into the bundle. Without it the toolbar comes out blank.
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Svg WebEngineWidgets WebEngineCore Test)
qt_standard_project_setup()

# --- md4c ------------------------------------------------------------------
# Two ways to get it, in order of preference.
#
# 1. Installed on the system. Homebrew and the Linux distributions put it where
#    the default search already looks, so this is the normal path there.
# 2. Compiled from the sources packaging/setup clones into third_party/md4c.
#    Windows has no md4c package, so this is the normal path there.
#
# Its own CMakeLists is deliberately not used for (2). It hardcodes the static
# MSVC runtime -- it strips /MD and appends /MT, so a command-line override
# cannot win -- which mixes CRTs with everything else in the executable. That
# earns a LNK4098 warning and risks memory allocated by one runtime being freed
# by the other. Three C files are not worth that, so they are compiled here
# with the same settings as the rest of the build.
set(MD4C_HINT_DIRS
    ${MD4C_ROOT}
    $ENV{MD4C_ROOT}
    /opt/homebrew/opt/md4c
    /usr/local
    C:/vcpkg/installed/x64-windows
)
list(TRANSFORM MD4C_HINT_DIRS APPEND "/include" OUTPUT_VARIABLE MD4C_INCLUDE_HINTS)
list(TRANSFORM MD4C_HINT_DIRS APPEND "/lib" OUTPUT_VARIABLE MD4C_LIB_HINTS)

# find_path and find_library cache their results, and never re-search once a
# cache entry is set. A tree configured before md4c moved therefore keeps
# pointing at the prefix the old packaging/setup installed into, and fails at
# link time with LNK1181 on a .lib that is no longer there. Drop any cached
# answer that no longer exists so the search below runs again, rather than
# making everyone delete their build directory.
foreach(_md4c_var MD4C_INCLUDE_DIR MD4C_LIB MD4C_HTML_LIB)
    if(${_md4c_var} AND NOT EXISTS "${${_md4c_var}}")
        message(STATUS "Discarding stale ${_md4c_var}: ${${_md4c_var}}")
        unset(${_md4c_var} CACHE)
    endif()
endforeach()

find_path(MD4C_INCLUDE_DIR md4c-html.h HINTS ${MD4C_INCLUDE_HINTS})
find_library(MD4C_LIB md4c HINTS ${MD4C_LIB_HINTS})
find_library(MD4C_HTML_LIB md4c-html HINTS ${MD4C_LIB_HINTS})

add_library(marklens_md4c INTERFACE)

set(MD4C_VENDORED "${CMAKE_CURRENT_SOURCE_DIR}/third_party/md4c")

if(MD4C_INCLUDE_DIR AND MD4C_LIB AND MD4C_HTML_LIB)
    message(STATUS "Found md4c: ${MD4C_LIB}")
    target_include_directories(marklens_md4c INTERFACE ${MD4C_INCLUDE_DIR})
    target_link_libraries(marklens_md4c INTERFACE ${MD4C_HTML_LIB} ${MD4C_LIB})
elseif(EXISTS "${MD4C_VENDORED}/src/md4c-html.h")
    message(STATUS "Using md4c sources: ${MD4C_VENDORED}")
    add_library(md4c_vendored STATIC
        "${MD4C_VENDORED}/src/md4c.c"
        "${MD4C_VENDORED}/src/md4c-html.c"
        "${MD4C_VENDORED}/src/entity.c"
    )
    target_include_directories(md4c_vendored PUBLIC "${MD4C_VENDORED}/src")
    target_link_libraries(marklens_md4c INTERFACE md4c_vendored)
else()
    message(FATAL_ERROR
        "md4c not found. Run packaging/setup, which fetches it into "
        "third_party/, or install it yourself and set MD4C_ROOT.")
endif()

# Absolute path to ../shared, baked in as the fallback for development
# builds; see assets::sharedDir(), which prefers a copy beside the binary.
get_filename_component(SHARED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shared" ABSOLUTE)

# --- core: renderer + links + assets, shared by app and tests --------------
add_library(marklens_core STATIC
    src/renderer.cpp
    src/links.cpp
    src/assets.cpp
    src/titles.cpp
    src/settings.cpp
)
target_include_directories(marklens_core PUBLIC src)
target_link_libraries(marklens_core PUBLIC Qt6::Core marklens_md4c)
target_compile_definitions(marklens_core PUBLIC
    MARKLENS_SHARED_DIR="${SHARED_DIR}"
    MARKLENS_VERSION="${MARKLENS_BASE_VERSION}"
    MARKLENS_BUILD="${MARKLENS_BUILD}"
    # The name shown in the title bar. Not MARKLENS_APP_NAME, which is the
    # executable/bundle name and is lowercased off macOS.
    MARKLENS_DISPLAY_NAME="Marklens C++"
)

# --- GUI: window + page, shared by the app and the nav test ----------------
add_library(marklens_gui STATIC src/mainwindow.cpp src/page.cpp)
set_target_properties(marklens_gui PROPERTIES AUTOMOC ON)
target_link_libraries(marklens_gui PUBLIC
    marklens_core Qt6::Widgets Qt6::Svg Qt6::WebEngineWidgets Qt6::WebEngineCore
)

# The three ports install side by side by design, so the shipped name says
# which one this is. On macOS that name is also the bundle: "Marklens C++.app".
if(APPLE)
    set(MARKLENS_APP_NAME "Marklens C++")
else()
    set(MARKLENS_APP_NAME "marklens-cpp")
endif()

# On macOS, build a .app bundle so it carries an icon and a proper app-menu
# name. The .icns is copied into the bundle's Resources.
set(APP_ICON "${SHARED_DIR}/icon-cpp.icns")
set_source_files_properties("${APP_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

qt_add_executable(marklens MACOSX_BUNDLE src/main.cpp "${APP_ICON}")
target_link_libraries(marklens PRIVATE marklens_gui)
set_target_properties(marklens PROPERTIES
    OUTPUT_NAME "${MARKLENS_APP_NAME}"
    # Windows: link as a GUI-subsystem binary, or launching the viewer also
    # pops a console window behind it. qt_add_executable does not set this for
    # you. Qt supplies the WinMain shim via its entry-point library, so main()
    # in src/main.cpp stays as it is. Ignored on the other platforms, and
    # deliberately not set on the test executables, which want their stdout.
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE_BUNDLE_NAME "${MARKLENS_APP_NAME}"
    MACOSX_BUNDLE_GUI_IDENTIFIER "solutions.ddj.marklens.cpp"
    MACOSX_BUNDLE_ICON_FILE "icon-cpp.icns"
    MACOSX_BUNDLE_BUNDLE_VERSION "${MARKLENS_FULL_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${MARKLENS_FULL_VERSION}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/packaging/Info.plist.in"
)

# Windows: icon and version resource, so Explorer, the taskbar and the
# Properties tab all show something sensible. The .ico is generated from the
# shared PNG by tools/make_ico.py rather than committed a third time.
if(WIN32)
    set(MARKLENS_ICO "${SHARED_DIR}/icon-cpp.ico")
    if(EXISTS "${MARKLENS_ICO}")
        string(REPLACE "." "," MARKLENS_VERSION_COMMAS "${MARKLENS_FULL_VERSION}")
        configure_file(packaging/marklens.rc.in "${CMAKE_CURRENT_BINARY_DIR}/marklens.rc" @ONLY)
        target_sources(marklens PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/marklens.rc")
    else()
        message(WARNING "shared/icon-cpp.ico is missing (run tools/make_icons.py) - "
                        "the executable will have no icon")
    endif()
endif()

# --- install ---------------------------------------------------------------
# Staging for the packaging scripts, which run `cmake --install` into a
# throwaway prefix and then hand it to windeployqt / macdeployqt / linuxdeploy:
#
#   Windows, Linux:  <prefix>/marklens-cpp[.exe]  and  <prefix>/shared/...
#   macOS:           <prefix>/Marklens C++.app    (assets in Contents/Resources)
#
# Only the files the application reads at runtime are installed; shared/spec is
# fixtures and a sample document for the test suite, and has no business in a
# shipped bundle.
if(APPLE)
    set(MARKLENS_ASSET_DEST "${MARKLENS_APP_NAME}.app/Contents/Resources/shared")
else()
    set(MARKLENS_ASSET_DEST "shared")
endif()

install(TARGETS marklens
    BUNDLE  DESTINATION .
    RUNTIME DESTINATION .
)
install(DIRECTORY "${SHARED_DIR}/web"   DESTINATION "${MARKLENS_ASSET_DEST}")
install(DIRECTORY "${SHARED_DIR}/icons" DESTINATION "${MARKLENS_ASSET_DEST}")
install(FILES
    "${SHARED_DIR}/icon-cpp.png"
    "${SHARED_DIR}/help.html"
    "${SHARED_DIR}/help_default_macos.html"
    "${SHARED_DIR}/help_default_windows.html"
    "${SHARED_DIR}/help_default_linux.html"
    "${SHARED_DIR}/help_keys_macos.html"
    "${SHARED_DIR}/help_keys_windows.html"
    "${SHARED_DIR}/help_keys_linux.html"
    DESTINATION "${MARKLENS_ASSET_DEST}"
)

# --- tests -----------------------------------------------------------------
enable_testing()

# Core, via the shared fixtures.
qt_add_executable(test_core tests/test_core.cpp)
target_link_libraries(test_core PRIVATE marklens_core Qt6::Test)
add_test(NAME core COMMAND test_core)

# Offscreen GUI checks (need a real webengine + event loop, so plain
# executables rather than QtTest). Registered with ctest under the offscreen
# platform so `ctest` runs the whole suite headless.
qt_add_executable(smoke_gui tests/smoke_gui.cpp)
target_link_libraries(smoke_gui PRIVATE marklens_gui)
add_test(NAME smoke COMMAND smoke_gui)

# Regression guard for the link-navigation trace trap: drives the real
# MainWindow, clicks a link, verifies it navigated (crashes if the queued
# connection regresses to direct).
qt_add_executable(nav_smoke tests/nav_smoke.cpp)
target_link_libraries(nav_smoke PRIVATE marklens_gui)
add_test(NAME navigation COMMAND nav_smoke)

# Cross-file #fragment: opens another document AND lands on the heading.
qt_add_executable(frag_smoke tests/frag_smoke.cpp)
target_link_libraries(frag_smoke PRIVATE marklens_gui)
# Console, not a Windows GUI app: qt_add_executable defaults to WIN32 on
# Windows, which detaches stdout, so the test's own PASS/FAIL line vanishes and
# a failure gives you nothing but an exit code.
qt_add_executable(back_smoke tests/back_smoke.cpp)
target_link_libraries(back_smoke PRIVATE marklens_gui)
add_test(NAME back COMMAND back_smoke)

# Find bar: the match count survives the re-render auto-reload does on save.
qt_add_executable(find_smoke tests/find_smoke.cpp)
target_link_libraries(find_smoke PRIVATE marklens_gui)
add_test(NAME find COMMAND find_smoke)

# The shared find contract: every case in find_cases.json, plus the options
# panel and the results list.
qt_add_executable(find_cases_smoke tests/find_cases_smoke.cpp)
target_link_libraries(find_cases_smoke PRIVATE marklens_gui)
add_test(NAME findcases COMMAND find_cases_smoke)

set_target_properties(frag_smoke back_smoke smoke_gui nav_smoke find_smoke
                      find_cases_smoke PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME fragment COMMAND frag_smoke)

# Named once and reused below. These lists were repeated at four call sites,
# and a test added to some of them but not others fails in ways that name
# nothing to do with the omission: without the offscreen platform it aborts on
# a Linux runner with "could not connect to display" (and passes on macOS and
# Windows, whose platform plugins need no display server), and without the
# settings override it writes to the developer's own recent-files list.
set(MARKLENS_GUI_TESTS smoke navigation fragment back find findcases)
set(MARKLENS_ALL_TESTS core ${MARKLENS_GUI_TESTS})

# A hung test is worse than a failing one, because nothing says it is hung.
# Qt 6.12 on Windows made `smoke` stop returning - its own 12-second quit()
# did not get it out, which is what a GUI test's internal guard cannot cover:
# if the event loop never starts, or if exec() returns and the process will
# not exit, the timer never runs. ctest is outside the process and can always
# say no. Five runs sat in that state for over an hour before anyone looked.
#
# 180s is far above anything legitimate - the slowest here is `findcases` at
# about nine seconds, and Windows is slower but not twenty times slower - and
# far below the six hours a runner allows.
set_tests_properties(${MARKLENS_ALL_TESTS} PROPERTIES TIMEOUT 180)

set_tests_properties(${MARKLENS_GUI_TESTS} PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --no-sandbox;QTWEBENGINE_DISABLE_SANDBOX=1"
)

# Windows has no rpath, so a test executable that links Qt exits with
# STATUS_DLL_NOT_FOUND (0xc0000135) before main() unless Qt's bin/ is on PATH.
# ctest never inherited it, which made the `ctest` line in cpp/README.md fail on
# Windows for reasons that looked nothing like a missing DLL. packaging/run_win
# solves the same problem the same way, and derives the directory the same way:
# Qt6_DIR is <kit>/lib/cmake/Qt6, so bin/ is three levels up.
# The tests drive the real MainWindow, which records every document it opens in
# the recent-files list. Point them at a settings file inside the build tree, or
# they write to the developer's own - and since the app reopens the most recent
# document at startup, a temp-directory fixture is what greets them next launch.
# APPEND, because set_tests_properties REPLACES a property rather than adding
# to it: the Windows PATH entry below sets ENVIRONMENT_MODIFICATION too, and
# whichever ran second used to silently discard the other.
set_property(TEST ${MARKLENS_ALL_TESTS} APPEND PROPERTY
    ENVIRONMENT_MODIFICATION
        "MARKLENS_SETTINGS=set:${CMAKE_CURRENT_BINARY_DIR}/test-settings.json")

if(WIN32)
    get_filename_component(_qt_kit "${Qt6_DIR}/../../.." ABSOLUTE)
    if(EXISTS "${_qt_kit}/bin")
        set_property(TEST ${MARKLENS_ALL_TESTS} APPEND PROPERTY
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qt_kit}/bin")
    endif()
endif()
