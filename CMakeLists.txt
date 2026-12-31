cmake_minimum_required(VERSION 3.24)

# RC (windres) is only needed for the Windows resource build.
if(WIN32)
  project(norad-at-home VERSION 1.30.0 LANGUAGES C CXX RC)
else()
  project(norad-at-home VERSION 1.30.0 LANGUAGES C CXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(NORAD_BUILD_TESTS "Build offline test executables" OFF)
option(NORAD_BUILD_SCREENSHOTS "Build screenshot generator" OFF)
option(NORAD_BUILD_TIMING "Build the opt-in M3D Qt render timing probe" OFF)
option(NORAD_BUILD_QT "Build the Qt 6 shell (norad_at_home_qt) when Qt 6 is available" ON)
if(WIN32)
  option(NORAD_BUILD_WIN32_SHELL "Build the legacy Win32 shell (norad-at-home.exe)" ON)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(NOT MINGW AND WIN32)
  message(WARNING "The existing build is validated with MinGW-w64 (POSIX threads). Other Windows toolchains may require adjustments.")
endif()

# M1: platform-neutral core sources (no Win32 headers/APIs in this set).
# These build into norad_core on both Linux and Windows.
set(NORAD_CORE_SOURCES_NEUTRAL
  src/aircraft.cpp
  src/config.cpp
  src/config-model.cpp
  src/cruises.cpp
  src/data_common.cpp
  src/ephemeris.cpp
  src/juno.cpp
  src/language.cpp
  src/launch.cpp
  src/layout.cpp
  src/marine.cpp
  src/map-alerts.cpp
  src/map-selection.cpp
  src/map_neutral.cpp
  src/parsers.cpp
  src/sensor-model.cpp
  src/platform/http_client.cpp
  src/platform/paths_posix.cpp
  src/platform/screens_posix.cpp
  src/platform/storage_posix.cpp
  src/platform/resources.cpp
  src/platform/compression.cpp
  src/platform/png.cpp
  src/satellites.cpp
  src/skins.cpp
  src/feeds.cpp
  src/instruments.cpp
  src/restrictions.cpp
  src/energy.cpp
  src/dsn.cpp
  src/stations.cpp
  src/receivers.cpp
)

# Win32/UI/network/system-coupled or still Win32-API-dependent sources.
if(NOT WIN32)
  list(APPEND NORAD_CORE_SOURCES_NEUTRAL
    src/platform/startup_posix.cpp
    src/platform/system_posix.cpp
  )
endif()

set(NORAD_CORE_SOURCES_WIN32
  src/platform/paths_win32.cpp
  src/platform/screens_win32.cpp
  src/platform/storage_win32.cpp
  src/updater.cpp
  src/map-window.cpp
  src/map-search.cpp
  src/windows-saver.cpp
  src/full-map.cpp
  src/screensaver.cpp
  src/telemetry.cpp
  src/metrics.cpp
  src/cooling.cpp
  src/media.cpp
  src/render.cpp
  src/map.cpp
  src/data.cpp
  src/startup.cpp
  src/system.cpp
)

set(NORAD_APP_SOURCES
  src/settings.cpp
  src/desktop.cpp
  src/main.cpp
)

set(NORAD_RESOURCE src/hud.rc)
# hud.rc uses paths relative to the project root (e.g. src/..., third_party/..., Skins/...).
set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} -I${CMAKE_CURRENT_SOURCE_DIR}")

add_library(norad_astronomy STATIC third_party/astronomy/astronomy.c)
target_include_directories(norad_astronomy PUBLIC third_party)

if(WIN32)
  add_library(norad_core STATIC ${NORAD_CORE_SOURCES_NEUTRAL} ${NORAD_CORE_SOURCES_WIN32})
  target_compile_definitions(norad_core PUBLIC UNICODE _UNICODE)
  set(NORAD_WIN_LIBS
    gdiplus iphlpapi winhttp pdh comctl32 comdlg32 shcore dwmapi gdi32 shell32
    ole32 uuid ws2_32 runtimeobject oleaut32 wbemuuid cabinet winmm setupapi
    powrprof shlwapi xmllite dxgi version wintrust crypt32 bcrypt
  )
  target_link_libraries(norad_core PUBLIC norad_astronomy ${NORAD_WIN_LIBS})
