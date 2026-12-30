# Rona Stage Mapping — in-repo package.
# rona-stage-core is headless (no Qt, no OBS) and shared by:
#   - rona-stage-mapping  (Standalone Mode executable)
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
target_link_libraries(rona-stage-ui PUBLIC rona-stage-core Qt6::Widgets Qt6::Network)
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
