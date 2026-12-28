# Fail if M1 core-neutral sources pull in Win32 headers (directly or transitively on Linux).
if(NOT DEFINED NORAD_CORE_SOURCES_FILE)
  message(FATAL_ERROR "NORAD_CORE_SOURCES_FILE required")
endif()
file(READ "${NORAD_CORE_SOURCES_FILE}" _contents)
string(STRIP "${_contents}" _contents)
string(REPLACE "\n" ";" _sources "${_contents}")
set(_bad "")
foreach(_src IN LISTS _sources)
  if(_src STREQUAL "")
    continue()
  endif()
  file(READ "${_src}" _txt)
  if(_txt MATCHES "#[ \t]*include[ \t]*[<\"](windows\\.h|winsock2\\.h|winhttp\\.h|shellapi\\.h|shlobj\\.h|commctrl\\.h|commdlg\\.h|dwmapi\\.h|gdiplus\\.h|pdh\\.h|wbemidl\\.h|dxgi\\.h|iphlpapi\\.h|mmsystem\\.h|shellscalingapi\\.h|winresrc\\.h)")
    list(APPEND _bad "${_src} (direct #include)")
  endif()

  if(DEFINED NORAD_CHECK_INCLUDE_GRAPH AND NORAD_CHECK_INCLUDE_GRAPH AND DEFINED NORAD_CXX_COMPILER)
    # Ask the compiler for the full transitive header dependency list (-MM).
    execute_process(
      COMMAND "${NORAD_CXX_COMPILER}" -std=c++17
        -I${NORAD_SOURCE_DIR}/src -I${NORAD_SOURCE_DIR}/third_party
        -MM "${_src}"
      WORKING_DIRECTORY "${NORAD_SOURCE_DIR}"
      RESULT_VARIABLE _rc
      OUTPUT_VARIABLE _deps
      ERROR_VARIABLE _err
      OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _rc EQUAL 0)
      message(FATAL_ERROR "Failed to compute include graph for ${_src}:\n${_err}")
    endif()
    if(_deps MATCHES "(windows\\.h|winsock2\\.h|winhttp\\.h|gdiplus\\.h|shellscalingapi\\.h|mmsystem\\.h|wbemidl\\.h|pdh\\.h|dxgi\\.h|iphlpapi\\.h|shlobj\\.h|dwmapi\\.h)")
      list(APPEND _bad "${_src} (transitive Win32 header in compiler -MM graph)")
    endif()
  endif()
endforeach()
if(_bad)
  list(JOIN _bad "\n  - " _bad_joined)
  message(FATAL_ERROR "Win32 headers found in norad_core neutral sources:\n  - ${_bad_joined}")
endif()
message(STATUS "norad_core neutral sources: no Win32 headers found (include graph clean)")
