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

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(NOT WIN32)
  message(FATAL_ERROR "M0 CMake build targets the existing Windows/MinGW port. Linux/Qt porting starts in later milestones (see ROADMAP.md).")
endif()

if(NOT MINGW)
  message(WARNING "The existing build is validated with MinGW-w64 (POSIX threads). Other Windows toolchains may require adjustments.")
endif()

set(NORAD_COMMON_SOURCES
  src/updater.cpp
  src/map-window.cpp
  src/map-search.cpp
  src/windows-saver.cpp
  src/full-map.cpp
  src/screensaver.cpp
  src/instruments.cpp
  src/energy.cpp
  src/restrictions.cpp
  src/cruises.cpp
  src/ephemeris.cpp
  src/feeds.cpp
  src/dsn.cpp
  src/juno.cpp
  src/receivers.cpp
  src/stations.cpp
  src/telemetry.cpp
  src/layout.cpp
  src/metrics.cpp
  src/cooling.cpp
  src/media.cpp
  src/render.cpp
  src/map.cpp
  src/data.cpp
  src/launch.cpp
  src/aircraft.cpp
  src/marine.cpp
  src/satellites.cpp
  src/language.cpp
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

add_library(norad_core STATIC ${NORAD_COMMON_SOURCES})
target_include_directories(norad_core
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_compile_definitions(norad_core PUBLIC UNICODE _UNICODE)
target_compile_options(norad_core PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>
  $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra>
)
# Match build.ps1: GCC 12 warns on picojson's inactive union in these translation units.
set_source_files_properties(
  src/data.cpp src/feeds.cpp src/telemetry.cpp src/energy.cpp src/restrictions.cpp src/updater.cpp
  PROPERTIES COMPILE_OPTIONS "-Wno-maybe-uninitialized"
)
# Hot projection/bloom loops.
set_source_files_properties(
  src/screensaver.cpp src/full-map.cpp src/map-window.cpp
  PROPERTIES COMPILE_OPTIONS "-O2"
)

set(NORAD_WIN_LIBS
  gdiplus iphlpapi winhttp pdh comctl32 comdlg32 shcore dwmapi gdi32 shell32
  ole32 uuid ws2_32 runtimeobject oleaut32 wbemuuid cabinet winmm setupapi
  powrprof shlwapi xmllite dxgi version wintrust crypt32 bcrypt
)

target_link_libraries(norad_core PUBLIC norad_astronomy ${NORAD_WIN_LIBS})

add_executable(norad_at_home WIN32 ${NORAD_APP_SOURCES} ${NORAD_RESOURCE})
target_link_libraries(norad_at_home PRIVATE norad_core)
target_compile_options(norad_at_home PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>
)
set_target_properties(norad_at_home PROPERTIES OUTPUT_NAME norad-at-home)

# Match build.ps1's static runtime/import check by default for MinGW release builds.
if(MINGW)
  target_link_options(norad_at_home PRIVATE -static -municode)
  target_link_options(norad_core INTERFACE -static)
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

if(NORAD_BUILD_TESTS)
  enable_testing()

  # Mirrors build.ps1: tests.exe links common + settings + resources.
  add_executable(norad_tests tests/test.cpp src/settings.cpp ${NORAD_RESOURCE})
  target_link_libraries(norad_tests PRIVATE norad_core)
  target_include_directories(norad_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
  target_compile_definitions(norad_tests PRIVATE UNICODE _UNICODE)
  target_compile_options(norad_tests PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
  if(MINGW)
    target_link_options(norad_tests PRIVATE -static -municode)
  endif()

  # Mirrors build.ps1: updater test links language + resources (core provides libs/deps).
  add_executable(norad_test_updater tests/updater.cpp ${NORAD_RESOURCE})
  target_link_libraries(norad_test_updater PRIVATE norad_core)
  target_include_directories(norad_test_updater PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
  target_compile_definitions(norad_test_updater PRIVATE UNICODE _UNICODE)
  target_compile_options(norad_test_updater PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8 -Wno-maybe-uninitialized>)
  if(MINGW)
    target_link_options(norad_test_updater PRIVATE -static -municode)
  endif()

  add_executable(norad_test_desktop tests/desktop.cpp src/desktop.cpp)
  target_include_directories(norad_test_desktop PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_definitions(norad_test_desktop PRIVATE UNICODE _UNICODE)
  target_compile_options(norad_test_desktop PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
  if(MINGW)
    target_link_options(norad_test_desktop PRIVATE -static -municode)
  endif()

  add_test(NAME norad_tests COMMAND norad_tests)
  add_test(NAME norad_test_updater COMMAND norad_test_updater)
endif()

if(NORAD_BUILD_SCREENSHOTS)
  add_executable(norad_screenshots tests/screenshots.cpp ${NORAD_RESOURCE})
  target_link_libraries(norad_screenshots PRIVATE norad_core)
  target_include_directories(norad_screenshots PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
  target_compile_definitions(norad_screenshots PRIVATE UNICODE _UNICODE)
  target_compile_options(norad_screenshots PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8>)
  if(MINGW)
    target_link_options(norad_screenshots PRIVATE -static -municode)
  endif()
endif()