else()
  # M1: platform-neutral core subset that compiles on Linux.
  add_library(norad_core STATIC ${NORAD_CORE_SOURCES_NEUTRAL})
  find_package(Threads REQUIRED)
  target_link_libraries(norad_core PUBLIC norad_astronomy Threads::Threads)
  target_compile_definitions(norad_core PRIVATE
    NORAD_SKINS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Skins"
    NORAD_RESOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
endif()

# M1 guard: neutral core subset must not include Win32 headers.
set(_norad_core_neutral_abs "")
foreach(_s IN LISTS NORAD_CORE_SOURCES_NEUTRAL)
  list(APPEND _norad_core_neutral_abs "${CMAKE_CURRENT_SOURCE_DIR}/${_s}")
endforeach()
string(REPLACE ";" "\n" _norad_core_neutral_nl "${_norad_core_neutral_abs}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/norad_core_neutral_sources.txt" CONTENT "${_norad_core_neutral_nl}\n")
set(_norad_guard_include_graph ON)
if(WIN32)
  set(_norad_guard_include_graph OFF)
endif()

add_custom_target(norad_core_no_win32_headers
  COMMAND ${CMAKE_COMMAND}
    -DNORAD_CORE_SOURCES_FILE=${CMAKE_CURRENT_BINARY_DIR}/norad_core_neutral_sources.txt
    -DNORAD_CXX_COMPILER=${CMAKE_CXX_COMPILER}
    -DNORAD_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DNORAD_CHECK_INCLUDE_GRAPH=${_norad_guard_include_graph}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_no_win32_core.cmake
  COMMENT "Checking norad_core neutral sources for Win32 headers"
  VERBATIM)
add_dependencies(norad_core norad_core_no_win32_headers)

target_include_directories(norad_core
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_compile_options(norad_core PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>
  $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra>
)
if(WIN32 AND MINGW)
  # Match build.ps1's static runtime/import check for all norad_core consumers.
  target_link_options(norad_core INTERFACE -static)
endif()

if(WIN32)
  # M2: the Qt shell only needs the platform-neutral core plus file storage.
  # Keeping a dedicated target avoids pulling GDI+/Win32 UI objects from the
  # full legacy norad_core archive into norad-at-home-qt.exe.
  add_library(norad_core_neutral STATIC ${NORAD_CORE_SOURCES_NEUTRAL}
    src/platform/storage_win32.cpp src/platform/paths_win32.cpp
    src/startup.cpp
    src/telemetry.cpp src/metrics.cpp src/cooling.cpp src/media.cpp src/system.cpp)
  target_compile_definitions(norad_core_neutral PUBLIC UNICODE _UNICODE)
  # The Qt QtHttpClient backend supplies the neutral network transport.
  target_compile_definitions(norad_core_neutral PUBLIC NORAD_NEUTRAL_HTTP)
  target_link_libraries(norad_core_neutral PUBLIC norad_astronomy ${NORAD_WIN_LIBS})
  target_include_directories(norad_core_neutral PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
  target_compile_options(norad_core_neutral PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
  if(MINGW)
    target_link_options(norad_core_neutral INTERFACE -static)
  endif()
endif()

# Match build.ps1: GCC 12 warns on picojson's inactive union in these translation units.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  set_source_files_properties(
    src/data.cpp src/feeds.cpp src/telemetry.cpp src/energy.cpp src/restrictions.cpp src/updater.cpp
    src/config.cpp src/skins.cpp src/parsers.cpp src/data_common.cpp src/platform/storage_posix.cpp src/platform/storage_win32.cpp
    PROPERTIES COMPILE_OPTIONS "-Wno-maybe-uninitialized"
  )
endif()
# Hot projection/bloom loops.
set_source_files_properties(
  src/screensaver.cpp src/full-map.cpp src/map-window.cpp
  PROPERTIES COMPILE_OPTIONS "-O2"
)

if(WIN32)
  if(NORAD_BUILD_WIN32_SHELL)
  add_executable(norad_at_home WIN32 ${NORAD_APP_SOURCES} ${NORAD_RESOURCE})
  target_link_libraries(norad_at_home PRIVATE norad_core)
  target_compile_options(norad_at_home PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>
  )
  set_target_properties(norad_at_home PROPERTIES OUTPUT_NAME norad-at-home)

  # Match build.ps1's static runtime/import check by default for MinGW release builds.
  if(MINGW)
    target_link_options(norad_at_home PRIVATE -static -municode)
  endif()

  # Convenience copy mirroring build.ps1 outputs. Best-effort because source may be read-only
  # (e.g. container validation mounts the source tree as :ro).
  add_custom_command(TARGET norad_at_home POST_BUILD
    COMMAND ${CMAKE_COMMAND}
      -DNORAD_EXE=$<TARGET_FILE:norad_at_home>
      -DNORAD_DIST=${CMAKE_CURRENT_SOURCE_DIR}/dist
      -DNORAD_SCR=${CMAKE_BINARY_DIR}/NORAD@home.scr
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/copy_outputs.cmake
    COMMENT "Copying norad-at-home.exe to dist/ and NORAD@home.scr (best-effort)"
  )
  endif()

  if(NORAD_BUILD_TESTS)
    enable_testing()
    add_executable(norad_tests tests/test.cpp src/settings.cpp ${NORAD_RESOURCE})
    target_link_libraries(norad_tests PRIVATE norad_core)
    target_include_directories(norad_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
    target_compile_definitions(norad_tests PRIVATE UNICODE _UNICODE)
    target_compile_options(norad_tests PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
    if(MINGW)
      # Console test with main(); -municode would look for wWinMain.
      target_link_options(norad_tests PRIVATE -static)
    endif()

    add_executable(norad_test_updater tests/updater.cpp ${NORAD_RESOURCE})
    target_link_libraries(norad_test_updater PRIVATE norad_core)
    target_include_directories(norad_test_updater PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
    target_compile_definitions(norad_test_updater PRIVATE UNICODE _UNICODE)
    target_compile_options(norad_test_updater PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8 -Wno-maybe-uninitialized>)
    if(MINGW)
      # Console test with main(); -municode would look for wWinMain.
      target_link_options(norad_test_updater PRIVATE -static)
    endif()

    add_executable(norad_test_desktop tests/desktop.cpp src/desktop.cpp)
    target_include_directories(norad_test_desktop PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(norad_test_desktop PRIVATE UNICODE _UNICODE)
    target_compile_options(norad_test_desktop PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
    if(MINGW)
      # Console helper with main(); -municode would look for wWinMain.
      target_link_options(norad_test_desktop PRIVATE -static)
    endif()

    add_test(NAME norad_tests COMMAND norad_tests)
    add_test(NAME norad_test_updater COMMAND norad_test_updater)
  endif()

  if(NORAD_BUILD_SCREENSHOTS)
    add_executable(norad_screenshots tests/screenshots.cpp src/settings.cpp ${NORAD_RESOURCE})
    target_link_libraries(norad_screenshots PRIVATE norad_core)
    target_include_directories(norad_screenshots PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
    target_compile_definitions(norad_screenshots PRIVATE UNICODE _UNICODE)
    target_compile_options(norad_screenshots PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
    if(MINGW)
      # Console screenshot tool with main(); -municode would look for wWinMain.
      target_link_options(norad_screenshots PRIVATE -static)
    endif()
  endif()
else()
  message(STATUS "NORAD: Linux/non-Windows build configured for norad_core (platform-neutral subset). Full Qt app comes in later milestones.")
  enable_testing()

  add_executable(norad_core_smoke tests/core_smoke.cpp)
  target_link_libraries(norad_core_smoke PRIVATE norad_core)
  target_include_directories(norad_core_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
  target_compile_options(norad_core_smoke PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
  add_test(NAME norad_core_smoke COMMAND norad_core_smoke)

  add_executable(norad_core_tests tests/core_tests.cpp)
  target_link_libraries(norad_core_tests PRIVATE norad_core)
  target_include_directories(norad_core_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
  target_compile_options(norad_core_tests PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
  add_test(NAME norad_core_tests COMMAND norad_core_tests)
endif()

# M2: Qt 6 application shell. Links the neutral core + Qt Core/Gui/Widgets/Network;
# no GDI+ or Win32 UI translation units are part of this target.
if(NORAD_BUILD_QT)
  find_package(Qt6 QUIET COMPONENTS Core Gui Widgets Network)
  if(Qt6_FOUND)
    # M3: shared HUD/map/screensaver drawing code rendered through the
    # QPainter-backed GDI+ compatibility surface. NORAD_QT_RENDER is public so
    # every consumer sees the same Surface/SaverFrame layout.
    add_library(norad_qt_render STATIC
      src/qt/gdiplus_qt.cpp
      src/render.cpp
      src/map.cpp
      src/full-map.cpp
      src/map-search.cpp
      src/screensaver.cpp
    )
    target_compile_definitions(norad_qt_render PUBLIC NORAD_QT_RENDER)
    if(WIN32)
      set(NORAD_QT_RENDER_CORE_TARGET norad_core_neutral)
    else()
      set(NORAD_QT_RENDER_CORE_TARGET norad_core)
    endif()
    target_link_libraries(norad_qt_render PUBLIC
      ${NORAD_QT_RENDER_CORE_TARGET} Qt6::Core Qt6::Gui Qt6::Widgets)
    target_include_directories(norad_qt_render PUBLIC
      ${CMAKE_CURRENT_SOURCE_DIR}/src
      ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
    target_compile_options(norad_qt_render PRIVATE
      $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
    set_target_properties(norad_qt_render PROPERTIES AUTOMOC ON)

    set(NORAD_QT_SHELL_LIB_SOURCES
      src/qt/map_canvas.cpp
      src/qt/overlay_widget.cpp
      src/qt/map_window.cpp
      src/qt/map_window.hpp
      src/qt/qt_http_client.cpp
      src/qt/qt_paths.cpp
      src/qt/saver_window.cpp
      src/qt/saver_window.hpp
      src/qt/settings_dialog.cpp
      src/qt/settings_dialog.hpp
      src/qt/screensaver_widget.cpp
      src/qt/screensaver_widget.hpp
      src/qt/screensaver_worker.cpp
      src/qt/screensaver_worker.hpp
      src/qt/shell_controller.cpp
    )
    set(_norad_qt_shell_abs "")
    foreach(_s IN LISTS NORAD_QT_SHELL_LIB_SOURCES)
      list(APPEND _norad_qt_shell_abs "${CMAKE_CURRENT_SOURCE_DIR}/${_s}")
    endforeach()
    list(APPEND _norad_qt_shell_abs "${CMAKE_CURRENT_SOURCE_DIR}/src/qt/main.cpp")
    string(REPLACE ";" "\n" _norad_qt_shell_nl "${_norad_qt_shell_abs}")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/norad_qt_shell_sources.txt" CONTENT "${_norad_qt_shell_nl}\n")

    add_custom_target(norad_qt_no_win32_headers
      COMMAND ${CMAKE_COMMAND}
        -DNORAD_QT_SHELL_SOURCES_FILE=${CMAKE_CURRENT_BINARY_DIR}/norad_qt_shell_sources.txt
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_no_win32_qt.cmake
      COMMENT "Checking Qt shell sources for Win32/GDI+ headers and calls"
      VERBATIM)

    if(WIN32)
      set(NORAD_QT_CORE_TARGET norad_core_neutral)
    else()
      set(NORAD_QT_CORE_TARGET norad_core)
    endif()
    add_library(norad_qt_shell STATIC ${NORAD_QT_SHELL_LIB_SOURCES})
    target_link_libraries(norad_qt_shell PUBLIC ${NORAD_QT_CORE_TARGET} norad_qt_render Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network)
    target_include_directories(norad_qt_shell PUBLIC
      ${CMAKE_CURRENT_SOURCE_DIR}/src
      ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
    target_compile_options(norad_qt_shell PRIVATE
      $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
    add_dependencies(norad_qt_shell norad_qt_no_win32_headers)
    set_target_properties(norad_qt_shell PROPERTIES AUTOMOC ON AUTORCC ON)

    if(WIN32)
      add_executable(norad_at_home_qt WIN32 src/qt/main.cpp src/qt/resources.qrc ${NORAD_RESOURCE})
    else()
      add_executable(norad_at_home_qt src/qt/main.cpp src/qt/resources.qrc)
    endif()
    set_target_properties(norad_at_home_qt PROPERTIES
      AUTOMOC ON
      AUTORCC ON
      OUTPUT_NAME $<IF:$<BOOL:${WIN32}>,norad-at-home-qt,norad-at-home>)
    target_link_libraries(norad_at_home_qt PRIVATE norad_qt_shell)
    target_compile_options(norad_at_home_qt PRIVATE
      $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
    if(WIN32 AND MINGW)
      # Console-style main() with Qt entrypoint; keep the static runtime.
      target_link_options(norad_at_home_qt PRIVATE -static)
    endif()

    if(NORAD_BUILD_TIMING)
      # M3D: explicit timing evidence, deliberately not a timing-sensitive CTest.
      add_executable(norad_qt_timing tests/qt_timing.cpp ${NORAD_RESOURCE})
      target_link_libraries(norad_qt_timing PRIVATE norad_qt_shell)
      target_include_directories(norad_qt_timing PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
      target_compile_options(norad_qt_timing PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
      if(WIN32 AND MINGW)
        target_link_options(norad_qt_timing PRIVATE -static)
      endif()
    endif()

    if(NORAD_BUILD_TESTS OR NOT WIN32)
      add_executable(norad_qt_shell_tests tests/qt_shell_tests.cpp ${NORAD_RESOURCE})
      target_link_libraries(norad_qt_shell_tests PRIVATE norad_qt_shell)
      target_include_directories(norad_qt_shell_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
      target_compile_options(norad_qt_shell_tests PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
      target_compile_definitions(norad_qt_shell_tests PRIVATE
        NORAD_QT_EXE_PATH="$<TARGET_FILE:norad_at_home_qt>"
        NORAD_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
      if(WIN32 AND MINGW)
        target_link_options(norad_qt_shell_tests PRIVATE -static)
      endif()
      add_test(NAME norad_qt_shell_tests COMMAND norad_qt_shell_tests)
      set_tests_properties(norad_qt_shell_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

      add_executable(norad_qt_gdiplus_tests tests/qt_gdiplus_tests.cpp)
      target_link_libraries(norad_qt_gdiplus_tests PRIVATE norad_qt_render)
      target_include_directories(norad_qt_gdiplus_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
      target_compile_options(norad_qt_gdiplus_tests PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
      add_test(NAME norad_qt_gdiplus_tests COMMAND norad_qt_gdiplus_tests)
      set_tests_properties(norad_qt_gdiplus_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

      # M3C: deterministic synthetic scenes with checked-in references. The
      # test only writes references with --regenerate or
      # NORAD_GOLDEN_REGENERATE=1; normal CTest runs are read-only.
      add_executable(norad_qt_golden_tests tests/qt_golden_tests.cpp ${NORAD_RESOURCE})
      target_link_libraries(norad_qt_golden_tests PRIVATE norad_qt_shell)
      target_include_directories(norad_qt_golden_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
      target_compile_definitions(norad_qt_golden_tests PRIVATE
        NORAD_GOLDEN_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
      target_compile_options(norad_qt_golden_tests PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
      if(WIN32 AND MINGW)
        target_link_options(norad_qt_golden_tests PRIVATE -static)
      endif()
      add_test(NAME norad_qt_golden_tests COMMAND norad_qt_golden_tests)
      set_tests_properties(norad_qt_golden_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
  else()
    message(STATUS "NORAD: Qt 6 (Core Gui Widgets Network) not found; skipping Qt shell (set NORAD_BUILD_QT=OFF to silence)")
  endif()
endif()
