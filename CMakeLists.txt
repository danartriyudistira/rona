cmake_minimum_required(VERSION 3.24)
project(rona VERSION 0.2.14 LANGUAGES C CXX)

if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(RONA_NATIVE_OPT "Enable x64 AVX2 / Comet Lake SIMD & Release codegen optimizations" ON)
if(MSVC AND RONA_NATIVE_OPT)
    # Tuned for Intel Core i5-10310U (Comet Lake 4C/8T AVX2 + FMA3, 6 MB L3) + Intel UHD Graphics:
    # Upgrade CMake's default Release `/Ob2` to `/Ob3` without triggering MSVC D9025 warnings,
    # and add `/Oi /Ot /arch:AVX2 /Gy /Gw` + `/OPT:REF /OPT:ICF`.
    string(REPLACE "/Ob2" "/Ob3" CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")
    string(REPLACE "/Ob2" "/Ob3" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    add_compile_options(
        "$<$<CONFIG:Release>:/Oi>"
        "$<$<CONFIG:Release>:/Ot>"
        "$<$<CONFIG:Release>:/arch:AVX2>"
        "$<$<CONFIG:Release>:/Gy>"
        "$<$<CONFIG:Release>:/Gw>"
    )
    add_link_options(
        "$<$<CONFIG:Release>:/OPT:REF>"
        "$<$<CONFIG:Release>:/OPT:ICF>"
    )
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network Svg Xml)
qt_standard_project_setup()

option(RONA_WITH_OBS "Link libobs from the vendored OBS runtime" ON)
option(RONA_WITH_3D "Build the standalone Direct3D 11 3D renderer for Node Editor 3D modules" ON)

# Steinberg ASIO SDK is proprietary/external and is intentionally never committed to this
# repository. Point this cache variable at the extracted SDK root to enable the optional ASIO
# backend in a later build stage, e.g.:
#   -DRONA_ASIO_SDK=C:/Users/<user>/AppData/Local/Rona/asio-sdk/2.3.5/ASIOSDK
set(RONA_ASIO_SDK "" CACHE PATH "External Steinberg ASIO SDK root (not vendored or committed)")
if(RONA_ASIO_SDK AND NOT EXISTS "${RONA_ASIO_SDK}/common/asio.h")
    message(FATAL_ERROR "RONA_ASIO_SDK must point to the extracted ASIOSDK directory containing common/asio.h")
endif()
if(RONA_ASIO_SDK)
    message(STATUS "Rona: external ASIO SDK detected at ${RONA_ASIO_SDK}")
    add_library(rona-asio-sdk STATIC
        "${RONA_ASIO_SDK}/common/asio.cpp"
        "${RONA_ASIO_SDK}/common/combase.cpp"
        "${RONA_ASIO_SDK}/host/asiodrivers.cpp"
        "${RONA_ASIO_SDK}/host/pc/asiolist.cpp")
    target_include_directories(rona-asio-sdk PUBLIC "${RONA_ASIO_SDK}")
    target_compile_definitions(rona-asio-sdk PRIVATE WIN32 _CRT_SECURE_NO_DEPRECATE)
    target_link_libraries(rona-asio-sdk PUBLIC winmm ole32 advapi32)
    set(RONA_HAVE_ASIO ON)
endif()

# Spout2 is BSD-2-Clause and remains an optional external Windows texture-sharing SDK.
set(RONA_SPOUT_SDK "" CACHE PATH "External Spout2 SDK root (not vendored or committed)")
if(RONA_SPOUT_SDK AND EXISTS "${RONA_SPOUT_SDK}/CMakeLists.txt")
    set(SPOUT_BUILD_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SPOUT_BUILD_SPOUTDX ON CACHE BOOL "" FORCE)
    set(SPOUT_BUILD_CMT OFF CACHE BOOL "" FORCE)
    add_subdirectory("${RONA_SPOUT_SDK}" "${CMAKE_BINARY_DIR}/spout-sdk" EXCLUDE_FROM_ALL)
    set(RONA_HAVE_SPOUT ON)
    message(STATUS "Rona: external Spout2 SDK detected at ${RONA_SPOUT_SDK}")
endif()

# vendor/obs layout (see docs/phase-0.md and scripts/bootstrap-obs.ps1):
#   include/   libobs headers for the pinned OBS tag
#   lib/obs.lib
#   stage/     install-root layout: bin/64bit, core/, data/
set(RONA_OBS_ROOT "${CMAKE_SOURCE_DIR}/vendor/obs" CACHE PATH "Vendored OBS runtime")

# Windows: OBS resolves core modules relative to the working directory as ../../core/<module>,
# so the exe lives in <build>/bin/64bit and chdirs there at startup.
# macOS: the exe lives in <build>/bin with OBS Frameworks/PlugIns staged in <build>/ so the
# @executable_path/../Frameworks rpath of libobs and its plugins resolves (same layout as
# Rona.app/Contents/MacOS next to Contents/Frameworks and Contents/PlugIns).
if(APPLE)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
else()
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/64bit")
endif()

# --- audio time-stretching: Bungee (MPL-2.0) + PFFFT -------------------------
# Pitch-preserving rate changes. Bungee is granular, so it also handles frozen
# frames and negative rates (scrub, ping-pong, reverse) without shifting pitch.
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/vendor/bungee/src/Stretcher.cpp")
    message(FATAL_ERROR "vendor/bungee is missing. Run scripts/bootstrap-audio.ps1 first.")
endif()
add_library(rona-pffft STATIC vendor/pffft/pffft.c)
target_include_directories(rona-pffft PUBLIC vendor/pffft)

file(GLOB RONA_BUNGEE_SOURCES "${CMAKE_SOURCE_DIR}/vendor/bungee/src/*.cpp")
add_library(rona-bungee STATIC ${RONA_BUNGEE_SOURCES})
target_include_directories(rona-bungee PUBLIC vendor/bungee)
target_include_directories(rona-bungee PRIVATE vendor/eigen)
target_compile_definitions(rona-bungee PRIVATE
    eigen_assert=BUNGEE_ASSERT1
    EIGEN_DONT_PARALLELIZE=1
    BUNGEE_VERSION="0.0.0")
target_link_libraries(rona-bungee PRIVATE rona-pffft)

# Decode cache + stretcher wrapper. No Qt and no libobs, so the tests can use it.
add_library(rona-audio STATIC
    src/media/audio_pcm.cpp
    src/media/audio_stretch.cpp
    src/media/audio_cache.cpp
    src/media/audio_fft.cpp
    src/media/audio_spectrum.cpp
    src/media/audio_peaks.cpp
    src/media/audio_analysis.cpp
    src/media/audio_warp.cpp
)
target_include_directories(rona-audio PUBLIC src)
target_link_libraries(rona-audio PUBLIC rona-bungee rona-pffft)
if(MSVC AND RONA_NATIVE_OPT)
    # Fast-math SIMD on pure DSP / FFT / granular stretcher targets (keeps strict IEEE NaN checks in rona-core)
    target_compile_options(rona-pffft PRIVATE "$<$<CONFIG:Release>:/fp:fast>")
    target_compile_options(rona-bungee PRIVATE "$<$<CONFIG:Release>:/fp:fast>")
    target_compile_options(rona-audio PRIVATE "$<$<CONFIG:Release>:/fp:fast>")
endif()

# --- Syntetika framework libraries -------------------------------------------
# syntetika-core: headless neutral contracts (transport clock, buffers, module services).
# syntetika-media-core: headless media deck/asset/trim/warp/tempo runtime. Neither target
# may include RONA UI, Qt or OBS headers; RONA is a host that consumes them.
add_library(syntetika-core INTERFACE)
target_include_directories(syntetika-core INTERFACE src)
target_compile_features(syntetika-core INTERFACE cxx_std_20)

add_library(syntetika-media-core STATIC
    src/syntetika/media/media_deck.cpp
    src/syntetika/media/clip_runtime.cpp
    src/syntetika/media/hap_transcode.cpp
    src/syntetika/media/media_optimize.cpp)
target_include_directories(syntetika-media-core PUBLIC src)
target_link_libraries(syntetika-media-core PUBLIC syntetika-core)
target_compile_features(syntetika-media-core PUBLIC cxx_std_20)

# --- Standalone 3D renderer (optional, enabled by default) ---------------------
# Windows uses Direct3D 11; macOS uses the Metal backend in engine3d_metal.ipp.
if(RONA_WITH_3D AND (WIN32 OR APPLE))
    add_library(rona-engine3d STATIC src/engine3d/engine3d.cpp)
    target_include_directories(rona-engine3d PUBLIC src)
    target_include_directories(rona-engine3d PRIVATE vendor/cgltf vendor/stb)
    if(APPLE)
        set_target_properties(rona-engine3d PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
        set_source_files_properties(src/engine3d/engine3d.cpp PROPERTIES LANGUAGE OBJCXX)
        target_link_libraries(rona-engine3d PUBLIC "-framework Foundation" "-framework Metal")
    else()
        target_link_libraries(rona-engine3d PUBLIC d3d11 dxgi d3dcompiler)
    endif()
endif()

# --- Rona's own media source (P1): needs the FFmpeg dev files ----------------
set(RONA_FFMPEG_DEV "${CMAKE_SOURCE_DIR}/vendor/ffmpeg-dev")
if(EXISTS "${RONA_FFMPEG_DEV}/lib/avcodec.lib")
    set(RONA_HAVE_FFMPEG ON)
endif()
# macOS links Rona's native media source against the FFmpeg dylibs OBS already ships in
# vendor/obs/Frameworks; only the FFmpeg 8.1 headers need to be staged in vendor/ffmpeg-dev.
if(APPLE AND EXISTS "${RONA_FFMPEG_DEV}/include/libavcodec/avcodec.h" AND
        EXISTS "${RONA_OBS_ROOT}/Frameworks/libavcodec.dylib")
    set(RONA_HAVE_FFMPEG ON)
endif()

set(RONA_PLATFORM_APP_SOURCES)
if(WIN32)
    list(APPEND RONA_PLATFORM_APP_SOURCES src/rona.rc)
endif()

# Shared libobs host adapter: used by RONA itself and by the Stage Mapping GPU pipeline
# (standalone Stage Mapping starts the same ObsHost as RONA; embedded reuses the running one).
add_library(rona-obs-host STATIC
    src/rona/platform/obs_host.cpp
    src/rona/platform/paths.cpp
)
target_include_directories(rona-obs-host PUBLIC src)
target_compile_features(rona-obs-host PUBLIC cxx_std_20)
target_link_libraries(rona-obs-host PUBLIC Qt6::Core)
if(APPLE)
    # obs_host.cpp uses IOKit power assertions + CoreFoundation on macOS; static library
    # consumers (rona, rona-stage-mapping) must inherit the framework link.
    target_link_libraries(rona-obs-host PUBLIC
        "-framework CoreFoundation"
        "-framework IOKit")
endif()

qt_add_executable(rona WIN32    src/main.cpp
    ${RONA_PLATFORM_APP_SOURCES}
    src/rona/platform/preferences.cpp
    src/rona/platform/preferences.h
    src/rona/platform/midi_output.cpp
    src/rona/platform/midi_output.h
    src/rona/platform/midi_input.cpp
    src/rona/platform/midi_input.h
    src/rona/platform/external_control.cpp
    src/rona/platform/external_control.h
    src/rona/platform/dashboard_server.cpp
    src/rona/platform/dashboard_server.h
    src/rona/platform/resolume_link.cpp
    src/rona/platform/resolume_link.h
    src/rona/platform/asio_backend.cpp
    src/rona/platform/asio_backend.h
    src/rona/platform/mcp_server.cpp
    src/rona/platform/mcp_server.h
    src/rona/platform/spout_sender.h
    src/rona/platform/update_checker.cpp
    src/rona/platform/update_checker.h
    src/rona/platform/update_installer.cpp
    src/rona/platform/update_installer.h
    src/rona/platform/addon_manager.cpp
    src/rona/platform/addon_manager.h
    src/rona/platform/vst_host.cpp
    src/rona/platform/vst_host.h
    src/rona/engine/mix_state.h
    src/rona/engine/composition_source.cpp
    src/extensions/effect/effect_filter.cpp
    src/extensions/effect/effect_filter.h
    src/rona/engine/layer_synth_engine.cpp
    src/rona/engine/layer_synth_engine.h
    src/rona/engine/audio_engine.cpp
    src/rona/engine/audio_engine.h
    src/rona/engine/timeline_lanes.cpp
    src/rona/engine/timeline_lanes.h
    src/rona/engine/media_source.cpp
    src/rona/engine/media_source.h
    src/rona/engine/html_server.cpp
    src/rona/engine/html_server.h
    src/rona/engine/native_audio.cpp
    src/rona/engine/native_audio.h
    src/nodes/runtime/node_graph_source.cpp
    src/nodes/runtime/node_graph_source.h
    src/nodes/modules/visual/source/pop_pattern.cpp
    src/nodes/modules/visual/source/pop_pattern.h
    src/nodes/modules/visual/source/sticker_cutout.cpp
    src/nodes/modules/visual/source/sticker_cutout.h
    src/nodes/modules/visual/source/collage_patchwork.cpp
    src/nodes/modules/visual/source/collage_patchwork.h
    src/nodes/modules/visual/source/diagram_hud.cpp
    src/nodes/modules/visual/source/diagram_hud.h
    src/nodes/runtime/svg_animation.cpp
    src/nodes/runtime/svg_animation.h
    src/nodes/runtime/audio_runtime.cpp
    src/nodes/runtime/audio_runtime.h
    src/nodes/modules/utility/audio_utility_runtime.cpp
    src/nodes/modules/utility/audio_utility_runtime.h
    src/nodes/modules/audio/instrument/bassline_generator/bassline_runtime.cpp
    src/nodes/modules/audio/instrument/bassline_generator/bassline_runtime.h
    src/nodes/runtime/live_audio_telemetry.h
    src/nodes/modules/visual/particles/particle_pipeline.cpp
    src/nodes/modules/visual/particles/particle_pipeline.h
    src/nodes/modules/visual/particles/particle_life.cpp
    src/nodes/modules/visual/particles/particle_life.h
    src/nodes/modules/visual/source/particle_morph.cpp
    src/nodes/modules/visual/source/particle_morph.h
    src/nodes/modules/visual/source/typography.cpp
    src/nodes/modules/visual/source/typography.h
    src/nodes/modules/visual/source/hypercube.cpp
    src/nodes/modules/visual/source/hypercube.h
    src/media/proxy.cpp
    src/media/hap_convert.cpp
    src/media/hap_convert.h
    src/media/media_probe.cpp
    src/media/media_probe.h
    src/media/optimize_job.cpp
    src/media/optimize_job.h
    src/media/cook_job.cpp
    src/media/cook_job.h
    src/rona/ui/audio_clip_panel.cpp
    src/rona/ui/audio_clip_panel.h
    src/rona/ui/timeline_panel.cpp
    src/rona/ui/timeline_panel.h
    src/rona/ui/clip_cell.cpp
    src/rona/ui/code_editor.cpp
    src/rona/ui/code_editor.h
    src/rona/ui/column_header.cpp
    src/rona/ui/dashboard_panel.cpp
    src/rona/ui/dashboard_panel.h
    src/rona/ui/icon_button.cpp
    src/rona/ui/layer_strip.cpp
    src/rona/ui/mini_fader.cpp
    src/rona/ui/file_browser.cpp
    src/rona/ui/file_browser.h
    src/rona/ui/elided_label.h
    src/rona/ui/flat_slider.cpp
    src/rona/ui/flat_slider.h
    src/rona/ui/interact_window.cpp
    src/rona/ui/main_window.cpp
    src/rona/ui/midi_clip_panel.cpp
    src/rona/ui/midi_clip_panel.h
    src/rona/ui/mod_slider.cpp
    src/rona/ui/resolume_theme.h
    src/nodes/editor/node_editor_window.cpp
    src/nodes/editor/node_editor_window.h
    src/rona/ui/output_window.cpp
    src/rona/ui/output_window.h
    src/rona/ui/preferences_dialog.cpp
    src/rona/ui/preferences_dialog.h
    src/rona/ui/preview_display.cpp
    src/rona/ui/raw_presenter.cpp
    src/rona/ui/raw_presenter.h
    src/rona/ui/rotary_knob.cpp
    src/rona/ui/rotary_knob.h
    src/rona/ui/splash_screen.cpp
    src/rona/ui/splash_screen.h
    src/rona/ui/svg_live_editor.cpp
    src/rona/ui/svg_live_editor.h
    src/rona/ui/theme.cpp
    src/rona/ui/theme_editor_dialog.cpp
    src/rona/ui/theme_editor_dialog.h
    src/rona/ui/trim_bar.cpp
)

target_include_directories(rona PRIVATE src)
if(MSVC)
    target_compile_options(rona PRIVATE /bigobj)
endif()
# Build identity shown on the splash screen; the update checker compares this version
# and commit against the latest GitHub release / tag / main commit.
execute_process(
    COMMAND git -C "${CMAKE_SOURCE_DIR}" rev-parse --short HEAD
    OUTPUT_VARIABLE RONA_GIT_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if(NOT RONA_GIT_COMMIT)
    set(RONA_GIT_COMMIT "unknown")
endif()
target_compile_definitions(rona PRIVATE
    RONA_VERSION="${PROJECT_VERSION}"
    RONA_GIT_COMMIT="${RONA_GIT_COMMIT}")
if(APPLE)
    # macOS builds live on the `macos` branch; the splash update checker compares against it.
    target_compile_definitions(rona PRIVATE RONA_UPDATE_BRANCH="macos")
endif()
target_link_libraries(rona PRIVATE Qt6::Widgets Qt6::Network Qt6::Svg Qt6::Xml rona-core rona-audio rona-obs-host)
if(RONA_WITH_3D AND (WIN32 OR APPLE))
    target_link_libraries(rona PRIVATE rona-engine3d)
    target_compile_definitions(rona PRIVATE RONA_HAVE_3D=1)
endif()
if(RONA_HAVE_ASIO)
    target_compile_definitions(rona PRIVATE RONA_HAVE_ASIO=1)
    target_link_libraries(rona PRIVATE rona-asio-sdk)
endif()
if(RONA_HAVE_SPOUT)
    target_compile_definitions(rona PRIVATE RONA_HAVE_SPOUT=1)
    target_link_libraries(rona PRIVATE SpoutDX_static d3d11 dxgi d3dcompiler)
endif()
if(RONA_HAVE_FFMPEG)
    target_compile_definitions(rona PRIVATE RONA_HAVE_FFMPEG=1)
    target_include_directories(rona PRIVATE "${RONA_FFMPEG_DEV}/include")
    if(APPLE)
        # Direct paths to the dylibs staged next to libobs (@rpath resolves @executable_path/../Frameworks).
        target_link_libraries(rona PRIVATE
            "${RONA_OBS_ROOT}/Frameworks/libavformat.dylib"
            "${RONA_OBS_ROOT}/Frameworks/libavcodec.dylib"
            "${RONA_OBS_ROOT}/Frameworks/libavutil.dylib"
            "${RONA_OBS_ROOT}/Frameworks/libswscale.dylib"
            "${RONA_OBS_ROOT}/Frameworks/libswresample.dylib")
    else()
        # Link against the import libs, but run against the libav* DLLs OBS already ships.
        target_link_directories(rona PRIVATE "${RONA_FFMPEG_DEV}/lib")
        target_link_libraries(rona PRIVATE avformat avcodec avutil swscale swresample)
    endif()
endif()
if(WIN32)
    # timeBeginPeriod: keeps the audio engine's sleep-until mixer on a 1 ms grid.
    # d3d11/dxgi/d3dcompiler: non-blocking secondary monitor presenter (raw_presenter.cpp).
    # version: WinAPI file version check used by the Windows in-app updater.
    target_link_libraries(rona PRIVATE winmm d3d11 dxgi d3dcompiler version)
endif()
if(APPLE)
    # CoreMIDI for hardware MIDI in/out; CoreAudio/AudioToolbox for device enumeration.
    target_link_libraries(rona PRIVATE
        "-framework CoreMIDI"
        "-framework CoreFoundation"
        "-framework CoreAudio"
        "-framework AudioToolbox"
        "-framework CoreVideo"
        "-framework IOKit")
endif()
# Video sharing backend: Spout2 on Windows (.cpp), Syphon on macOS (.mm). The Syphon
# framework is the one OBS ships in vendor/obs/Frameworks; headers live in vendor/syphon.
if(APPLE AND EXISTS "${RONA_OBS_ROOT}/Frameworks/Syphon.framework" AND
        EXISTS "${CMAKE_SOURCE_DIR}/vendor/syphon/include/Syphon/SyphonMetalServer.h")
    message(STATUS "Rona: Syphon video output enabled (${RONA_OBS_ROOT}/Frameworks/Syphon.framework)")
    target_sources(rona PRIVATE src/rona/platform/spout_sender.mm)
    set_source_files_properties(src/rona/platform/spout_sender.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_include_directories(rona PRIVATE "${CMAKE_SOURCE_DIR}/vendor/syphon/include")
    target_compile_definitions(rona PRIVATE RONA_HAVE_SYPHON=1)
    target_link_options(rona PRIVATE "-F${RONA_OBS_ROOT}/Frameworks")
    target_link_libraries(rona PRIVATE "-framework Syphon" "-framework Metal" "-framework Foundation")
else()
    target_sources(rona PRIVATE src/rona/platform/spout_sender.cpp)
endif()

# --- core: model and behaviour, no Qt, no OBS, unit-tested --------------------
add_library(rona-core STATIC
    src/rona/project/code_document.cpp
    src/extensions/effect/effect_catalog.cpp
    src/extensions/source/source_catalog.cpp
    src/extensions/source/source_size.cpp
    src/rona/platform/perf_metrics.cpp
    src/rona/domain/types.cpp
    src/rona/domain/model.cpp
    src/rona/domain/undo_snapshot.cpp
    src/rona/domain/clip_graph.cpp
    src/rona/domain/dashboard.cpp
    src/rona/domain/resolume_osc.cpp
    src/rona/domain/modulation.cpp
    src/nodes/modules/midi/midi_clip_tools.cpp
    src/nodes/modules/midi/midi_file.cpp
    src/nodes/modules/midi/midi_sequencer.cpp
    src/nodes/modules/audio/instrument/bassline_generator/bassline_generator.cpp
    src/nodes/modules/midi/midi_fx.cpp
    src/nodes/modules/audio/sequencer/drum_sequencer.cpp
    src/nodes/modules/audio/instrument/drum_player/drum_player.cpp
    src/nodes/modules/audio/shared/syntetika_modules.cpp
    src/nodes/modules/audio/shared/infinite_modules.cpp
    src/nodes/modules/audio/shared/instrument_dsp.cpp
    src/nodes/core/node_graph.cpp
    src/nodes/core/node_registry.cpp
    src/nodes/core/node_spec_builder.cpp
    src/nodes/modules/utility/utility_control.cpp
    src/nodes/modules/visual/source/visual_source_nodes.cpp
    src/nodes/modules/visual/fx/visual_fx_nodes.cpp
    src/nodes/modules/visual/3d/engine3d_nodes.cpp
    src/nodes/modules/visual/3d/generative_geometry.cpp
    src/nodes/modules/visual/3d/generative_geometry.h
    src/nodes/modules/visual/3d/generative_geometry_nodes.cpp
    src/nodes/modules/visual/3d/generative_geometry_nodes.h
    src/nodes/modules/visual/particles/particle_nodes.cpp
    src/nodes/modules/audio/instrument/audio_instrument_nodes.cpp
    src/nodes/modules/audio/fx/audio_fx_nodes.cpp
    src/nodes/modules/utility/utility_nodes.cpp
    src/nodes/modules/midi/midi_nodes.cpp
    src/rona/domain/playback.cpp
    src/rona/domain/clip_index.cpp
    src/rona/domain/gltf_clip.cpp
    src/rona/domain/timeline.cpp
    src/rona/domain/timeline_playback.cpp
    src/rona/domain/clip_runtime_plan.cpp
    src/rona/domain/placement_runtime.cpp
    src/rona/domain/timeline_commands.cpp
    src/rona/domain/cook.cpp
    src/rona/domain/session_controller.cpp
    src/rona/platform/atomic_file.cpp
    src/rona/domain/addon_catalog.cpp
    src/rona/project/project.cpp
    src/rona/domain/transform.cpp
    vendor/miniz/miniz.c
    vendor/miniz/miniz_tdef.c
    vendor/miniz/miniz_tinfl.c
    vendor/miniz/miniz_zip.c
)
target_include_directories(rona-core PUBLIC src vendor vendor/miniz)
target_compile_features(rona-core PUBLIC cxx_std_20)
if(RONA_WITH_3D AND (WIN32 OR APPLE))
    target_compile_definitions(rona-core PUBLIC RONA_HAVE_3D=1)
endif()
target_link_libraries(rona-core PUBLIC syntetika-media-core)

# --- Rona Display (experimental, opt-in; excluded from v0.2.14 release) ----
# Shared headless core + standalone executable + embedded Advanced Display dialog.
option(RONA_WITH_DISPLAY "Build Rona Display / Advanced Display (experimental)" OFF)
if(RONA_WITH_DISPLAY)
    add_subdirectory(packages/stage-mapping)
    target_link_libraries(rona PRIVATE rona-stage-core rona-stage-ui rona-stage-embedded)
    target_compile_definitions(rona PRIVATE RONA_HAVE_DISPLAY=1)
endif()

set(RONA_TEST_SOURCES
    src/nodes/modules/visual/source/pop_pattern.cpp
    src/nodes/modules/visual/source/pop_pattern.h
    src/nodes/modules/visual/source/sticker_cutout.cpp
    src/nodes/modules/visual/source/sticker_cutout.h
    src/nodes/modules/visual/source/collage_patchwork.cpp
    src/nodes/modules/visual/source/collage_patchwork.h
    src/nodes/modules/visual/source/diagram_hud.cpp
    src/nodes/modules/visual/source/diagram_hud.h
    tests/core_model_test.cpp
    tests/audio_stretch_test.cpp
    tests/syntetika_media_test.cpp
    tests/clip_graph_test.cpp
    tests/addon_manager_test.cpp
    tests/foundation_test.cpp
    tests/generative_geometry_test.cpp
)
if(RONA_WITH_DISPLAY)
    list(APPEND RONA_TEST_SOURCES packages/stage-mapping/tests/stage_mapping_test.cpp)
endif()
if(RONA_WITH_3D AND (WIN32 OR APPLE))
    list(APPEND RONA_TEST_SOURCES tests/engine3d_test.cpp)
endif()
set(RONA_ADDON_TEST_SOURCES
    src/rona/platform/addon_manager.cpp
    src/rona/platform/addon_manager.h
    src/rona/platform/paths.cpp
)
add_executable(rona-tests
    ${RONA_TEST_SOURCES}
    ${RONA_ADDON_TEST_SOURCES}
    vendor/catch2/catch_amalgamated.cpp
)
target_link_libraries(rona-tests PRIVATE rona-core rona-audio
    Qt6::Core Qt6::Network Qt6::Gui)
if(RONA_WITH_DISPLAY)
    target_link_libraries(rona-tests PRIVATE rona-stage-core)
endif()
if(RONA_WITH_3D AND (WIN32 OR APPLE))
    target_link_libraries(rona-tests PRIVATE rona-engine3d)
    target_compile_definitions(rona-tests PRIVATE RONA_HAVE_3D=1)
endif()
target_include_directories(rona-tests PRIVATE vendor/catch2 tests)
target_compile_definitions(rona-tests PRIVATE RONA_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# Headless micro-benchmark for module load analysis (see docs/performance.md).
add_executable(rona-bench benchmarks/rona_bench.cpp)
target_link_libraries(rona-bench PRIVATE rona-core rona-audio)

# Deterministic generator for the bundled showcase/benchmark project.
add_executable(rona-demo-project EXCLUDE_FROM_ALL tools/demo_project.cpp)
target_link_libraries(rona-demo-project PRIVATE rona-core)

enable_testing()
add_test(NAME core-tests COMMAND rona-tests)
add_test(NAME framework-boundaries
    COMMAND ${CMAKE_COMMAND}
            -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
            -P ${CMAKE_SOURCE_DIR}/cmake/check_framework_boundaries.cmake)

if(RONA_WITH_OBS AND APPLE AND EXISTS "${RONA_OBS_ROOT}/Frameworks/libobs.framework")
    message(STATUS "Rona: linking libobs from ${RONA_OBS_ROOT}/Frameworks")
    target_compile_definitions(rona-obs-host PUBLIC RONA_HAVE_OBS=1)
    target_include_directories(rona-obs-host PUBLIC "${RONA_OBS_ROOT}/include")
    target_link_libraries(rona-obs-host PUBLIC "${RONA_OBS_ROOT}/Frameworks/libobs.framework")
    target_link_options(rona PRIVATE "-Wl,-rpath,@executable_path/../Frameworks")

    set(RONA_OBS_STAGE_DIR "$<TARGET_FILE_DIR:rona>/..")
    add_custom_command(TARGET rona POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${RONA_OBS_ROOT}/Frameworks" "${RONA_OBS_STAGE_DIR}/Frameworks"
        COMMENT "Staging OBS frameworks into the build tree")
    add_custom_command(TARGET rona POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${RONA_OBS_ROOT}/PlugIns" "${RONA_OBS_STAGE_DIR}/PlugIns"
        COMMENT "Staging OBS plugins into the build tree")
    add_custom_command(TARGET rona POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_SOURCE_DIR}/resources" "$<TARGET_FILE_DIR:rona>/resources"
        COMMENT "Copying Rona resources next to the rona binary")
elseif(RONA_WITH_OBS AND EXISTS "${RONA_OBS_ROOT}/lib/obs.lib")
    message(STATUS "Rona: linking libobs from ${RONA_OBS_ROOT}")
    target_compile_definitions(rona-obs-host PUBLIC RONA_HAVE_OBS=1)
    target_include_directories(rona-obs-host PUBLIC "${RONA_OBS_ROOT}/include")
    target_link_libraries(rona-obs-host PUBLIC "${RONA_OBS_ROOT}/lib/obs.lib")

    # Run straight from the build tree: stage the whole OBS install root, then deploy Qt.
    add_custom_command(TARGET rona POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${RONA_OBS_ROOT}/stage" "${CMAKE_BINARY_DIR}"
        COMMENT "Staging OBS runtime into the build tree")

    add_custom_command(TARGET rona POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_SOURCE_DIR}/resources" "$<TARGET_FILE_DIR:rona>/resources"
        COMMENT "Copying Rona resources next to rona.exe")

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

    # OBS's Qt runtime ships platform/image plugins but not the TLS backend. Deploy
    # Schannel (system TLS, no OpenSSL DLLs) for Qt HTTPS networking.
    if(WIN32)
        get_target_property(_rona_qmake Qt6::qmake IMPORTED_LOCATION)
        if(_rona_qmake)
            get_filename_component(_rona_qt_bin "${_rona_qmake}" DIRECTORY)
            set(_rona_qt_tls "${_rona_qt_bin}/../plugins/tls")
            if(EXISTS "${_rona_qt_tls}/qschannelbackend.dll")
                add_custom_command(TARGET rona POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E make_directory
                            "$<TARGET_FILE_DIR:rona>/tls"
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                            "${_rona_qt_tls}/qschannelbackend.dll"
                            "$<TARGET_FILE_DIR:rona>/tls/"
                    COMMENT "Deploying the Qt Schannel TLS backend")
            endif()
        endif()
    endif()
else()
    message(WARNING "Rona: building UI shell only (run scripts/bootstrap-obs.ps1 first)")
endif()

if(APPLE AND NOT (RONA_WITH_OBS AND EXISTS "${RONA_OBS_ROOT}/Frameworks/libobs.framework"))
    add_custom_command(TARGET rona POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_SOURCE_DIR}/resources" "$<TARGET_FILE_DIR:rona>/resources"
        COMMENT "Copying Rona resources next to the rona binary")
endif()

# Bundle the default showcase project next to the app resources when present, so a fresh
# install can open it automatically on first launch (also picked up by package-macos.sh).
# The helper script skips silently while the demo project is being authored/recreated.
add_custom_command(TARGET rona POST_BUILD
    COMMAND ${CMAKE_COMMAND}
            "-DSRC=${CMAKE_SOURCE_DIR}/library/projects/Rona Demo V020.rona"
            "-DDST=$<TARGET_FILE_DIR:rona>/resources/projects/Rona Demo V020.rona"
            -P "${CMAKE_SOURCE_DIR}/cmake/stage_default_project.cmake"
    COMMENT "Staging default project (Rona Demo V020) if present")

# Default/demo assets live inside the app bundle resources (resources/demo), never as a
# loose folder beside the installer.
add_custom_command(TARGET rona POST_BUILD
    COMMAND ${CMAKE_COMMAND}
            "-DSRC=${CMAKE_SOURCE_DIR}/media/demo"
            "-DDST=$<TARGET_FILE_DIR:rona>/resources/demo"
            -P "${CMAKE_SOURCE_DIR}/cmake/stage_demo_assets.cmake"
    COMMENT "Staging default/demo assets into app resources")
