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

# G4.6: rona-core domain modules (model, ClipGraph, ClipIndex, SessionController,
# TransportScheduler seam...) must stay headless and reusable without Qt/OBS as well.
file(GLOB_RECURSE DOMAIN_FILES
    "${SOURCE_DIR}/src/rona/domain/*.h"
    "${SOURCE_DIR}/src/rona/domain/*.hpp"
    "${SOURCE_DIR}/src/rona/domain/*.cpp")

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

# rona/domain modules may include each other through rona/domain/...; they still must not
# depend on Qt, OBS, UI, engine or platform layers.
set(DOMAIN_FORBIDDEN_NEEDLES
    "#include <Q"
    "#include <Qt"
    "#include <obs"
    "#include \"rona/ui/"
    "#include \"rona/engine/"
    "#include \"rona/platform/"
    "obs_source_"
    "obs_data_"
    "obs_free"
    "QWidget"
    "MainWindow")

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
foreach(file IN LISTS DOMAIN_FILES)
    file(READ "${file}" content)
    foreach(needle IN LISTS DOMAIN_FORBIDDEN_NEEDLES)
        string(FIND "${content}" "${needle}" found)
        if(NOT found EQUAL -1)
            file(RELATIVE_PATH rel "${SOURCE_DIR}" "${file}")
            list(APPEND VIOLATIONS "${rel}: forbidden dependency '${needle}'")
        endif()
    endforeach()
endforeach()

if(VIOLATIONS)
    list(JOIN VIOLATIONS "\n  " detail)
    message(FATAL_ERROR "Framework boundary violation(s) (syntetika + rona/domain):\n  ${detail}")
endif()

list(LENGTH FRAMEWORK_FILES framework_count)
list(LENGTH DOMAIN_FILES domain_count)
math(EXPR count "${framework_count} + ${domain_count}")
message(STATUS "Framework boundary OK (${count} files checked: ${framework_count} syntetika + ${domain_count} rona/domain)")
