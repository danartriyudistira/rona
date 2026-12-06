cmake_minimum_required(VERSION 3.24)
project(rona VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets)
qt_standard_project_setup()

option(RONA_WITH_OBS "Link libobs from the vendored OBS runtime" ON)

# vendor/obs layout (see docs/phase-0.md and scripts/bootstrap-obs.ps1):
#   include/   libobs headers for the pinned OBS tag
#   lib/obs.lib
#   runtime/   the OBS release zip contents (obs.dll, obs-plugins/, data/, ...)
set(RONA_OBS_ROOT "${CMAKE_SOURCE_DIR}/vendor/obs" CACHE PATH "Vendored OBS runtime")

qt_add_executable(rona WIN32
    src/main.cpp
    src/platform/obs_host.cpp
    src/platform/paths.cpp
)

target_include_directories(rona PRIVATE src)
target_link_libraries(rona PRIVATE Qt6::Widgets)

if(RONA_WITH_OBS AND EXISTS "${RONA_OBS_ROOT}/include/obs.h")
    message(STATUS "Rona: linking libobs from ${RONA_OBS_ROOT}")
    target_compile_definitions(rona PRIVATE RONA_HAVE_OBS=1)
    target_include_directories(rona PRIVATE "${RONA_OBS_ROOT}/include")
    target_link_libraries(rona PRIVATE "${RONA_OBS_ROOT}/lib/obs.lib")

    # Run straight from the build tree: the OBS runtime (DLLs, plugins, data) has to sit
    # next to rona.exe because libobs resolves module paths from the executable.
    add_custom_command(TARGET rona POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${RONA_OBS_ROOT}/runtime" "$<TARGET_FILE_DIR:rona>"
        COMMENT "Copying OBS runtime next to rona.exe")
else()
    message(WARNING "Rona: building UI shell only (vendor/obs not prepared yet)")
endif()
