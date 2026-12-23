# Enforces the Syntetika framework dependency rule:
# src/syntetika/core and src/syntetika/media must stay headless and reusable.
# They may not include RONA headers, Qt widgets, or OBS APIs.
#
# Usage:
#   cmake -DSOURCE_DIR=<repo root> -P cmake/check_framework_boundaries.cmake

if(NOT DEFINED SOURCE_DIR OR SOURCE_DIR STREQUAL "")
    message(FATAL_ERROR "SOURCE_DIR must point at the repository root")
endif()

file(GLOB_RECURSE FRAMEWORK_FILES
    "${SOURCE_DIR}/src/syntetika/*.h"
    "${SOURCE_DIR}/src/syntetika/*.hpp"
    "${SOURCE_DIR}/src/syntetika/*.cpp")

set(FORBIDDEN_NEEDLES
    "#include \"rona/"
    "#include <Q"
    "#include <Qt"
    "#include <obs"
    "obs_source_"
    "obs_data_"
    "obs_free"
    "QWidget"
    "MainWindow"
    "windows.h")

set(VIOLATIONS "")
foreach(file IN LISTS FRAMEWORK_FILES)
    file(READ "${file}" content)
    foreach(needle IN LISTS FORBIDDEN_NEEDLES)
        string(FIND "${content}" "${needle}" found)
        if(NOT found EQUAL -1)
            file(RELATIVE_PATH rel "${SOURCE_DIR}" "${file}")
            list(APPEND VIOLATIONS "${rel}: forbidden dependency '${needle}'")
        endif()
    endforeach()
endforeach()

if(VIOLATIONS)
    list(JOIN VIOLATIONS "\n  " detail)
    message(FATAL_ERROR "Syntetika framework boundary violation(s):\n  ${detail}")
endif()

list(LENGTH FRAMEWORK_FILES count)
message(STATUS "Syntetika framework boundary OK (${count} files checked)")
