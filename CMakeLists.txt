cmake_minimum_required(VERSION 3.24)
project(rona VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets)
qt_standard_project_setup()

option(RONA_WITH_OBS "Link libobs from the vendored OBS runtime" ON)

# vendor/obs layout (see docs/phase-0.md and scripts/bootstrap-obs.ps1):
#   include/   libobs headers for the pinned OBS tag
#   lib/obs.lib
#   stage/     install-root layout: bin/64bit, core/, data/
set(RONA_OBS_ROOT "${CMAKE_SOURCE_DIR}/vendor/obs" CACHE PATH "Vendored OBS runtime")

# OBS resolves core modules relative to the working directory as ../../core/<module>,
# so the exe lives in <build>/bin/64bit and chdirs there at startup.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/64bit")

qt_add_executable(rona WIN32
    src/main.cpp
    src/platform/obs_host.cpp
    src/platform/paths.cpp
    src/render/mix_state.h
    src/render/composition_source.cpp
    src/media/proxy.cpp
    src/ui/clip_cell.cpp
    src/ui/file_browser.cpp
    src/ui/file_browser.h
    src/ui/interact_window.cpp
    src/ui/main_window.cpp
    src/ui/mod_slider.cpp
    src/ui/preview_display.cpp
    src/ui/theme.cpp
    src/ui/trim_bar.cpp
)

target_include_directories(rona PRIVATE src)
target_link_libraries(rona PRIVATE Qt6::Widgets rona-core)

# --- core: model and behaviour, no Qt, no OBS, unit-tested --------------------
add_library(rona-core STATIC
    src/core/types.cpp
    src/core/model.cpp
    src/core/modulation.cpp
    src/core/playback.cpp
    src/core/project.cpp
    vendor/miniz/miniz.c
    vendor/miniz/miniz_tdef.c
    vendor/miniz/miniz_tinfl.c
    vendor/miniz/miniz_zip.c
)
target_include_directories(rona-core PUBLIC src vendor vendor/miniz)
target_compile_features(rona-core PUBLIC cxx_std_20)

add_executable(rona-tests
    tests/core_model_test.cpp
    vendor/catch2/catch_amalgamated.cpp
)
target_link_libraries(rona-tests PRIVATE rona-core)
target_include_directories(rona-tests PRIVATE vendor/catch2 tests)

enable_testing()
add_test(NAME core-tests COMMAND rona-tests)

if(RONA_WITH_OBS AND EXISTS "${RONA_OBS_ROOT}/lib/obs.lib")
    message(STATUS "Rona: linking libobs from ${RONA_OBS_ROOT}")
    target_compile_definitions(rona PRIVATE RONA_HAVE_OBS=1)
    target_include_directories(rona PRIVATE "${RONA_OBS_ROOT}/include")
    target_link_libraries(rona PRIVATE "${RONA_OBS_ROOT}/lib/obs.lib")

    # Run straight from the build tree: stage the whole OBS install root, then deploy Qt.
    add_custom_command(TARGET rona POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${RONA_OBS_ROOT}/stage" "${CMAKE_BINARY_DIR}"
        COMMENT "Staging OBS runtime into the build tree")

    add_custom_command(TARGET rona POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_SOURCE_DIR}/shaders" "$<TARGET_FILE_DIR:rona>/shaders"
        COMMENT "Copying Rona shaders next to rona.exe")

    add_custom_command(TARGET rona POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:rona>/assets"
        COMMENT "Copying Rona assets next to rona.exe")
    if(EXISTS "${CMAKE_SOURCE_DIR}/vendor/ffmpeg/ffmpeg.exe")
        add_custom_command(TARGET rona POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_SOURCE_DIR}/vendor/ffmpeg/ffmpeg.exe"
                    "$<TARGET_FILE_DIR:rona>/ffmpeg.exe"
            COMMENT "Copying ffmpeg next to rona.exe (proxy builder)")
    endif()

    if(WIN32 AND EXISTS "${RONA_OBS_ROOT}/qt/Qt6Core.dll")
        # obs-browser is built against OBS's Qt (6.11.x). Deploy that runtime so the
        # plugin's imports resolve; Rona's own Qt 6.8 build is forward compatible.
        add_custom_command(TARGET rona POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${RONA_OBS_ROOT}/qt" "$<TARGET_FILE_DIR:rona>"
            COMMENT "Deploying the OBS Qt runtime")
    elseif(WIN32)
        message(WARNING "vendor/obs/qt missing; run scripts/bootstrap-obs.ps1")
    endif()
else()
    message(WARNING "Rona: building UI shell only (run scripts/bootstrap-obs.ps1 first)")
endif()
