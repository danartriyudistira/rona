# Rona Display — in-repo package (formerly "Rona Stage Mapping").
# rona-stage-core is headless (no Qt, no OBS) and shared by:
#   - rona-stage-mapping  (Standalone Mode executable; OUTPUT_NAME rona-display)
#   - rona-stage-embedded (Advanced Display dialog linked into the main rona app)
#   - rona-tests          (unit/integration tests of the shared core)

add_library(rona-stage-core STATIC
    core/src/project.cpp
    core/src/source.cpp
    core/src/compositor.cpp
    core/src/soft_edge.cpp
    core/src/projector_stacking.cpp
)
target_include_directories(rona-stage-core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/core/include"
    "${CMAKE_SOURCE_DIR}/vendor")
target_compile_features(rona-stage-core PUBLIC cxx_std_20)
if(WIN32)
    target_compile_definitions(rona-stage-core PRIVATE NOMINMAX)
endif()

# libobs GPU adapter (RONA framework pipeline: gs_texrender_t / gs_texture_t / gs_effect_t
# rendered on the libobs graphics thread). Builds as stubs when libobs is unavailable, so
# the CPU compositor stays the fallback.
add_library(rona-stage-gpu STATIC
    gpu/stage_gpu_host.cpp
    gpu/stage_gpu_host.h
    gpu/stage_gpu_display.cpp
    gpu/stage_gpu_display.h
    gpu/stage_gpu_renderer.cpp
    gpu/stage_gpu_renderer.h
)
target_include_directories(rona-stage-gpu PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/gpu")
target_link_libraries(rona-stage-gpu PUBLIC rona-stage-core rona-obs-host)
target_compile_features(rona-stage-gpu PUBLIC cxx_std_20)
if(WIN32)
    target_compile_definitions(rona-stage-gpu PRIVATE NOMINMAX)
endif()

add_library(rona-stage-ui STATIC
    qt/qt_displays.cpp
    qt/qt_displays.h
    qt/stage_output_window.cpp
    qt/stage_output_window.h
    qt/stage_editor_widget.cpp
    qt/stage_editor_widget.h
    platform/spout_receiver.cpp
    platform/spout_receiver.h
    platform/ndi_receiver.cpp
    platform/ndi_receiver.h
    platform/media_receiver.cpp
    platform/media_receiver.h
    platform/web_receiver.cpp
    platform/web_receiver.h
)
target_include_directories(rona-stage-ui PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/qt"
    "${CMAKE_CURRENT_SOURCE_DIR}/platform")
target_link_libraries(rona-stage-ui PUBLIC rona-stage-core rona-stage-gpu Qt6::Widgets Qt6::Network)
if(RONA_HAVE_SPOUT AND WIN32)
    target_compile_definitions(rona-stage-ui PUBLIC RONA_STAGE_HAVE_SPOUT=1)
    target_link_libraries(rona-stage-ui PUBLIC SpoutDX_static d3d11 dxgi d3dcompiler)
endif()
if(RONA_HAVE_FFMPEG)
    target_compile_definitions(rona-stage-ui PRIVATE RONA_STAGE_HAVE_FFMPEG=1)
    target_include_directories(rona-stage-ui PRIVATE "${RONA_FFMPEG_DEV}/include")
    if(APPLE)
        target_link_libraries(rona-stage-ui PUBLIC
            "${RONA_OBS_ROOT}/Frameworks/libavformat.dylib"
            "${RONA_OBS_ROOT}/Frameworks/libavcodec.dylib"
            "${RONA_OBS_ROOT}/Frameworks/libavutil.dylib"
            "${RONA_OBS_ROOT}/Frameworks/libswscale.dylib")
    else()
        target_link_directories(rona-stage-ui PUBLIC "${RONA_FFMPEG_DEV}/lib")
        target_link_libraries(rona-stage-ui PUBLIC avformat avcodec avutil swscale)
    endif()
endif()

qt_add_executable(rona-stage-mapping WIN32
    app/main.cpp
)
target_link_libraries(rona-stage-mapping PRIVATE rona-stage-ui rona-stage-core Qt6::Widgets)

# Rebrand: the standalone product is "Rona Display" and ships as rona-display.exe.
# The CMake target name and the .rsm JSON format id ("rona-stage-mapping") are kept for
# build-script and document compatibility; only the produced binary name changes.
set_target_properties(rona-stage-mapping PROPERTIES OUTPUT_NAME "rona-display")

# Standalone Stage Mapping carries the same libobs runtime as RONA (agreed direction:
# GPU pipeline for Windows D3D11 and macOS Metal). The build tree shares the staged OBS
# runtime/output folder with rona.exe.
if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.26")
    set(_rona_stage_copy_dir copy_directory_if_different)
else()
    set(_rona_stage_copy_dir copy_directory)
endif()

if(RONA_WITH_OBS AND APPLE AND EXISTS "${RONA_OBS_ROOT}/Frameworks/libobs.framework")
    target_link_options(rona-stage-mapping PRIVATE "-Wl,-rpath,@executable_path/../Frameworks")
    add_custom_command(TARGET rona-stage-mapping POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E ${_rona_stage_copy_dir}
                "${RONA_OBS_ROOT}/Frameworks" "$<TARGET_FILE_DIR:rona-stage-mapping>/../Frameworks"
        COMMENT "Staging OBS frameworks next to rona-stage-mapping")
    add_custom_command(TARGET rona-stage-mapping POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E ${_rona_stage_copy_dir}
                "${RONA_OBS_ROOT}/PlugIns" "$<TARGET_FILE_DIR:rona-stage-mapping>/../PlugIns"
        COMMENT "Staging OBS plugins next to rona-stage-mapping")
elseif(RONA_WITH_OBS AND WIN32 AND EXISTS "${RONA_OBS_ROOT}/lib/obs.lib")
    add_custom_command(TARGET rona-stage-mapping POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E ${_rona_stage_copy_dir}
                "${RONA_OBS_ROOT}/stage" "${CMAKE_BINARY_DIR}"
        COMMENT "Staging OBS runtime into the build tree (standalone Stage Mapping)")
    if(EXISTS "${RONA_OBS_ROOT}/qt/Qt6Core.dll")
        add_custom_command(TARGET rona-stage-mapping POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E ${_rona_stage_copy_dir}
                    "${RONA_OBS_ROOT}/qt" "$<TARGET_FILE_DIR:rona-stage-mapping>"
            COMMENT "Deploying the OBS Qt runtime next to rona-stage-mapping")
    endif()
endif()

add_library(rona-stage-embedded STATIC
    embedded/stage_mapping_dialog.cpp
    embedded/stage_mapping_dialog.h
)
target_include_directories(rona-stage-embedded PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/embedded")
target_link_libraries(rona-stage-embedded PUBLIC
    rona-stage-ui rona-stage-core Qt6::Widgets)
target_include_directories(rona-stage-embedded PRIVATE
    "${CMAKE_SOURCE_DIR}/src")
