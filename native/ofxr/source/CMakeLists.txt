cmake_minimum_required(VERSION 3.24)

project(XRFrameGenerationBridge VERSION 0.401.0 LANGUAGES CXX)

if(MSVC)
    # API layers are injected into hosts that can preload an older game-local
    # MSVCP140.dll. Initialize mutex/CV storage through that loaded runtime
    # instead of relying on the newer toolset's constexpr representation.
    add_compile_definitions(_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
endif()

option(XRFG_BUILD_LAYER "Build the Windows OpenXR API layer" ON)
option(XRFG_BUILD_TESTS "Build the core test executable" ON)
option(XRFG_BUILD_STANDALONE "Build the Windows standalone tray launcher" ON)

set(XRFG_OPENXR_SDK_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/external/OpenXR-SDK"
    CACHE PATH
    "Path to Khronos OpenXR-SDK containing include/openxr/openxr.h")

# OpenVR headers. The layer needs them to read what SteamVR's compositor
# actually scanned out - no OpenXR call reports it. Like the FidelityFX SDK
# the checkout is not committed; nothing from OpenVR is redistributed, since
# openvr_api.dll is loaded from the SteamVR installation at run time.
set(XRFG_OPENVR_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/openvr"
    CACHE PATH "Directory containing openvr.h")

# Vulkan headers, vendored like the OpenXR ones: the layer takes every Vulkan
# entry point from the application's own loader at run time and links nothing.
set(XRFG_VULKAN_INCLUDE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/external/Vulkan-Headers/include"
    CACHE PATH
    "Directory containing vulkan/vulkan.h")

set(XRFG_FIDELITYFX_SDK_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/external/FidelityFX-SDK-v1.1.4/sdk"
    CACHE PATH
    "Path to the pinned AMD FidelityFX SDK v1.1.4 source tree")

set(XRFG_NVIDIA_OPTICAL_FLOW_SDK_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/external/NVIDIA-Optical-Flow-SDK-5.0.7/Optical_Flow_SDK_5.0.7"
    CACHE PATH
    "Path to the NVIDIA Optical Flow SDK 5.0.7 root")

add_library(xrfg_core STATIC
    src/core/diagnostic_overlay_model.cpp
    src/core/fps_overlay_model.cpp
    src/core/image.cpp
    src/core/latency_control.cpp
    src/core/optical_flow.cpp
    src/core/pose.cpp)
target_include_directories(xrfg_core PUBLIC include)
target_compile_features(xrfg_core PUBLIC cxx_std_20)

add_executable(xrfg_reference src/reference/main.cpp)
target_link_libraries(xrfg_reference PRIVATE xrfg_core)

if(MSVC)
    foreach(target xrfg_core xrfg_reference)
        target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endforeach()
endif()

if(XRFG_BUILD_TESTS)
    enable_testing()
    add_executable(xrfg_core_tests tests/core_tests.cpp)
    target_link_libraries(xrfg_core_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_core_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_core_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_core_tests COMMAND xrfg_core_tests)
    # DCS Control (0292): where the SteamVR presenter hands over.
    add_executable(xrfg_compositor_pacing_tests tests/compositor_pacing_tests.cpp)
    target_link_libraries(xrfg_compositor_pacing_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_compositor_pacing_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_compositor_pacing_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_compositor_pacing_tests COMMAND xrfg_compositor_pacing_tests)
    add_executable(xrfg_fps_overlay_tests tests/fps_overlay_tests.cpp)
    target_link_libraries(xrfg_fps_overlay_tests PRIVATE xrfg_core)
    add_test(NAME xrfg_fps_overlay_tests COMMAND xrfg_fps_overlay_tests)
    # DCS VR Control diagnostic panel model.
    add_executable(xrfg_diagnostic_overlay_tests tests/diagnostic_overlay_tests.cpp)
    target_link_libraries(xrfg_diagnostic_overlay_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_diagnostic_overlay_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_diagnostic_overlay_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_diagnostic_overlay_tests COMMAND xrfg_diagnostic_overlay_tests)
    # DCS Control (0227, GitHub #71): joystick buttons for the in-flight keys.
    add_executable(xrfg_joystick_binding_tests tests/joystick_binding_tests.cpp)
    target_link_libraries(xrfg_joystick_binding_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_joystick_binding_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_joystick_binding_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_joystick_binding_tests COMMAND xrfg_joystick_binding_tests)
    # SteamVR's folder with letters outside ASCII.
    add_executable(xrfg_openvr_paths_tests tests/openvr_paths_tests.cpp)
    target_link_libraries(xrfg_openvr_paths_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_openvr_paths_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_openvr_paths_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_openvr_paths_tests COMMAND xrfg_openvr_paths_tests)
    # DCS Control (0228, GitHub #68): the frame generation key's modes.
    add_executable(xrfg_fg_mode_key_tests tests/fg_mode_key_tests.cpp)
    target_link_libraries(xrfg_fg_mode_key_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_fg_mode_key_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_fg_mode_key_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_fg_mode_key_tests COMMAND xrfg_fg_mode_key_tests)
    # DCS VR Control latency controls: 3X release delay, told display time,
    # adaptive 2X/3X.
    add_executable(xrfg_latency_control_tests tests/latency_control_tests.cpp)
    target_link_libraries(xrfg_latency_control_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_latency_control_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_latency_control_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_latency_control_tests COMMAND xrfg_latency_control_tests)
    foreach(XRFG_DCS_TEST IN ITEMS triple_depth_tests refresh_rate_change_tests)
        add_executable(xrfg_${XRFG_DCS_TEST} tests/${XRFG_DCS_TEST}.cpp)
        target_link_libraries(xrfg_${XRFG_DCS_TEST} PRIVATE xrfg_core)
        if(MSVC)
            target_compile_options(xrfg_${XRFG_DCS_TEST} PRIVATE /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_${XRFG_DCS_TEST} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME xrfg_${XRFG_DCS_TEST} COMMAND xrfg_${XRFG_DCS_TEST})
    endforeach()
    # DCS Control (0160): free cadence's planner.
    add_executable(xrfg_free_cadence_tests tests/free_cadence_tests.cpp)
    target_link_libraries(xrfg_free_cadence_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_free_cadence_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_free_cadence_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_free_cadence_tests COMMAND xrfg_free_cadence_tests)
    # DCS Control (0210): free cadence's slots.
    add_executable(xrfg_free_slots_tests tests/free_slots_tests.cpp)
    target_link_libraries(xrfg_free_slots_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_free_slots_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_free_slots_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_free_slots_tests COMMAND xrfg_free_slots_tests)
    # DCS Control (0224): the pose drift diagnostic's math and window.
    add_executable(xrfg_pose_drift_tests tests/pose_drift_tests.cpp)
    target_link_libraries(xrfg_pose_drift_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_pose_drift_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_pose_drift_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_pose_drift_tests COMMAND xrfg_pose_drift_tests)
    # "Fast head-turn compensation" (docs/EDGE_LEAD.md): the forecast of the head's turn and the block that tells the other layers of it.
    add_executable(xrfg_edge_lead_tests tests/edge_lead_tests.cpp)
    target_include_directories(xrfg_edge_lead_tests PRIVATE include)
    target_compile_features(xrfg_edge_lead_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(xrfg_edge_lead_tests PRIVATE /W4 /WX /permissive- /EHsc)
        target_compile_definitions(xrfg_edge_lead_tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME xrfg_edge_lead_tests COMMAND xrfg_edge_lead_tests)
    # DCS Control (0190): the frame contract's reader.
    add_executable(xrfg_frame_contract_tests tests/frame_contract_tests.cpp)
    target_link_libraries(xrfg_frame_contract_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_frame_contract_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_frame_contract_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_frame_contract_tests COMMAND xrfg_frame_contract_tests)

    add_executable(xrfg_optical_flow_tests tests/optical_flow_tests.cpp)
    target_link_libraries(xrfg_optical_flow_tests PRIVATE xrfg_core)
    if(MSVC)
        target_compile_options(xrfg_optical_flow_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_optical_flow_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_test(NAME xrfg_optical_flow_tests COMMAND xrfg_optical_flow_tests)
endif()

if(WIN32 AND XRFG_BUILD_LAYER)
    if(NOT EXISTS "${XRFG_OPENXR_SDK_ROOT}/include/openxr/openxr.h" OR
       NOT EXISTS "${XRFG_OPENXR_SDK_ROOT}/include/openxr/openxr_platform_defines.h" OR
       NOT EXISTS "${XRFG_OPENXR_SDK_ROOT}/include/openxr/openxr_loader_negotiation.h" OR
       NOT EXISTS "${XRFG_OPENXR_SDK_ROOT}/include/openxr/openxr_platform.h")
        message(FATAL_ERROR
            "XRFG_OPENXR_SDK_ROOT must point to the required Khronos OpenXR-SDK generated headers")
    endif()

    find_program(XRFG_FXC_EXECUTABLE fxc.exe
        HINTS
            "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64")
    if(NOT XRFG_FXC_EXECUTABLE)
        message(FATAL_ERROR "fxc.exe from the Windows SDK is required for frame-synthesis shaders")
    endif()

    set(XRFG_FIDELITYFX_INCLUDE_DIR
        "${XRFG_FIDELITYFX_SDK_ROOT}/include")
    set(XRFG_FIDELITYFX_LIBRARY_DIR
        "${XRFG_FIDELITYFX_SDK_ROOT}/bin/ffx_sdk")
    set(XRFG_FIDELITYFX_OPTICALFLOW_LIBRARY
        "${XRFG_FIDELITYFX_LIBRARY_DIR}/ffx_opticalflow_x64.lib")
    set(XRFG_FIDELITYFX_DX12_LIBRARY
        "${XRFG_FIDELITYFX_LIBRARY_DIR}/ffx_backend_dx12_x64.lib")
    if(NOT EXISTS "${XRFG_FIDELITYFX_INCLUDE_DIR}/FidelityFX/host/ffx_opticalflow.h" OR
       NOT EXISTS "${XRFG_FIDELITYFX_INCLUDE_DIR}/FidelityFX/host/backends/dx12/ffx_dx12.h" OR
       NOT EXISTS "${XRFG_FIDELITYFX_OPTICALFLOW_LIBRARY}" OR
       NOT EXISTS "${XRFG_FIDELITYFX_DX12_LIBRARY}")
        message(FATAL_ERROR
            "Pinned FidelityFX SDK v1.1.4 headers and Release DX12/Optical Flow libraries are required")
    endif()

    set(XRFG_NVIDIA_OPTICAL_FLOW_INCLUDE_DIR
        "${XRFG_NVIDIA_OPTICAL_FLOW_SDK_ROOT}/NvOFInterface")
    if(NOT EXISTS "${XRFG_NVIDIA_OPTICAL_FLOW_INCLUDE_DIR}/nvOpticalFlowCommon.h" OR
       NOT EXISTS "${XRFG_NVIDIA_OPTICAL_FLOW_INCLUDE_DIR}/nvOpticalFlowD3D12.h")
        message(FATAL_ERROR
            "NVIDIA Optical Flow SDK 5.0.7 interface headers are required")
    endif()

    set(XRFG_GENERATED_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated-shaders")
    set(XRFG_PACK_INPUT_HEADER "${XRFG_GENERATED_SHADER_DIR}/pack_flow_input_shader.hpp")
    set(XRFG_FULLSCREEN_VERTEX_HEADER "${XRFG_GENERATED_SHADER_DIR}/fullscreen_vertex_shader.hpp")
    set(XRFG_SYNTHESIZE_PIXEL_HEADER "${XRFG_GENERATED_SHADER_DIR}/synthesize_midpoint_pixel_shader.hpp")
    set(XRFG_GAME_MOTION_SYNTHESIZE_PIXEL_HEADER "${XRFG_GENERATED_SHADER_DIR}/game_motion_synthesize_midpoint_pixel_shader.hpp")
    set(XRFG_NVIDIA_PACK_INPUT_HEADER "${XRFG_GENERATED_SHADER_DIR}/nvidia_pack_flow_input_shader.hpp")
    set(XRFG_NVIDIA_PACK_LUMA_INPUT_HEADER "${XRFG_GENERATED_SHADER_DIR}/nvidia_pack_luma_input_shader.hpp")
    set(XRFG_NVIDIA_SYNTHESIZE_PIXEL_HEADER "${XRFG_GENERATED_SHADER_DIR}/nvidia_synthesize_midpoint_pixel_shader.hpp")
    set(XRFG_NVIDIA_BIDIRECTIONAL_SYNTHESIZE_PIXEL_HEADER "${XRFG_GENERATED_SHADER_DIR}/nvidia_bidirectional_synthesize_midpoint_pixel_shader.hpp")
    set(XRFG_NVIDIA_FAST_SYNTHESIZE_PIXEL_HEADER "${XRFG_GENERATED_SHADER_DIR}/nvidia_fast_synthesize_midpoint_pixel_shader.hpp")
    set(XRFG_NVIDIA_FAST_BIDIRECTIONAL_SYNTHESIZE_PIXEL_HEADER "${XRFG_GENERATED_SHADER_DIR}/nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader.hpp")
    set(XRFG_NVIDIA_TRIPLE_PIXEL_HEADER "${XRFG_GENERATED_SHADER_DIR}/nvidia_triple_synthesize_midpoint_pixel_shader.hpp")
    set(XRFG_NVIDIA_TRIPLE_BIDIRECTIONAL_PIXEL_HEADER "${XRFG_GENERATED_SHADER_DIR}/nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader.hpp")
    set(XRFG_NVIDIA_TRIPLE_FAST_PIXEL_HEADER "${XRFG_GENERATED_SHADER_DIR}/nvidia_triple_fast_synthesize_midpoint_pixel_shader.hpp")
    set(XRFG_NVIDIA_TRIPLE_FAST_BIDIRECTIONAL_PIXEL_HEADER "${XRFG_GENERATED_SHADER_DIR}/nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader.hpp")
    # DCS VR Control (0010): the smooth cursor's detection.
    set(XRFG_CURSOR_BEGIN_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_begin_shader.hpp")
    set(XRFG_CURSOR_MOTION_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_motion_shader.hpp")
    set(XRFG_CURSOR_ARGUMENTS_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_arguments_shader.hpp")
    set(XRFG_CURSOR_SEARCH_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_search_shader.hpp")
    set(XRFG_CURSOR_PICK_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_pick_shader.hpp") # DCS Control (0082)
    set(XRFG_CURSOR_VERIFY_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_verify_shader.hpp")
    set(XRFG_CURSOR_GATE_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_gate_shader.hpp")
    set(XRFG_CURSOR_CAPTURE_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_capture_shader.hpp")
    # Foveated layers, round 4: the periphery layer follows the focus layer's cursor (CursorImportCS).
    set(XRFG_CURSOR_IMPORT_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_import_shader.hpp")
    # Foveated layers, round 8: the passes that read the frames, for a periphery layer (XRFG_CURSOR_ENLARGE).
    set(XRFG_CURSOR_MOTION_ENLARGED_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_motion_enlarged_shader.hpp")
    set(XRFG_CURSOR_SEARCH_ENLARGED_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_search_enlarged_shader.hpp")
    set(XRFG_CURSOR_PICK_ENLARGED_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_pick_enlarged_shader.hpp")
    set(XRFG_CURSOR_VERIFY_ENLARGED_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_verify_enlarged_shader.hpp")
    set(XRFG_CURSOR_REGION_VERTEX_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_region_vertex_shader.hpp")
    set(XRFG_CURSOR_COMPOSITE_PIXEL_HEADER "${XRFG_GENERATED_SHADER_DIR}/cursor_composite_pixel_shader.hpp")
    # DCS Control (0031): the cockpit mask's resample, and the compositions
    # with the mask compiled in (XRFG_COCKPIT_MASK=1), used only for a pair
    # that binds one: without a mask the composition runs the shaders above,
    # as before 0031.
    set(XRFG_COCKPIT_MASK_RESAMPLE_HEADER "${XRFG_GENERATED_SHADER_DIR}/cockpit_mask_resample_shader.hpp")
    set(XRFG_COCKPIT_MASK_VARIANTS
        SynthesizeMidpointPS synthesize_midpoint_pixel_shader
        SynthesizeNvidiaMidpointPS nvidia_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaBidirectionalMidpointPS nvidia_bidirectional_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaFastMidpointPS nvidia_fast_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaFastBidirectionalMidpointPS nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaTripleMidpointPS nvidia_triple_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaTripleBidirectionalMidpointPS nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaTripleFastMidpointPS nvidia_triple_fast_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaTripleFastBidirectionalMidpointPS nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader)
    set(XRFG_COCKPIT_MASK_HEADERS)
    set(XRFG_COCKPIT_MASK_COMMANDS)
    list(LENGTH XRFG_COCKPIT_MASK_VARIANTS XRFG_COCKPIT_MASK_VARIANT_LENGTH)
    math(EXPR XRFG_COCKPIT_MASK_VARIANT_LAST "${XRFG_COCKPIT_MASK_VARIANT_LENGTH} - 1")
    foreach(XRFG_INDEX RANGE 0 ${XRFG_COCKPIT_MASK_VARIANT_LAST} 2)
        math(EXPR XRFG_NAME_INDEX "${XRFG_INDEX} + 1")
        list(GET XRFG_COCKPIT_MASK_VARIANTS ${XRFG_INDEX} XRFG_ENTRY)
        list(GET XRFG_COCKPIT_MASK_VARIANTS ${XRFG_NAME_INDEX} XRFG_NAME)
        set(XRFG_HEADER "${XRFG_GENERATED_SHADER_DIR}/${XRFG_NAME}_masked.hpp")
        list(APPEND XRFG_COCKPIT_MASK_HEADERS "${XRFG_HEADER}")
        list(APPEND XRFG_COCKPIT_MASK_COMMANDS
            COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E ${XRFG_ENTRY}
                /D XRFG_COCKPIT_MASK=1
                /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
                /Fh "${XRFG_HEADER}" /Vn g_xrfg_${XRFG_NAME}_masked
                "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl")
    endforeach()
    # DCS Control (0057): the NVIDIA compositions (0033 listed them for its
    # still-tile variants, which are gone with [ofxr] fast_composition); the
    # DCS motion variants below are made of each.
    set(XRFG_NVIDIA_COMPOSITION_VARIANTS
        SynthesizeNvidiaMidpointPS nvidia_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaBidirectionalMidpointPS nvidia_bidirectional_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaFastMidpointPS nvidia_fast_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaFastBidirectionalMidpointPS nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaTripleMidpointPS nvidia_triple_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaTripleBidirectionalMidpointPS nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaTripleFastMidpointPS nvidia_triple_fast_synthesize_midpoint_pixel_shader
        SynthesizeNvidiaTripleFastBidirectionalMidpointPS nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader)
    list(LENGTH XRFG_NVIDIA_COMPOSITION_VARIANTS XRFG_NVIDIA_COMPOSITION_VARIANT_LENGTH)
    math(EXPR XRFG_NVIDIA_COMPOSITION_VARIANT_LAST "${XRFG_NVIDIA_COMPOSITION_VARIANT_LENGTH} - 1")
    # DCS Control (0035): the compositions with the cockpit depth compiled in
    # as well (XRFG_COCKPIT_DEPTH=1), and
    # the depth's resample, used only with [ofxr] cockpit_depth for a pair
    # whose frames carry depth: every other pair runs the shaders above,
    # byte for byte as before 0035. Their own command, so the build compiles
    # them beside the others.
    set(XRFG_COCKPIT_DEPTH_RESAMPLE_HEADER "${XRFG_GENERATED_SHADER_DIR}/cockpit_mask_resample_depth_shader.hpp")
    set(XRFG_COCKPIT_DEPTH_HEADERS "${XRFG_COCKPIT_DEPTH_RESAMPLE_HEADER}")
    set(XRFG_COCKPIT_DEPTH_COMMANDS
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CockpitMaskResampleCS
            /D XRFG_COCKPIT_DEPTH=1
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_COCKPIT_DEPTH_RESAMPLE_HEADER}" /Vn g_xrfg_cockpit_mask_resample_depth_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/cockpit_mask.hlsl")
    foreach(XRFG_INDEX RANGE 0 ${XRFG_COCKPIT_MASK_VARIANT_LAST} 2)
        math(EXPR XRFG_NAME_INDEX "${XRFG_INDEX} + 1")
        list(GET XRFG_COCKPIT_MASK_VARIANTS ${XRFG_INDEX} XRFG_ENTRY)
        list(GET XRFG_COCKPIT_MASK_VARIANTS ${XRFG_NAME_INDEX} XRFG_NAME)
        # DCS Control (0057): without 0033's still-tile variant.
        set(XRFG_HEADER "${XRFG_GENERATED_SHADER_DIR}/${XRFG_NAME}_masked_depth.hpp")
        list(APPEND XRFG_COCKPIT_DEPTH_HEADERS "${XRFG_HEADER}")
        list(APPEND XRFG_COCKPIT_DEPTH_COMMANDS
            COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E ${XRFG_ENTRY}
                /D XRFG_COCKPIT_MASK=1 /D XRFG_COCKPIT_DEPTH=1
                /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
                /Fh "${XRFG_HEADER}" /Vn g_xrfg_${XRFG_NAME}_masked_depth
                "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl")
    endforeach()
    add_custom_command(
        OUTPUT ${XRFG_COCKPIT_DEPTH_HEADERS}
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
        ${XRFG_COCKPIT_DEPTH_COMMANDS}
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/cockpit_mask.hlsl"
        VERBATIM)
    # DCS Control (0282): the head-mesh pass over a composed view, and the tiles it is drawn in.
    set(XRFG_HEAD_MESH_HEADER "${XRFG_GENERATED_SHADER_DIR}/head_mesh_pixel_shader.hpp")
    set(XRFG_HEAD_MESH_TILES_HEADER "${XRFG_GENERATED_SHADER_DIR}/head_mesh_tiles_vertex_shader.hpp")
    add_custom_command(
        OUTPUT "${XRFG_HEAD_MESH_HEADER}" "${XRFG_HEAD_MESH_TILES_HEADER}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E HeadMeshPS
            /D XRFG_COCKPIT_MASK=1 /D XRFG_COCKPIT_DEPTH=1
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_HEAD_MESH_HEADER}" /Vn g_xrfg_head_mesh_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/head_mesh.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T vs_5_1 /E HeadMeshTilesVS
            /D XRFG_COCKPIT_MASK=1 /D XRFG_COCKPIT_DEPTH=1
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_HEAD_MESH_TILES_HEADER}" /Vn g_xrfg_head_mesh_tiles_vertex_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/head_mesh.hlsl"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/head_mesh.hlsl"
        VERBATIM)
    # DCS Control (0036): the NVIDIA compositions with DCS's motion vectors
    # compiled in as well (XRFG_DCS_MOTION=1, always with the mask: masked or
    # with depth), and the MVs' resample
    # and scatter (dcs_motion.hlsl), used only with [ofxr] dcs_motion for a
    # pair whose current frame carries proven MVs: every other pair runs the
    # shaders above, byte for byte as before 0036. One command per suffix, so
    # the build compiles them side by side.
    set(XRFG_DCS_MOTION_RESAMPLE_HEADER "${XRFG_GENERATED_SHADER_DIR}/dcs_motion_resample_shader.hpp")
    set(XRFG_DCS_MOTION_SCATTER_HEADER "${XRFG_GENERATED_SHADER_DIR}/dcs_motion_scatter_shader.hpp")
    # DCS Control (0130): dcs_motion_cover's reach flag (DcsMotionNearCS).
    set(XRFG_DCS_MOTION_NEAR_HEADER "${XRFG_GENERATED_SHADER_DIR}/dcs_motion_near_shader.hpp")
    add_custom_command(
        OUTPUT "${XRFG_DCS_MOTION_RESAMPLE_HEADER}" "${XRFG_DCS_MOTION_SCATTER_HEADER}" "${XRFG_DCS_MOTION_NEAR_HEADER}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E DcsMotionResampleCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_DCS_MOTION_RESAMPLE_HEADER}" /Vn g_xrfg_dcs_motion_resample_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/dcs_motion.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E DcsMotionScatterCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_DCS_MOTION_SCATTER_HEADER}" /Vn g_xrfg_dcs_motion_scatter_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/dcs_motion.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E DcsMotionNearCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_DCS_MOTION_NEAR_HEADER}" /Vn g_xrfg_dcs_motion_near_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/dcs_motion.hlsl"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/dcs_motion.hlsl"
        VERBATIM)
    set(XRFG_DCS_MOTION_HEADERS "${XRFG_DCS_MOTION_RESAMPLE_HEADER}" "${XRFG_DCS_MOTION_SCATTER_HEADER}"
        "${XRFG_DCS_MOTION_NEAR_HEADER}")
    # DCS Control (0057): without 0033's still-tile variants.
    foreach(XRFG_SUFFIX _masked_motion _masked_depth_motion)
        if(XRFG_SUFFIX MATCHES "_depth_")
            set(XRFG_DEPTH 1)
        else()
            set(XRFG_DEPTH 0)
        endif()
        set(XRFG_SUFFIX_HEADERS)
        set(XRFG_SUFFIX_COMMANDS)
        foreach(XRFG_INDEX RANGE 0 ${XRFG_NVIDIA_COMPOSITION_VARIANT_LAST} 2)
            math(EXPR XRFG_NAME_INDEX "${XRFG_INDEX} + 1")
            list(GET XRFG_NVIDIA_COMPOSITION_VARIANTS ${XRFG_INDEX} XRFG_ENTRY)
            list(GET XRFG_NVIDIA_COMPOSITION_VARIANTS ${XRFG_NAME_INDEX} XRFG_NAME)
            set(XRFG_HEADER "${XRFG_GENERATED_SHADER_DIR}/${XRFG_NAME}${XRFG_SUFFIX}.hpp")
            list(APPEND XRFG_SUFFIX_HEADERS "${XRFG_HEADER}")
            list(APPEND XRFG_SUFFIX_COMMANDS
                COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E ${XRFG_ENTRY}
                    /D XRFG_COCKPIT_MASK=1 /D XRFG_COCKPIT_DEPTH=${XRFG_DEPTH}
                    /D XRFG_DCS_MOTION=1
                    /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
                    /Fh "${XRFG_HEADER}" /Vn g_xrfg_${XRFG_NAME}${XRFG_SUFFIX}
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl")
        endforeach()
        add_custom_command(
            OUTPUT ${XRFG_SUFFIX_HEADERS}
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
            ${XRFG_SUFFIX_COMMANDS}
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
            VERBATIM)
        list(APPEND XRFG_DCS_MOTION_HEADERS ${XRFG_SUFFIX_HEADERS})
    endforeach()
    # DCS Control (0123): every NVIDIA composition once more with the quality
    # options compiled in (XRFG_FG_EXTRAS=1, suffix _extras). The compositions
    # above have them compiled out (the same bytes as before 0104): the
    # synthesizer binds an _extras twin only for a pair with a quality bit
    # (D3D12FrameSynthesizer, pair_extras).
    set(XRFG_FG_EXTRAS_HEADERS)
    foreach(XRFG_EXTRAS_GROUP "" _masked _masked_depth _masked_motion _masked_depth_motion)
        set(XRFG_EXTRAS_MASK 0)
        set(XRFG_EXTRAS_DEPTH 0)
        set(XRFG_EXTRAS_MOTION 0)
        if(XRFG_EXTRAS_GROUP MATCHES "_masked")
            set(XRFG_EXTRAS_MASK 1)
        endif()
        if(XRFG_EXTRAS_GROUP MATCHES "_depth")
            set(XRFG_EXTRAS_DEPTH 1)
        endif()
        if(XRFG_EXTRAS_GROUP MATCHES "_motion")
            set(XRFG_EXTRAS_MOTION 1)
        endif()
        set(XRFG_EXTRAS_GROUP_HEADERS)
        set(XRFG_EXTRAS_GROUP_COMMANDS)
        foreach(XRFG_INDEX RANGE 0 ${XRFG_NVIDIA_COMPOSITION_VARIANT_LAST} 2)
            math(EXPR XRFG_NAME_INDEX "${XRFG_INDEX} + 1")
            list(GET XRFG_NVIDIA_COMPOSITION_VARIANTS ${XRFG_INDEX} XRFG_ENTRY)
            list(GET XRFG_NVIDIA_COMPOSITION_VARIANTS ${XRFG_NAME_INDEX} XRFG_NAME)
            set(XRFG_HEADER "${XRFG_GENERATED_SHADER_DIR}/${XRFG_NAME}${XRFG_EXTRAS_GROUP}_extras.hpp")
            list(APPEND XRFG_EXTRAS_GROUP_HEADERS "${XRFG_HEADER}")
            set(XRFG_EXTRAS_DEFINES /D XRFG_FG_EXTRAS=1)
            if(XRFG_EXTRAS_MASK)
                list(APPEND XRFG_EXTRAS_DEFINES /D XRFG_COCKPIT_MASK=1 /D XRFG_COCKPIT_DEPTH=${XRFG_EXTRAS_DEPTH})
            endif()
            if(XRFG_EXTRAS_MOTION)
                list(APPEND XRFG_EXTRAS_DEFINES /D XRFG_DCS_MOTION=1)
            endif()
            list(APPEND XRFG_EXTRAS_GROUP_COMMANDS
                COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E ${XRFG_ENTRY}
                    ${XRFG_EXTRAS_DEFINES}
                    /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
                    /Fh "${XRFG_HEADER}" /Vn g_xrfg_${XRFG_NAME}${XRFG_EXTRAS_GROUP}_extras
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl")
        endforeach()
        add_custom_command(
            OUTPUT ${XRFG_EXTRAS_GROUP_HEADERS}
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
            ${XRFG_EXTRAS_GROUP_COMMANDS}
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
            VERBATIM)
        list(APPEND XRFG_FG_EXTRAS_HEADERS ${XRFG_EXTRAS_GROUP_HEADERS})
    endforeach()
    # DCS Control (0130): the compositions with DCS's MVs once more with only
    # dcs_motion_cover compiled in (XRFG_FG_COVER_ONLY=1, suffix _cover), bound
    # for a pair whose only quality key is the cover.
    foreach(XRFG_COVER_GROUP _masked_motion _masked_depth_motion)
        if(XRFG_COVER_GROUP MATCHES "_depth_")
            set(XRFG_COVER_DEPTH 1)
        else()
            set(XRFG_COVER_DEPTH 0)
        endif()
        set(XRFG_COVER_GROUP_HEADERS)
        set(XRFG_COVER_GROUP_COMMANDS)
        foreach(XRFG_INDEX RANGE 0 ${XRFG_NVIDIA_COMPOSITION_VARIANT_LAST} 2)
            math(EXPR XRFG_NAME_INDEX "${XRFG_INDEX} + 1")
            list(GET XRFG_NVIDIA_COMPOSITION_VARIANTS ${XRFG_INDEX} XRFG_ENTRY)
            list(GET XRFG_NVIDIA_COMPOSITION_VARIANTS ${XRFG_NAME_INDEX} XRFG_NAME)
            set(XRFG_HEADER "${XRFG_GENERATED_SHADER_DIR}/${XRFG_NAME}${XRFG_COVER_GROUP}_cover.hpp")
            list(APPEND XRFG_COVER_GROUP_HEADERS "${XRFG_HEADER}")
            list(APPEND XRFG_COVER_GROUP_COMMANDS
                COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E ${XRFG_ENTRY}
                    /D XRFG_FG_EXTRAS=1 /D XRFG_FG_COVER_ONLY=1 /D XRFG_COCKPIT_MASK=1
                    /D XRFG_COCKPIT_DEPTH=${XRFG_COVER_DEPTH} /D XRFG_DCS_MOTION=1
                    /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
                    /Fh "${XRFG_HEADER}" /Vn g_xrfg_${XRFG_NAME}${XRFG_COVER_GROUP}_cover
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl")
        endforeach()
        add_custom_command(
            OUTPUT ${XRFG_COVER_GROUP_HEADERS}
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
            ${XRFG_COVER_GROUP_COMMANDS}
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
            VERBATIM)
        list(APPEND XRFG_FG_EXTRAS_HEADERS ${XRFG_COVER_GROUP_HEADERS})
    endforeach()
    # HUD fix: every NVIDIA composition once more with djules75's still mask
    # compiled in (XRFG_HUD_FIX=1), bound only for a pair with [ofxr] hud_fix:
    # suffix _hud with the _cover twins' options, _hud_extras with all of them.
    # The compositions above are the same bytes as without it.
    foreach(XRFG_HUD_SUFFIX _hud _hud_extras)
        foreach(XRFG_HUD_GROUP "" _masked _masked_depth _masked_motion _masked_depth_motion)
            set(XRFG_HUD_DEFINES /D XRFG_HUD_FIX=1 /D XRFG_FG_EXTRAS=1)
            if(XRFG_HUD_SUFFIX STREQUAL "_hud")
                list(APPEND XRFG_HUD_DEFINES /D XRFG_FG_COVER_ONLY=1)
            endif()
            if(XRFG_HUD_GROUP MATCHES "_depth")
                list(APPEND XRFG_HUD_DEFINES /D XRFG_COCKPIT_MASK=1 /D XRFG_COCKPIT_DEPTH=1)
            elseif(XRFG_HUD_GROUP MATCHES "_masked")
                list(APPEND XRFG_HUD_DEFINES /D XRFG_COCKPIT_MASK=1 /D XRFG_COCKPIT_DEPTH=0)
            endif()
            if(XRFG_HUD_GROUP MATCHES "_motion")
                list(APPEND XRFG_HUD_DEFINES /D XRFG_DCS_MOTION=1)
            endif()
            foreach(XRFG_INDEX RANGE 0 ${XRFG_NVIDIA_COMPOSITION_VARIANT_LAST} 2)
                math(EXPR XRFG_NAME_INDEX "${XRFG_INDEX} + 1")
                list(GET XRFG_NVIDIA_COMPOSITION_VARIANTS ${XRFG_INDEX} XRFG_ENTRY)
                list(GET XRFG_NVIDIA_COMPOSITION_VARIANTS ${XRFG_NAME_INDEX} XRFG_NAME)
                set(XRFG_HEADER "${XRFG_GENERATED_SHADER_DIR}/${XRFG_NAME}${XRFG_HUD_GROUP}${XRFG_HUD_SUFFIX}.hpp")
                add_custom_command(
                    OUTPUT "${XRFG_HEADER}"
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
                    COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E ${XRFG_ENTRY}
                        ${XRFG_HUD_DEFINES}
                        /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
                        /Fh "${XRFG_HEADER}" /Vn g_xrfg_${XRFG_NAME}${XRFG_HUD_GROUP}${XRFG_HUD_SUFFIX}
                        "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
                    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
                    VERBATIM)
                list(APPEND XRFG_FG_EXTRAS_HEADERS "${XRFG_HEADER}")
            endforeach()
        endforeach()
    endforeach()
    foreach(XRFG_STILL_PASS Build Dilate Coarse Reduce)
        string(TOLOWER "${XRFG_STILL_PASS}" XRFG_STILL_NAME)
        set(XRFG_HEADER "${XRFG_GENERATED_SHADER_DIR}/still_mask_${XRFG_STILL_NAME}_shader.hpp")
        add_custom_command(
            OUTPUT "${XRFG_HEADER}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
            COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E ${XRFG_STILL_PASS}StillMask
                /D XRFG_STILL_MASK=1 /D XRFG_COCKPIT_MASK=1 /D XRFG_COCKPIT_DEPTH=0 /D XRFG_DCS_MOTION=1
                /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
                /Fh "${XRFG_HEADER}" /Vn g_xrfg_still_mask_${XRFG_STILL_NAME}_shader
                "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
            VERBATIM)
        list(APPEND XRFG_FG_EXTRAS_HEADERS "${XRFG_HEADER}")
    endforeach()
    # DCS Control (0049): the HUD symbology's passes (hud_symbology.hlsl),
    # run only with [ofxr] hud_symbology for a pair whose frames carry it.
    set(XRFG_HUD_SYMBOLOGY_HEADERS
        "${XRFG_GENERATED_SHADER_DIR}/hud_fullscreen_vertex_shader.hpp"
        "${XRFG_GENERATED_SHADER_DIR}/hud_remove_pixel_shader.hpp"
        "${XRFG_GENERATED_SHADER_DIR}/hud_readd_pixel_shader.hpp"
        "${XRFG_GENERATED_SHADER_DIR}/hud_readd_alpha_pixel_shader.hpp")
    add_custom_command(
        OUTPUT ${XRFG_HUD_SYMBOLOGY_HEADERS}
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T vs_5_1 /E HudFullscreenVS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_GENERATED_SHADER_DIR}/hud_fullscreen_vertex_shader.hpp"
            /Vn g_xrfg_hud_fullscreen_vertex_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/hud_symbology.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E HudRemovePS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_GENERATED_SHADER_DIR}/hud_remove_pixel_shader.hpp"
            /Vn g_xrfg_hud_remove_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/hud_symbology.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E HudReaddPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_GENERATED_SHADER_DIR}/hud_readd_pixel_shader.hpp"
            /Vn g_xrfg_hud_readd_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/hud_symbology.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E HudReaddAlphaPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_GENERATED_SHADER_DIR}/hud_readd_alpha_pixel_shader.hpp"
            /Vn g_xrfg_hud_readd_alpha_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/hud_symbology.hlsl"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/hud_symbology.hlsl"
        VERBATIM)
    # DCS Control (0099): the foveated single layer's composition
    # (src/d3d12/foveated_compose.hlsl, D3D12FoveatedComposer).
    set(XRFG_FOVEATED_COMPOSE_HEADERS
        "${XRFG_GENERATED_SHADER_DIR}/foveated_compose_vertex_shader.hpp"
        "${XRFG_GENERATED_SHADER_DIR}/foveated_compose_pixel_shader.hpp")
    add_custom_command(
        OUTPUT ${XRFG_FOVEATED_COMPOSE_HEADERS}
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T vs_5_1 /E FoveatedComposeVS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_GENERATED_SHADER_DIR}/foveated_compose_vertex_shader.hpp"
            /Vn g_xrfg_foveated_compose_vertex_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/foveated_compose.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E FoveatedComposePS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_GENERATED_SHADER_DIR}/foveated_compose_pixel_shader.hpp"
            /Vn g_xrfg_foveated_compose_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/foveated_compose.hlsl"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/foveated_compose.hlsl"
        VERBATIM)
    # The soft edge of "Fast head-turn compensation" at the composed picture's sides (docs/EDGE_LEAD.md).
    foreach(pass Reduce Paint)
        string(TOLOWER ${pass} name)
        set(header "${XRFG_GENERATED_SHADER_DIR}/edge_rim_${name}_pixel_shader.hpp")
        add_custom_command(
            OUTPUT "${header}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
            COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E EdgeRim${pass}PS
                /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
                /Fh "${header}" /Vn g_xrfg_edge_rim_${name}_pixel_shader
                "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/edge_rim.hlsl"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/edge_rim.hlsl"
            VERBATIM)
        list(APPEND XRFG_FOVEATED_COMPOSE_HEADERS "${header}")
    endforeach()
    add_custom_command(
        OUTPUT
            "${XRFG_PACK_INPUT_HEADER}"
            "${XRFG_FULLSCREEN_VERTEX_HEADER}"
            "${XRFG_SYNTHESIZE_PIXEL_HEADER}"
            "${XRFG_GAME_MOTION_SYNTHESIZE_PIXEL_HEADER}"
            "${XRFG_NVIDIA_PACK_INPUT_HEADER}"
            "${XRFG_NVIDIA_PACK_LUMA_INPUT_HEADER}"
            "${XRFG_NVIDIA_SYNTHESIZE_PIXEL_HEADER}"
            "${XRFG_NVIDIA_BIDIRECTIONAL_SYNTHESIZE_PIXEL_HEADER}"
            "${XRFG_NVIDIA_FAST_SYNTHESIZE_PIXEL_HEADER}"
            "${XRFG_NVIDIA_FAST_BIDIRECTIONAL_SYNTHESIZE_PIXEL_HEADER}"
            "${XRFG_NVIDIA_TRIPLE_PIXEL_HEADER}"
            "${XRFG_NVIDIA_TRIPLE_BIDIRECTIONAL_PIXEL_HEADER}"
            "${XRFG_NVIDIA_TRIPLE_FAST_PIXEL_HEADER}"
            "${XRFG_NVIDIA_TRIPLE_FAST_BIDIRECTIONAL_PIXEL_HEADER}"
            "${XRFG_CURSOR_BEGIN_HEADER}"
            "${XRFG_CURSOR_MOTION_HEADER}"
            "${XRFG_CURSOR_ARGUMENTS_HEADER}"
            "${XRFG_CURSOR_SEARCH_HEADER}"
            "${XRFG_CURSOR_PICK_HEADER}"
            "${XRFG_CURSOR_VERIFY_HEADER}"
            "${XRFG_CURSOR_GATE_HEADER}"
            "${XRFG_CURSOR_CAPTURE_HEADER}"
            "${XRFG_CURSOR_IMPORT_HEADER}"
            "${XRFG_CURSOR_MOTION_ENLARGED_HEADER}"
            "${XRFG_CURSOR_SEARCH_ENLARGED_HEADER}"
            "${XRFG_CURSOR_PICK_ENLARGED_HEADER}"
            "${XRFG_CURSOR_VERIFY_ENLARGED_HEADER}"
            "${XRFG_CURSOR_REGION_VERTEX_HEADER}"
            "${XRFG_CURSOR_COMPOSITE_PIXEL_HEADER}"
            "${XRFG_COCKPIT_MASK_RESAMPLE_HEADER}"
            ${XRFG_COCKPIT_MASK_HEADERS}
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${XRFG_GENERATED_SHADER_DIR}"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E PackFlowInput
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_PACK_INPUT_HEADER}" /Vn g_xrfg_pack_flow_input_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T vs_5_1 /E FullscreenTriangleVS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_FULLSCREEN_VERTEX_HEADER}" /Vn g_xrfg_fullscreen_vertex_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E SynthesizeMidpointPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_SYNTHESIZE_PIXEL_HEADER}" /Vn g_xrfg_synthesize_midpoint_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E SynthesizeGameMotionMidpointPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_GAME_MOTION_SYNTHESIZE_PIXEL_HEADER}" /Vn g_xrfg_game_motion_synthesize_midpoint_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E PackNvidiaFlowInput
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_NVIDIA_PACK_INPUT_HEADER}" /Vn g_xrfg_nvidia_pack_flow_input_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E PackNvidiaFlowInput
            /D XRFG_NVIDIA_LUMA_INPUT=1
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_NVIDIA_PACK_LUMA_INPUT_HEADER}" /Vn g_xrfg_nvidia_pack_luma_input_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E SynthesizeNvidiaMidpointPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_NVIDIA_SYNTHESIZE_PIXEL_HEADER}" /Vn g_xrfg_nvidia_synthesize_midpoint_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E SynthesizeNvidiaBidirectionalMidpointPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_NVIDIA_BIDIRECTIONAL_SYNTHESIZE_PIXEL_HEADER}" /Vn g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E SynthesizeNvidiaFastMidpointPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_NVIDIA_FAST_SYNTHESIZE_PIXEL_HEADER}" /Vn g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E SynthesizeNvidiaFastBidirectionalMidpointPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_NVIDIA_FAST_BIDIRECTIONAL_SYNTHESIZE_PIXEL_HEADER}" /Vn g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E SynthesizeNvidiaTripleMidpointPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_NVIDIA_TRIPLE_PIXEL_HEADER}" /Vn g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E SynthesizeNvidiaTripleBidirectionalMidpointPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_NVIDIA_TRIPLE_BIDIRECTIONAL_PIXEL_HEADER}" /Vn g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E SynthesizeNvidiaTripleFastMidpointPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_NVIDIA_TRIPLE_FAST_PIXEL_HEADER}" /Vn g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E SynthesizeNvidiaTripleFastBidirectionalMidpointPS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_NVIDIA_TRIPLE_FAST_BIDIRECTIONAL_PIXEL_HEADER}" /Vn g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorBeginCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_BEGIN_HEADER}" /Vn g_xrfg_cursor_begin_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorMotionCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_MOTION_HEADER}" /Vn g_xrfg_cursor_motion_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorArgumentsCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_ARGUMENTS_HEADER}" /Vn g_xrfg_cursor_arguments_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorSearchCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_SEARCH_HEADER}" /Vn g_xrfg_cursor_search_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorPickCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_PICK_HEADER}" /Vn g_xrfg_cursor_pick_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorVerifyCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_VERIFY_HEADER}" /Vn g_xrfg_cursor_verify_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorGateCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_GATE_HEADER}" /Vn g_xrfg_cursor_gate_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorCaptureCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_CAPTURE_HEADER}" /Vn g_xrfg_cursor_capture_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorImportCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_IMPORT_HEADER}" /Vn g_xrfg_cursor_import_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorMotionCS /D XRFG_CURSOR_ENLARGE=1
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_MOTION_ENLARGED_HEADER}" /Vn g_xrfg_cursor_motion_enlarged_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorSearchCS /D XRFG_CURSOR_ENLARGE=1
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_SEARCH_ENLARGED_HEADER}" /Vn g_xrfg_cursor_search_enlarged_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorPickCS /D XRFG_CURSOR_ENLARGE=1
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_PICK_ENLARGED_HEADER}" /Vn g_xrfg_cursor_pick_enlarged_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CursorVerifyCS /D XRFG_CURSOR_ENLARGE=1
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_VERIFY_ENLARGED_HEADER}" /Vn g_xrfg_cursor_verify_enlarged_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T vs_5_1 /E CursorRegionVS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_REGION_VERTEX_HEADER}" /Vn g_xrfg_cursor_region_vertex_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T ps_5_1 /E CursorCompositePS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_CURSOR_COMPOSITE_PIXEL_HEADER}" /Vn g_xrfg_cursor_composite_pixel_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
        COMMAND "${XRFG_FXC_EXECUTABLE}" /nologo /T cs_5_1 /E CockpitMaskResampleCS
            /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect
            /Fh "${XRFG_COCKPIT_MASK_RESAMPLE_HEADER}" /Vn g_xrfg_cockpit_mask_resample_shader
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/cockpit_mask.hlsl"
        ${XRFG_COCKPIT_MASK_COMMANDS}
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/frame_synthesis.hlsl"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/smooth_cursor.hlsl"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12/cockpit_mask.hlsl"
        VERBATIM)

    add_library(xrfg_d3d12_history STATIC
        src/d3d11/d3d11_d3d12_interop.cpp
        src/d3d11/d3d11_bridge.cpp
        src/d3d11/frame_gpu_timer.cpp
        src/vulkan/vulkan_d3d12_interop.cpp
        src/d3d12/adapter_vendor.cpp
        src/d3d12/d3d12_history.cpp
        src/d3d12/d3d12_frame_synthesizer.cpp
        src/d3d12/smooth_cursor_templates.cpp
        src/d3d12/cockpit_mask.cpp
        src/d3d12/head_mesh_pass.cpp # DCS Control (0282)
        src/d3d12/hud_symbology.cpp # DCS Control (0049)
        src/d3d12/d3d12_edge_rim.cpp
        src/d3d12/d3d12_foveated_composer.cpp # DCS Control (0099)
        src/common/dlss_motion_vectors.cpp
        "${XRFG_PACK_INPUT_HEADER}"
        "${XRFG_GAME_MOTION_SYNTHESIZE_PIXEL_HEADER}"
        "${XRFG_FULLSCREEN_VERTEX_HEADER}"
        "${XRFG_SYNTHESIZE_PIXEL_HEADER}"
        "${XRFG_NVIDIA_PACK_INPUT_HEADER}"
        "${XRFG_NVIDIA_PACK_LUMA_INPUT_HEADER}"
        "${XRFG_NVIDIA_SYNTHESIZE_PIXEL_HEADER}"
        "${XRFG_NVIDIA_BIDIRECTIONAL_SYNTHESIZE_PIXEL_HEADER}"
        "${XRFG_NVIDIA_FAST_SYNTHESIZE_PIXEL_HEADER}"
        "${XRFG_NVIDIA_FAST_BIDIRECTIONAL_SYNTHESIZE_PIXEL_HEADER}"
        "${XRFG_NVIDIA_TRIPLE_PIXEL_HEADER}"
        "${XRFG_NVIDIA_TRIPLE_BIDIRECTIONAL_PIXEL_HEADER}"
        "${XRFG_NVIDIA_TRIPLE_FAST_PIXEL_HEADER}"
        "${XRFG_NVIDIA_TRIPLE_FAST_BIDIRECTIONAL_PIXEL_HEADER}"
        "${XRFG_CURSOR_BEGIN_HEADER}"
        "${XRFG_CURSOR_MOTION_HEADER}"
        "${XRFG_CURSOR_ARGUMENTS_HEADER}"
        "${XRFG_CURSOR_SEARCH_HEADER}"
        "${XRFG_CURSOR_PICK_HEADER}"
        "${XRFG_CURSOR_VERIFY_HEADER}"
        "${XRFG_CURSOR_GATE_HEADER}"
        "${XRFG_CURSOR_CAPTURE_HEADER}"
        "${XRFG_CURSOR_IMPORT_HEADER}"
        "${XRFG_CURSOR_MOTION_ENLARGED_HEADER}"
        "${XRFG_CURSOR_SEARCH_ENLARGED_HEADER}"
        "${XRFG_CURSOR_PICK_ENLARGED_HEADER}"
        "${XRFG_CURSOR_VERIFY_ENLARGED_HEADER}"
        "${XRFG_CURSOR_REGION_VERTEX_HEADER}"
        "${XRFG_CURSOR_COMPOSITE_PIXEL_HEADER}"
        "${XRFG_COCKPIT_MASK_RESAMPLE_HEADER}"
        ${XRFG_COCKPIT_MASK_HEADERS}
        ${XRFG_COCKPIT_DEPTH_HEADERS}
        "${XRFG_HEAD_MESH_HEADER}" "${XRFG_HEAD_MESH_TILES_HEADER}" # DCS Control (0282)
        ${XRFG_DCS_MOTION_HEADERS} # DCS Control (0036)
        ${XRFG_FG_EXTRAS_HEADERS} # DCS Control (0123)
        ${XRFG_HUD_SYMBOLOGY_HEADERS} # DCS Control (0049)
        ${XRFG_FOVEATED_COMPOSE_HEADERS}) # DCS Control (0099)
    target_include_directories(xrfg_d3d12_history
        PUBLIC include "${XRFG_VULKAN_INCLUDE_DIR}"
        PRIVATE
            "${XRFG_GENERATED_SHADER_DIR}"
            "${XRFG_FIDELITYFX_INCLUDE_DIR}"
            "${XRFG_NVIDIA_OPTICAL_FLOW_INCLUDE_DIR}")
    target_compile_features(xrfg_d3d12_history PUBLIC cxx_std_20)
    target_link_libraries(xrfg_d3d12_history PUBLIC
        xrfg_core
        d3d11
        d3d12
        dxgi
        "${XRFG_FIDELITYFX_OPTICALFLOW_LIBRARY}"
        "${XRFG_FIDELITYFX_DX12_LIBRARY}")
    target_compile_definitions(xrfg_d3d12_history PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN)
    # Anything that includes the Vulkan interop header sees the same Vulkan
    # header configuration: no prototypes, since nothing links vulkan-1.
    target_compile_definitions(xrfg_d3d12_history PUBLIC
        VK_NO_PROTOTYPES
        VK_USE_PLATFORM_WIN32_KHR)
    if(MSVC)
        target_compile_options(xrfg_d3d12_history PRIVATE
            /W4 /permissive- /EHsc)
    endif()

    add_library(xrfg_bridge_flight_logger STATIC
        src/layer/bridge_flight_logger.cpp
        src/layer/stall_note.cpp # DCS Control (0284)
        include/xrfg/bridge_flight_logger.hpp)
    target_include_directories(xrfg_bridge_flight_logger PUBLIC include)
    target_link_libraries(xrfg_d3d12_history PUBLIC xrfg_bridge_flight_logger)
    target_compile_features(xrfg_bridge_flight_logger PUBLIC cxx_std_20)
    target_compile_definitions(xrfg_bridge_flight_logger PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        XRFG_IMPLEMENTATION_VERSION=${PROJECT_VERSION_MINOR})
    if(MSVC)
        target_compile_options(xrfg_bridge_flight_logger PRIVATE
            /W4 /permissive- /EHsc)
    endif()

    add_library(xrfg_implicit_layer STATIC
        src/common/implicit_layer.cpp
        include/xrfg/implicit_layer.hpp)
    target_include_directories(xrfg_implicit_layer PUBLIC include)
    target_compile_features(xrfg_implicit_layer PUBLIC cxx_std_20)
    target_compile_definitions(xrfg_implicit_layer PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        UNICODE
        _UNICODE)
    target_link_libraries(xrfg_implicit_layer PUBLIC advapi32)
    if(MSVC)
        target_compile_options(xrfg_implicit_layer PRIVATE
            /W4 /permissive- /EHsc)
    endif()

    if(NOT EXISTS "${XRFG_OPENVR_INCLUDE_DIR}/openvr.h")
        message(FATAL_ERROR
            "openvr.h is required for the layer: the overlay reports what the "
            "compositor delivered, which no OpenXR call exposes. Place it at "
            "${XRFG_OPENVR_INCLUDE_DIR}/openvr.h - see docs/BUILDING.md.")
    endif()

    add_library(xrfg_fps_overlay STATIC
        src/layer/openxr_fps_overlay.cpp
        src/layer/joystick_buttons.cpp
        src/layer/steamvr_delivery.cpp)
    target_include_directories(xrfg_fps_overlay PUBLIC include "${XRFG_OPENXR_SDK_ROOT}/include")
    target_include_directories(xrfg_fps_overlay PRIVATE "${XRFG_OPENVR_INCLUDE_DIR}")
    target_compile_features(xrfg_fps_overlay PUBLIC cxx_std_20)
    target_compile_definitions(xrfg_fps_overlay PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN
        XR_USE_GRAPHICS_API_D3D11 XR_USE_GRAPHICS_API_D3D12 XR_USE_PLATFORM_WIN32)
    target_link_libraries(xrfg_fps_overlay PUBLIC xrfg_core xrfg_bridge_flight_logger d3d11 d3d12 dxgi)
    if(MSVC)
        target_compile_options(xrfg_fps_overlay PRIVATE /W4 /permissive- /EHsc)
    endif()
    if(XRFG_BUILD_TESTS)
        add_executable(xrfg_openxr_fps_overlay_tests tests/openxr_fps_overlay_tests.cpp)
        target_link_libraries(xrfg_openxr_fps_overlay_tests PRIVATE xrfg_fps_overlay)
        add_test(NAME xrfg_openxr_fps_overlay_d3d12 COMMAND xrfg_openxr_fps_overlay_tests)
        add_test(NAME xrfg_openxr_fps_overlay_d3d11 COMMAND xrfg_openxr_fps_overlay_tests d3d11)
        # DCS VR Control (0007): the GPU statistics sampler on this machine's
        # own GPU (skipped without a hardware D3D12 adapter).
        add_executable(xrfg_gpu_stats_sampler_tests
            tests/gpu_stats_sampler_tests.cpp
            src/layer/gpu_stats_sampler.cpp)
        target_include_directories(xrfg_gpu_stats_sampler_tests PRIVATE include)
        target_link_libraries(xrfg_gpu_stats_sampler_tests PRIVATE xrfg_core d3d12 dxgi)
        target_compile_definitions(xrfg_gpu_stats_sampler_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        if(MSVC)
            target_compile_options(xrfg_gpu_stats_sampler_tests PRIVATE /W4 /permissive- /EHsc)
        endif()
        add_test(NAME xrfg_gpu_stats_sampler_tests COMMAND xrfg_gpu_stats_sampler_tests)
        set_tests_properties(xrfg_gpu_stats_sampler_tests PROPERTIES SKIP_REGULAR_EXPRESSION "SKIP:")
        # DCS VR Control diagnostic panel through the real overlay.
        add_executable(xrfg_openxr_diagnostic_panel_tests tests/openxr_diagnostic_panel_tests.cpp)
        target_link_libraries(xrfg_openxr_diagnostic_panel_tests PRIVATE xrfg_fps_overlay)
        add_test(NAME xrfg_openxr_diagnostic_panel_d3d12 COMMAND xrfg_openxr_diagnostic_panel_tests)
        add_test(NAME xrfg_openxr_diagnostic_panel_d3d11 COMMAND xrfg_openxr_diagnostic_panel_tests d3d11)
        # The panel follows DCSVR_DIAG_* from the environment; keep the counter tests independent of the shell.
        set_tests_properties(xrfg_openxr_fps_overlay_d3d12 xrfg_openxr_fps_overlay_d3d11 PROPERTIES
            ENVIRONMENT "DCSVR_DIAG_OVERLAY=0;DCSVR_DIAG_HOTKEY=0:0")
    endif()

    add_library(XR_APILAYER_XRFrameBridge_diagnostic SHARED
        src/common/embedded_control.cpp
        src/layer/edge_lead_layer.cpp
        src/layer/gpu_stats_sampler.cpp
        src/layer/openxr_layer.cpp
        src/layer/provider_api.cpp)
    target_include_directories(XR_APILAYER_XRFrameBridge_diagnostic PRIVATE
        include
        "${XRFG_OPENXR_SDK_ROOT}/include")
    target_link_libraries(XR_APILAYER_XRFrameBridge_diagnostic PRIVATE
        xrfg_core
        xrfg_d3d12_history
        xrfg_bridge_flight_logger
        xrfg_fps_overlay
        xrfg_implicit_layer
        psapi)
    target_compile_features(XR_APILAYER_XRFrameBridge_diagnostic PRIVATE cxx_std_20)
    target_compile_definitions(XR_APILAYER_XRFrameBridge_diagnostic PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        XR_USE_GRAPHICS_API_D3D11
        XR_USE_GRAPHICS_API_D3D12
        XR_USE_GRAPHICS_API_VULKAN
        XR_USE_PLATFORM_WIN32
        OFXR_PROVIDER_API_EXPORTS)
    if(MSVC)
        target_compile_options(XR_APILAYER_XRFrameBridge_diagnostic PRIVATE
            /W4 /permissive- /EHsc)
    endif()

    add_custom_command(TARGET XR_APILAYER_XRFrameBridge_diagnostic POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/layer/ofxr_bridge.ini"
            "$<TARGET_FILE_DIR:XR_APILAYER_XRFrameBridge_diagnostic>/ofxr_bridge.ini")

    # The Vulkan implicit layer that serialises queue submissions; see the
    # comment at the top of its source. Links nothing but the CRT.
    add_library(OFXR_vulkan_queue_layer SHARED
        src/vulkan_layer/vulkan_queue_layer.cpp)
    target_include_directories(OFXR_vulkan_queue_layer PRIVATE
        "${XRFG_VULKAN_INCLUDE_DIR}")
    target_compile_features(OFXR_vulkan_queue_layer PRIVATE cxx_std_20)
    target_compile_definitions(OFXR_vulkan_queue_layer PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        VK_NO_PROTOTYPES)
    if(MSVC)
        target_compile_options(OFXR_vulkan_queue_layer PRIVATE
            /W4 /permissive- /EHsc)
    endif()

    if(XRFG_BUILD_STANDALONE)
        add_library(xrfg_standalone_core STATIC
            src/tray/standalone_launcher.cpp
            include/xrfg/standalone_launcher.hpp)
        target_include_directories(xrfg_standalone_core PUBLIC include)
        target_compile_features(xrfg_standalone_core PUBLIC cxx_std_20)
        target_link_libraries(xrfg_standalone_core PUBLIC xrfg_implicit_layer xrfg_core)
        target_compile_definitions(xrfg_standalone_core PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
            UNICODE
            _UNICODE)
        if(MSVC)
            target_compile_options(xrfg_standalone_core PRIVATE
                /W4 /permissive- /EHsc)
        endif()

        enable_language(RC)
        add_executable(OFXRBridgeTray WIN32
            src/tray/main.cpp
            src/tray/resources.rc)
        target_link_libraries(OFXRBridgeTray PRIVATE
            xrfg_standalone_core
            comctl32
            ole32
            shell32
            user32)
        target_compile_features(OFXRBridgeTray PRIVATE cxx_std_20)
        target_compile_definitions(OFXRBridgeTray PRIVATE
            XRFG_IMPLEMENTATION_VERSION=${PROJECT_VERSION_MINOR}
            NOMINMAX
            WIN32_LEAN_AND_MEAN
            UNICODE
            _UNICODE)
        if(MSVC)
            target_compile_options(OFXRBridgeTray PRIVATE
                /W4 /permissive- /EHsc)
        endif()
        add_dependencies(OFXRBridgeTray
            XR_APILAYER_XRFrameBridge_diagnostic)
        add_custom_command(TARGET OFXRBridgeTray POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory
                "$<TARGET_FILE_DIR:OFXRBridgeTray>/ofxr"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "$<TARGET_FILE_DIR:OFXRBridgeTray>/ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE_DIR:XR_APILAYER_XRFrameBridge_diagnostic>/ofxr_bridge.ini"
                "$<TARGET_FILE_DIR:OFXRBridgeTray>/ofxr/ofxr_bridge.ini"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:OFXR_vulkan_queue_layer>"
                "$<TARGET_FILE_DIR:OFXRBridgeTray>/ofxr/OFXR_vulkan_queue_layer.dll")
        add_dependencies(OFXRBridgeTray OFXR_vulkan_queue_layer)

        if(XRFG_BUILD_TESTS)
            add_executable(xrfg_standalone_launcher_tests
                tests/standalone_launcher_tests.cpp)
            target_link_libraries(xrfg_standalone_launcher_tests PRIVATE
                xrfg_standalone_core)
            target_compile_features(xrfg_standalone_launcher_tests PRIVATE
                cxx_std_20)
            if(MSVC)
                target_compile_options(xrfg_standalone_launcher_tests PRIVATE
                    /W4 /permissive- /EHsc)
                target_compile_definitions(xrfg_standalone_launcher_tests PRIVATE
                    NOMINMAX
                    WIN32_LEAN_AND_MEAN
                    UNICODE
                    _UNICODE)
            endif()
            add_test(NAME xrfg_standalone_launcher_tests
                COMMAND xrfg_standalone_launcher_tests)
            add_executable(xrfg_tray_lifecycle_tests tests/tray_lifecycle_tests.cpp)
            target_link_libraries(xrfg_tray_lifecycle_tests PRIVATE
                xrfg_standalone_core comctl32 ole32 shell32 user32)
            target_compile_definitions(xrfg_tray_lifecycle_tests PRIVATE
                XRFG_IMPLEMENTATION_VERSION=${PROJECT_VERSION_MINOR}
                NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
            if(MSVC)
                target_compile_options(xrfg_tray_lifecycle_tests PRIVATE /W4 /permissive- /EHsc)
            endif()
            add_test(NAME xrfg_tray_lifecycle_tests COMMAND xrfg_tray_lifecycle_tests)
        endif()
    endif()

    if(XRFG_BUILD_TESTS)
        add_executable(xrfg_bridge_flight_logger_tests
            tests/bridge_flight_logger_tests.cpp)
        target_link_libraries(xrfg_bridge_flight_logger_tests PRIVATE
            xrfg_bridge_flight_logger)
        target_compile_features(xrfg_bridge_flight_logger_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_bridge_flight_logger_tests PRIVATE
                /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_bridge_flight_logger_tests PRIVATE
                NOMINMAX
                WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME xrfg_bridge_flight_logger_tests
            COMMAND xrfg_bridge_flight_logger_tests)
        # DCS Control (0284): the stall note: its rule, and real stalls of a
        # frame thread (running, asleep, behind a lock, in a layer call, and
        # with no core), read back from the log.
        add_executable(xrfg_stall_note_tests tests/stall_note_tests.cpp)
        target_link_libraries(xrfg_stall_note_tests PRIVATE xrfg_bridge_flight_logger)
        target_compile_features(xrfg_stall_note_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_stall_note_tests PRIVATE /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_stall_note_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME xrfg_stall_note_rule COMMAND xrfg_stall_note_tests rule)
        add_test(NAME xrfg_stall_note_off COMMAND xrfg_stall_note_tests off)
        add_test(NAME xrfg_stall_note_tests COMMAND xrfg_stall_note_tests stalls)
        set_tests_properties(xrfg_stall_note_tests PROPERTIES TIMEOUT 60)

        add_executable(xrfg_layer_smoke tests/layer_smoke.cpp)
        target_include_directories(xrfg_layer_smoke PRIVATE
            "${XRFG_OPENXR_SDK_ROOT}/include")
        target_compile_features(xrfg_layer_smoke PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_layer_smoke PRIVATE /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_layer_smoke PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        add_test(
            NAME xrfg_layer_negotiation
            COMMAND xrfg_layer_smoke $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>)

        add_library(xrfg_optiscaler_bootstrap_stub SHARED
            tests/optiscaler_bootstrap_stub.cpp)
        target_include_directories(xrfg_optiscaler_bootstrap_stub PRIVATE
            include
            "${XRFG_OPENXR_SDK_ROOT}/include")
        target_compile_features(xrfg_optiscaler_bootstrap_stub PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_optiscaler_bootstrap_stub PRIVATE
                /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_optiscaler_bootstrap_stub PRIVATE
                NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()

        add_executable(xrfg_optiscaler_bootstrap_tests
            tests/optiscaler_bootstrap_tests.cpp)
        target_include_directories(xrfg_optiscaler_bootstrap_tests PRIVATE
            "${XRFG_OPENXR_SDK_ROOT}/include")
        target_compile_features(xrfg_optiscaler_bootstrap_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_optiscaler_bootstrap_tests PRIVATE
                /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_optiscaler_bootstrap_tests PRIVATE
                NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        foreach(mode success incompatible failure seh)
            add_test(
                NAME xrfg_optiscaler_bootstrap_${mode}
                COMMAND xrfg_optiscaler_bootstrap_tests
                    $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                    $<TARGET_FILE:xrfg_optiscaler_bootstrap_stub>
                    ${mode})
        endforeach()

        add_executable(xrfg_provider_api_tests tests/provider_api_tests.cpp)
        target_include_directories(xrfg_provider_api_tests PRIVATE include)
        target_compile_features(xrfg_provider_api_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_provider_api_tests PRIVATE /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_provider_api_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        add_dependencies(xrfg_provider_api_tests XR_APILAYER_XRFrameBridge_diagnostic)
        # It writes the ofxr_bridge.ini beside the layer: in a folder of its own.
        add_test(
            NAME xrfg_provider_api
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DPROGRAM=$<TARGET_FILE:xrfg_provider_api_tests>"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/provider-api"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_beside_layer_copy.cmake")

        add_executable(xrfg_layer_call_chain tests/layer_call_chain.cpp)
        target_include_directories(xrfg_layer_call_chain PRIVATE
            include
            "${XRFG_OPENXR_SDK_ROOT}/include"
            "${XRFG_VULKAN_INCLUDE_DIR}")
        target_compile_features(xrfg_layer_call_chain PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_layer_call_chain PRIVATE /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_layer_call_chain PRIVATE
                NOMINMAX
                WIN32_LEAN_AND_MEAN
                XR_USE_GRAPHICS_API_D3D11
                XR_USE_GRAPHICS_API_D3D12
                XR_USE_GRAPHICS_API_VULKAN
                VK_NO_PROTOTYPES
                VK_USE_PLATFORM_WIN32_KHR
                XR_USE_PLATFORM_WIN32)
        endif()
        target_link_libraries(xrfg_layer_call_chain PRIVATE d3d11 d3d12 dxgi)
        foreach(mode inverted-fov d3d11-inverted-fov swapchain-budget)
            add_test(NAME xrfg_layer_${mode} COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-${mode}.log" ${mode})
        endforeach()
        # DCS Control (0124): a layer below that faults on a null-instance
        # xrGetInstanceProcAddr (Ultraleap, GitHub #35); with and without a
        # loader to ask first.
        foreach(mode null-next-fault null-next-fault-noloader)
            add_test(NAME xrfg_layer_${mode} COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-${mode}.log" ${mode})
            set_tests_properties(xrfg_layer_${mode} PROPERTIES TIMEOUT 30)
        endforeach()
        add_dependencies(xrfg_layer_call_chain XR_APILAYER_XRFrameBridge_diagnostic)
        add_executable(xrfg_layer_manual_disarm_tests tests/layer_manual_disarm_tests.cpp)
        target_include_directories(xrfg_layer_manual_disarm_tests PRIVATE
            "${XRFG_OPENXR_SDK_ROOT}/include"
            "${XRFG_VULKAN_INCLUDE_DIR}")
        target_link_libraries(xrfg_layer_manual_disarm_tests PRIVATE xrfg_implicit_layer d3d11 d3d12 dxgi)
        target_compile_definitions(xrfg_layer_manual_disarm_tests PRIVATE
            NOMINMAX WIN32_LEAN_AND_MEAN XR_USE_GRAPHICS_API_D3D11 XR_USE_GRAPHICS_API_D3D12
            XR_USE_GRAPHICS_API_VULKAN VK_NO_PROTOTYPES VK_USE_PLATFORM_WIN32_KHR XR_USE_PLATFORM_WIN32)
        if(MSVC)
            target_compile_options(xrfg_layer_manual_disarm_tests PRIVATE /W4 /permissive- /EHsc)
        endif()
        add_dependencies(xrfg_layer_manual_disarm_tests XR_APILAYER_XRFrameBridge_diagnostic)
        foreach(mode inline d3d11 steamvr flight)
            add_test(NAME xrfg_manual_disarm_${mode} COMMAND xrfg_layer_manual_disarm_tests
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic> ${mode})
            set_tests_properties(xrfg_manual_disarm_${mode} PROPERTIES TIMEOUT 30)
        endforeach()
        foreach(marker on off hidden)
            add_test(NAME xrfg_layer_marker_d3d11_${marker} COMMAND xrfg_layer_manual_disarm_tests
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic> d3d11 ${marker})
            set_tests_properties(xrfg_layer_marker_d3d11_${marker} PROPERTIES TIMEOUT 30)
        endforeach()
        # Whose helmet symbols each view gets, through the whole layer (D3D12
        # on WARP): a headset runtime's own Quad Views (one layer of four
        # one-image swapchains) and the bundled Quad Views' two images.
        add_executable(xrfg_layer_bare_views_tests tests/layer_bare_views_tests.cpp)
        target_include_directories(xrfg_layer_bare_views_tests PRIVATE
            include
            "${XRFG_OPENXR_SDK_ROOT}/include"
            "${XRFG_VULKAN_INCLUDE_DIR}")
        target_compile_features(xrfg_layer_bare_views_tests PRIVATE cxx_std_20)
        target_link_libraries(xrfg_layer_bare_views_tests PRIVATE d3d11 d3d12 dxgi)
        target_compile_definitions(xrfg_layer_bare_views_tests PRIVATE
            NOMINMAX WIN32_LEAN_AND_MEAN XR_USE_GRAPHICS_API_D3D11 XR_USE_GRAPHICS_API_D3D12
            XR_USE_GRAPHICS_API_VULKAN VK_NO_PROTOTYPES VK_USE_PLATFORM_WIN32_KHR XR_USE_PLATFORM_WIN32)
        if(MSVC)
            target_compile_options(xrfg_layer_bare_views_tests PRIVATE /W4 /permissive- /EHsc)
        endif()
        add_dependencies(xrfg_layer_bare_views_tests XR_APILAYER_XRFrameBridge_diagnostic)
        foreach(mode quad stereo)
            add_test(NAME xrfg_layer_bare_views_${mode} COMMAND xrfg_layer_bare_views_tests
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic> ${mode})
            # Under 1 s; on a PC with every core taken every wait for WARP is
            # slow and it takes half a minute.
            set_tests_properties(xrfg_layer_bare_views_${mode} PROPERTIES TIMEOUT 180)
        endforeach()
        # "Fast head-turn compensation" (docs/EDGE_LEAD.md): the built layer over a runtime of the tests' own (edge_lead_runtime.hpp), without and
        # with frame generation.
        foreach(program layer_edge_lead_tests layer_edge_lead_fg_tests)
            add_executable(xrfg_${program} tests/${program}.cpp)
            target_include_directories(xrfg_${program} PRIVATE include "${XRFG_OPENXR_SDK_ROOT}/include")
            target_compile_features(xrfg_${program} PRIVATE cxx_std_20)
            target_link_libraries(xrfg_${program} PRIVATE d3d11 d3d12 dxgi)
            target_compile_definitions(xrfg_${program} PRIVATE
                NOMINMAX WIN32_LEAN_AND_MEAN XR_USE_GRAPHICS_API_D3D11 XR_USE_GRAPHICS_API_D3D12 XR_USE_PLATFORM_WIN32)
            if(MSVC)
                target_compile_options(xrfg_${program} PRIVATE /W4 /permissive- /EHsc)
            endif()
            add_dependencies(xrfg_${program} XR_APILAYER_XRFrameBridge_diagnostic)
        endforeach()
        foreach(mode off on log)
            add_test(NAME xrfg_layer_edge_lead_${mode} COMMAND xrfg_layer_edge_lead_tests
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic> ${mode})
            set_tests_properties(xrfg_layer_edge_lead_${mode} PROPERTIES TIMEOUT 60)
        endforeach()
        foreach(mode 1x 2x 3x rim)
            add_test(NAME xrfg_layer_edge_lead_${mode} COMMAND xrfg_layer_edge_lead_fg_tests
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic> ${mode})
            set_tests_properties(xrfg_layer_edge_lead_${mode} PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
        endforeach()
        # DCS Control (0066): ofxr_bridge.ini's optical flow keys rewritten
        # while generation runs (D3D12 on WARP, the D3D11 bridge, DCS's
        # flight-simulator frame overlap): taken in on the watcher's thread,
        # rebuilt by the frame thread, backend left for the next launch, the
        # ini never written by the layer, one live_settings record each.
        foreach(mode inline d3d11 flight)
            add_test(NAME xrfg_live_flow_ini_${mode} COMMAND xrfg_layer_manual_disarm_tests
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic> ${mode} live-ini)
            set_tests_properties(xrfg_live_flow_ini_${mode} PROPERTIES TIMEOUT 30)
        endforeach()
        add_test(
            NAME xrfg_layer_call_chain
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-call-chain-test.log")
        add_test(
            NAME xrfg_layer_presenter_swapchain_lifetime
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-presenter-swapchain-lifetime.log"
                flight-destroy-swapchain)
        # DCS Control (0263): the runtime refuses submissions as an invalid
        # layer: single ones, three in a row (a synthetic and a real frame
        # among them) and a held slot's repeat. The scenario runs to its end
        # with its own checks, one record 962 for each; before 0263 the first
        # ended the session.
        add_test(
            NAME xrfg_layer_pipelined_deep_hold_refused_frames
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_pipelined_deep_hold.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/refused-frames"
                "-DMODE=dcs-deep-hold"
                "-DEXPECT_FLIGHT=op=presenter_transition result=962 .* c=23$"
                "-DEXPECT_FLIGHT_COUNT=7"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_pipelined_deep_hold_refused_frames PROPERTIES TIMEOUT 120
            ENVIRONMENT "XRFG_TEST_REFUSE_SUBMISSIONS=100,101,150,151,152,300,repeat")
        # DCS Control (0288): the flow resolution changed twice while the same
        # scenario runs, once with the runtime holding the presenter, the
        # smooth cursor on: no frame stands still behind a fence value from
        # before the rebuild, and every rebuilt synthesizer has the cursor
        # again (smooth_cursor result=2 c=0, the first one and two rebuilt).
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_pipelined_deep_hold.ini" live_flow_ini)
        string(REPLACE "[ofxr]" "[ofxr]\nsmooth_cursor=1" live_flow_ini "${live_flow_ini}")
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_live_flow.ini" "${live_flow_ini}")
        add_test(
            NAME xrfg_layer_pipelined_deep_hold_live_flow
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_live_flow.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/live-flow"
                "-DMODE=dcs-deep-hold"
                "-DEXPECT_FLIGHT=op=smooth_cursor result=2 .* c=0$"
                "-DEXPECT_FLIGHT_COUNT=3"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_pipelined_deep_hold_live_flow PROPERTIES TIMEOUT 120
            ENVIRONMENT "XRFG_TEST_LIVE_FLOW=1;XRFG_TEST_OWN_BINDING_QUEUE=1")
        # DCS Control (0291): the same scenario with a panel on a swapchain of
        # its own beside every frame. The hold re-presents such a frame (quad,
        # cylinder), its newest image only behind that image's own GPU work
        # (gpu), and never one with another kind of layer (cube) or with
        # `pipelined_deep_hold_panels=0` (off). A runtime that refuses the
        # repeat: one record, no other try, the session goes on (refused);
        # also when it is the presenter's first, of the frame it started with
        # (refused_seed). quad is judged as the test without a panel is:
        # adaptive control stays at 2X, no slot missed; the others at fixed 2X,
        # which other work on the PC cannot end.
        set(hold_panel_cases
            "quad|quad|" "cylinder|cylinder|" "gpu|quad|XRFG_TEST_HOLD_PANEL_GPU=1\;XRFG_TEST_OWN_BINDING_QUEUE=1"
            "cube|cube|" "off|quad|")
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_pipelined_deep_hold.ini" hold_panel_ini)
        string(REPLACE "adaptive_frame_gen=1" "adaptive_frame_gen=0" hold_panel_ini "${hold_panel_ini}")
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_hold_panel.ini" "${hold_panel_ini}")
        string(REPLACE "[ofxr]" "[ofxr]\npipelined_deep_hold_panels=0" hold_panel_ini "${hold_panel_ini}")
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_hold_panel_off.ini" "${hold_panel_ini}")
        foreach(hold_panel_case IN LISTS hold_panel_cases)
            string(REPLACE "|" ";" hold_panel_fields "${hold_panel_case}")
            list(GET hold_panel_fields 0 hold_panel_name)
            list(GET hold_panel_fields 1 hold_panel_layer)
            list(SUBLIST hold_panel_fields 2 -1 hold_panel_environment)
            set(hold_panel_file "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_hold_panel.ini")
            if(hold_panel_name STREQUAL "off")
                set(hold_panel_file "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_hold_panel_off.ini")
            endif()
            # The scenario itself judges whether a frame with the panel was
            # shown again: XRFG_TEST_HOLD_PANEL and the key say if it may be.
            set(hold_panel_check "-DPIPELINE_INI=${hold_panel_file}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
            if(hold_panel_name STREQUAL "quad")
                set(hold_panel_check
                    "-DHOLD_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_pipelined_deep_hold.ini" "-DEXPECT=1"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_pipelined_deep_hold.cmake")
            endif()
            add_test(
                NAME xrfg_layer_pipelined_deep_hold_panel_${hold_panel_name}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/hold-panel-${hold_panel_name}"
                    "-DMODE=dcs-deep-hold"
                    ${hold_panel_check})
            set_tests_properties(xrfg_layer_pipelined_deep_hold_panel_${hold_panel_name} PROPERTIES TIMEOUT 180
                ENVIRONMENT "XRFG_TEST_HOLD_PANEL=${hold_panel_layer};${hold_panel_environment}")
        endforeach()
        foreach(hold_panel_refused IN ITEMS refused refused_seed)
        string(REPLACE "refused" "panel" hold_panel_plan "${hold_panel_refused}")
        add_test(
            NAME xrfg_layer_pipelined_deep_hold_panel_${hold_panel_refused}
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_hold_panel.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/hold-panel-${hold_panel_refused}"
                "-DMODE=dcs-deep-hold"
                "-DEXPECT_FLIGHT=op=presenter_transition result=962 .* a=1 b=0 c=12$"
                "-DEXPECT_FLIGHT_COUNT=1"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_pipelined_deep_hold_panel_${hold_panel_refused} PROPERTIES TIMEOUT 180
            ENVIRONMENT "XRFG_TEST_HOLD_PANEL=quad;XRFG_TEST_REFUSE_SUBMISSIONS=${hold_panel_plan}")
        endforeach()
        # DCS Control (0291): the same panel over the D3D11 bridge, as DCS has
        # it (a D3D11 application, here on WARP), with lazy runtime swapchains
        # and with eager ones, whose release copies are deferred while the panel
        # is hidden (d3d11_bridge 7 c=1 of its swapchain, 782): what the runtime
        # reads of the panel at a repeat, and as a repeat leaves xrEndFrame with
        # a release beside it, is always what the application released, and the
        # panel's end waits for the repeat that names it. Then 3X, whose held
        # slots re-present such a frame too: the deeper pipeline's (403) and the
        # late-frame skip's (submission_timing 3 a=1), refused by the runtime
        # (one record, none held after it) and with the key at 0 (none).
        set(hold_bridge_cases
            "lazy|dcs-deep-hold|pipelined_deep_hold|lazy_runtime_swapchains=1||op=presenter_transition result=406 "
            "eager|dcs-deep-hold|pipelined_deep_hold|lazy_runtime_swapchains=0||op=d3d11_bridge result=7 dur_us=0 a=782 b=0 c=1$"
            # A frame with passthrough is never a repeat's: no hold with it. Its other layers come all the same.
            "lazy_passthrough|dcs-deep-hold|pipelined_deep_hold|lazy_runtime_swapchains=1,pipelined_deep_hold_panels=0||op=presenter_transition"
            "triple_slot|dcs-triple-deep|triple_deep|pipelined_deep_hold=1||op=presenter_transition result=403 "
            "triple_slot_refused|dcs-triple-deep|triple_deep|pipelined_deep_hold=1|panel_slot|op=presenter_transition result=962 .* a=1 b=0 c=12$|1"
            "triple_slot_off|dcs-triple-deep|triple_deep|pipelined_deep_hold=1,pipelined_deep_hold_panels=0||op=presenter_transition result=403 |0"
            "triple_skip|dcs-late-skip|late_skip|pipelined_deep_hold=1||op=submission_timing result=3 dur_us=0 a=1 "
            "triple_skip_refused|dcs-late-skip|late_skip|pipelined_deep_hold=1|panel_slot|op=presenter_transition result=962 .* a=1 b=0 c=12$|1"
            "triple_skip_off|dcs-late-skip|late_skip|pipelined_deep_hold=1,pipelined_deep_hold_panels=0||op=submission_timing result=3 dur_us=0 a=1 ")
        foreach(hold_bridge_case IN LISTS hold_bridge_cases)
            string(REPLACE "|" ";" hold_bridge_fields "${hold_bridge_case}")
            list(GET hold_bridge_fields 0 hold_bridge_name)
            list(GET hold_bridge_fields 1 hold_bridge_mode)
            list(GET hold_bridge_fields 2 hold_bridge_base)
            list(GET hold_bridge_fields 3 hold_bridge_keys)
            list(GET hold_bridge_fields 4 hold_bridge_refuse)
            list(GET hold_bridge_fields 5 hold_bridge_flight)
            list(LENGTH hold_bridge_fields hold_bridge_length)
            set(hold_bridge_count "")
            if(hold_bridge_length GREATER 6)
                list(GET hold_bridge_fields 6 hold_bridge_count)
                set(hold_bridge_count "-DEXPECT_FLIGHT_COUNT=${hold_bridge_count}")
            endif()
            file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_${hold_bridge_base}.ini" hold_bridge_ini)
            string(REPLACE "," "\n" hold_bridge_keys "${hold_bridge_keys}")
            string(REPLACE "adaptive_frame_gen=1" "adaptive_frame_gen=0" hold_bridge_ini "${hold_bridge_ini}")
            string(REPLACE "[ofxr]" "[ofxr]\nd3d11_bridge=1\n${hold_bridge_keys}" hold_bridge_ini "${hold_bridge_ini}")
            set(hold_bridge_file "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_hold_panel_${hold_bridge_name}.ini")
            file(WRITE "${hold_bridge_file}" "${hold_bridge_ini}")
            add_test(
                NAME xrfg_layer_hold_panel_bridge_${hold_bridge_name}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DPIPELINE_INI=${hold_bridge_file}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/hold-panel-bridge-${hold_bridge_name}"
                    "-DMODE=${hold_bridge_mode}"
                    "-DEXPECT_FLIGHT=${hold_bridge_flight}" ${hold_bridge_count}
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
            set(hold_bridge_environment "XRFG_TEST_HOLD_PANEL=quad;XRFG_TEST_HOLD_PANEL_BRIDGE=1")
            if(hold_bridge_refuse)
                list(APPEND hold_bridge_environment "XRFG_TEST_REFUSE_SUBMISSIONS=${hold_bridge_refuse}")
            endif()
            if(hold_bridge_name STREQUAL "lazy_passthrough")
                list(APPEND hold_bridge_environment "XRFG_TEST_HOLD_PANEL_PASSTHROUGH=1")
            endif()
            set_tests_properties(xrfg_layer_hold_panel_bridge_${hold_bridge_name} PROPERTIES TIMEOUT 180
                ENVIRONMENT "${hold_bridge_environment}")
        endforeach()
        # DCS Control (0262): [ofxr] presenter_priority=2: the presenter's
        # thread runs at the highest normal priority (961 a=2 b=2 c=0). The
        # scenario's own checks hold with it.
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_scenes_triple.ini" presenter_priority_ini)
        string(REPLACE "[ofxr]" "[ofxr]\npresenter_priority=2" presenter_priority_ini "${presenter_priority_ini}")
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_presenter_priority.ini" "${presenter_priority_ini}")
        add_test(
            NAME xrfg_layer_presenter_priority
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_presenter_priority.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/presenter-priority"
                "-DMODE=dcs"
                "-DEXPECT_FLIGHT=op=presenter_transition result=961 dur_us=0 a=2 b=2 c=0"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_presenter_priority PROPERTIES TIMEOUT 120)
        add_test(
            NAME xrfg_layer_presenter_space_lifetime
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-presenter-space-lifetime.log"
                steamvr-destroy-space)

        add_test(
            NAME xrfg_layer_split_eye_call_chain
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-split-eye-call-chain-test.log"
                split-eye)

        add_test(
            NAME xrfg_layer_cropped_split_eye_call_chain
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-cropped-split-eye-call-chain-test.log"
                cropped-split-eye)

        add_test(
            NAME xrfg_layer_double_wide_call_chain
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-double-wide-call-chain-test.log"
                double-wide)

        add_test(
            NAME xrfg_layer_uevr_pipelined_display_time
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-uevr-pipelined-display-time-test.log"
                uevr-pipelined-time)

        add_test(
            NAME xrfg_layer_d3d11_interop
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-d3d11-interop-test.log"
                d3d11-interop)

        add_test(
            NAME xrfg_layer_d3d11_single_threaded
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-d3d11-single-threaded-test.log"
                d3d11-single-threaded)

        add_test(
            NAME xrfg_layer_d3d11_double_wide
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-d3d11-double-wide-test.log"
                d3d11-double-wide)

        add_test(
            NAME xrfg_layer_steamvr_inline
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-steamvr-inline-test.log"
                steamvr-inline)

        add_test(
            NAME xrfg_layer_steamvr_presenter_transition
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-steamvr-presenter-test.log"
                steamvr-presenter)

        add_test(
            NAME xrfg_layer_pipelined_presenter
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-pipelined-presenter-test.log"
                flight-simulator)

        add_test(
            NAME xrfg_layer_dcs_pipelined_wait
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-dcs-pipelined-wait-test.log"
                dcs)

        add_test(
            NAME xrfg_layer_dcs_d3d11_inline_only
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-dcs-d3d11-inline-only-test.log"
                dcs-d3d11)

        # The same scenarios with the deeper pipeline off ("Prefer FPS over
        # latency" unticked), which the shipped ini turns on: each runs from a
        # scratch directory whose ofxr_bridge.ini turns it off.
        foreach(mode default split-eye cropped-split-eye double-wide
                d3d11-interop steamvr-presenter flight-simulator
                uevr-pipelined-time flight-destroy-swapchain
                steamvr-destroy-space dcs dcs-d3d11)
            add_test(
                NAME xrfg_layer_shallow_${mode}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_shallow_pipeline.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/shallow-pipeline-${mode}"
                    "-DMODE=${mode}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
            set_tests_properties(xrfg_layer_shallow_${mode} PROPERTIES TIMEOUT 60)
        endforeach()
        # DCS Control (0292): the SteamVR scenarios with compositor_pacing=1
        # hold as they are; without an OpenVR compositor it changes nothing.
        foreach(mode steamvr-presenter steamvr-destroy-space dcs)
            add_test(
                NAME xrfg_layer_compositor_pacing_${mode}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_compositor_pacing.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/compositor-pacing-${mode}"
                    "-DMODE=${mode}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
            set_tests_properties(xrfg_layer_compositor_pacing_${mode} PROPERTIES TIMEOUT 60)
        endforeach()
        # "3X Frame Gen": two synthetics per application frame. The bridged
        # D3D11 scenario runs it inline and its own assertions hold whatever
        # the multiplier; the SteamVR one runs it on the presenter and is
        # checked for the hand-over order as well as its own assertions.
        add_test(
            NAME xrfg_layer_triple_frame_gen_inline
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DTRIPLE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_triple_frame_gen.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/triple-frame-gen-inline"
                "-DMODE=d3d11-bridge"
                "-DREQUIRE_SCENARIO_PASS=ON"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_triple_frame_gen.cmake")
        add_test(
            NAME xrfg_layer_triple_frame_gen_presenter
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DTRIPLE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_triple_frame_gen.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/triple-frame-gen-presenter"
                "-DMODE=steamvr-presenter"
                "-DEXPECT_PRESENTER=ON"
                "-DREQUIRE_SCENARIO_PASS=ON"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_triple_frame_gen.cmake")
        # DCS Control (0274): the same scenario with helmet symbols.
        add_test(
            NAME xrfg_layer_triple_helmet_real
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DTRIPLE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_triple_helmet.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/triple-helmet-real"
                "-DMODE=steamvr-presenter"
                "-DEXPECT_PRESENTER=ON"
                "-DEXPECT_HELMET_REAL=ON"
                "-DREQUIRE_SCENARIO_PASS=ON"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_triple_frame_gen.cmake")
        set_tests_properties(xrfg_layer_triple_helmet_real PROPERTIES TIMEOUT 60)
        # The presenter scenarios hold under 3X as they stand: the call chain
        # reads the multiplier from the same ini and expects the virtual
        # period to follow it.
        foreach(mode steamvr-presenter flight-simulator
                flight-destroy-swapchain steamvr-destroy-space swapchain-budget)
            add_test(
                NAME xrfg_layer_triple_${mode}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_triple_frame_gen.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/triple-frame-gen-${mode}"
                    "-DMODE=${mode}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
            set_tests_properties(xrfg_layer_triple_${mode} PROPERTIES TIMEOUT 60)
        endforeach()
        set_tests_properties(
            xrfg_layer_triple_frame_gen_inline
            xrfg_layer_triple_frame_gen_presenter
            PROPERTIES TIMEOUT 60)
        # And through the Vulkan interop, which publishes both synthetics.
        # A Vulkan session never takes a presenter, so this is the inline
        # path; the scenario's own counts are a pair's.
        add_test(
            NAME xrfg_layer_triple_frame_gen_vulkan
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DQUEUE_LAYER_DLL=$<TARGET_FILE:OFXR_vulkan_queue_layer>"
                "-DTRIPLE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_vulkan_triple.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/triple-frame-gen-vulkan"
                "-DMODE=vulkan"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_triple_frame_gen.cmake")
        set_tests_properties(xrfg_layer_triple_frame_gen_vulkan PROPERTIES
            TIMEOUT 60
            SKIP_REGULAR_EXPRESSION "SKIP: no Vulkan implementation on this machine")
        # The Vulkan scenarios need vulkan_bridge on, which their inis say
        # explicitly, and run with the queue layer in the chain, at both
        # depths. A machine without any Vulkan implementation (a GPU-less
        # build runner) cannot run them at all; the call chain says so with
        # one marker and CTest reports the scenario as skipped, not failed.
        # Any other Vulkan setup failure, including the queue layer being
        # refused at instance creation, is still a failure.
        foreach(depth deep shallow)
            add_test(
                NAME xrfg_layer_vulkan_${depth}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DQUEUE_LAYER_DLL=$<TARGET_FILE:OFXR_vulkan_queue_layer>"
                    "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_vulkan_${depth}.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/vulkan-${depth}"
                    "-DMODE=vulkan"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
            set_tests_properties(xrfg_layer_vulkan_${depth} PROPERTIES
                TIMEOUT 60
                SKIP_REGULAR_EXPRESSION "SKIP: no Vulkan implementation on this machine")
        endforeach()

        # DCS VR Control: the display time the application is told under the
        # presenter is its real frame's presentation time, once measured, in
        # each shape: 2X with the deeper pipeline (the shipped default), 2X
        # shallow and 3X. On a fake runtime paced like a display.
        add_test(
            NAME xrfg_layer_display_time_deep
            COMMAND xrfg_layer_call_chain
                $<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>
                "${CMAKE_CURRENT_BINARY_DIR}/xrfg-layer-display-time-deep.log"
                dcs-latency)
        set_tests_properties(xrfg_layer_display_time_deep PROPERTIES TIMEOUT 60)
        foreach(shape shallow triple)
            if(shape STREQUAL "shallow")
                set(shape_ini "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_shallow_pipeline.ini")
            else()
                set(shape_ini "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_triple_frame_gen.ini")
            endif()
            add_test(
                NAME xrfg_layer_display_time_${shape}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DPIPELINE_INI=${shape_ini}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/display-time-${shape}"
                    "-DMODE=dcs-latency"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
            set_tests_properties(xrfg_layer_display_time_${shape} PROPERTIES TIMEOUT 120)
            # DCS Control (0290): the same with a runtime that reports two
            # periods on the wait after a miss, lowers and raises its refresh
            # rate, and with generation off meanwhile.
            file(READ "${shape_ini}" runtime_period_ini)
            string(REPLACE "[ofxr]" "[ofxr]\nnative_frame_gen=0" runtime_period_ini "${runtime_period_ini}")
            file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_runtime_period_${shape}.ini" "${runtime_period_ini}")
            add_test(
                NAME xrfg_layer_display_time_runtime_period_${shape}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DPIPELINE_INI=${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_runtime_period_${shape}.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/runtime-period-${shape}"
                    "-DMODE=dcs-latency"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
            set_tests_properties(xrfg_layer_display_time_runtime_period_${shape} PROPERTIES TIMEOUT 120
                ENVIRONMENT "XRFG_TEST_RUNTIME_PERIOD=1")
        endforeach()
        # Adaptive 2X/3X: 3X -> 2X on headroom, back to 3X when the
        # application turns heavy, through the live switch.
        add_test(
            NAME xrfg_layer_adaptive_frame_gen
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DADAPTIVE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_adaptive.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/adaptive-frame-gen"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_adaptive_frame_gen.cmake")
        set_tests_properties(xrfg_layer_adaptive_frame_gen PROPERTIES TIMEOUT 120)
        # DCS Control (0048): the per-real-frame records, on (frame,
        # frame_slot and frame_gpu with sane fields); off, none, is
        # checked on adaptive_frame_gen's log: the same scenario and ini.
        add_test(
            NAME xrfg_layer_frame_records
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DRECORDS_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_frame_records.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/frame-records"
                "-DMODE=dcs-adaptive"
                "-DFRAME_RECORDS=1"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_frame_records.cmake")
        set_tests_properties(xrfg_layer_frame_records PROPERTIES TIMEOUT 120)
        # DCS Control (0156): the copy GPU timers, on (copy_gpu records with
        # sane fields: history and current copies in dcs-adaptive, the
        # bridge's own copy in d3d11-bridge); off as the frame records.
        add_test(
            NAME xrfg_layer_copy_timers
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DTIMERS_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_copy_timers.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/copy-timers"
                "-DMODE=dcs-adaptive"
                "-DCOPY_TIMERS=1"
                "-DREQUIRED_KINDS=1,2"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_copy_timers.cmake")
        set_tests_properties(xrfg_layer_copy_timers PROPERTIES TIMEOUT 120)
        add_test(
            NAME xrfg_layer_copy_timers_bridge
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DTIMERS_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_copy_timers.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/copy-timers-bridge"
                "-DMODE=d3d11-bridge"
                "-DCOPY_TIMERS=1"
                "-DREQUIRED_KINDS=0,2"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_copy_timers.cmake")
        set_tests_properties(xrfg_layer_copy_timers_bridge PROPERTIES TIMEOUT 120)
        # DCS Control (0081): the 2X release offset when the application's
        # frame changes weight, and `[ofxr] release_offset_guard`
        # (tests/layer_release_offset.cmake, the call chain's
        # dcs-release-offset; phases as "render us:frames/..."). Fixed 2X.
        #   return: 12 ms, a burst of 17 ms, 3 ms (the offset is stepped up
        #   beside the light frame), 12 ms again: the tail of the return is
        #   clean. return_off: the same with the guard off: it does not act
        #   (the stuck regime it leaves is printed, not required).
        #   light: the offset raised by steps on light frames alone, which
        #   the guard lets through; it is dropped (804) at the return.
        #   lasting: a burst that stays and fits its two slots: nothing is
        #   dropped.
        #   unfit (0237): a burst that stays and does not fit its slots by
        #   itself (24 ms in 20): its offset is slept for good; with
        #   `release_offset_unfit=1` it is not slept (806) and not stepped.
        #   unfit_off: the same without the key: as before 0237.
        #   unfit_back: the burst ends: open again (807), the tail clean.
        #   shallow: return with the Smoothness buffer off.
        # And the guard dropping nothing where the offset works as it is, on
        # the suite's own scenarios (tests/layer_release_offset_quiet.cmake):
        # the 2X hold with its late frames, 3X, adaptive cadence at the
        # shallow depth (0079), and a runtime that holds xrEndFrame with
        # 0078's lead armed. Pacing tests ("deep_hold", "adaptive" in their
        # names).
        set(release_offset_return "12000:300/17000:20/3000:300/12000:600")
        set(release_offset_cases
            "return|${release_offset_return}|fixed|adaptive_frame_gen=0"
            "return_off|${release_offset_return}|off|adaptive_frame_gen=0,release_offset_guard=0"
            "light|12000:300/7000:100/3000:300/12000:600|dropped|adaptive_frame_gen=0"
            "lasting|12000:300/17000:600|stays|adaptive_frame_gen=0"
            "unfit|12000:300/7000:100/24000:600|unfit|adaptive_frame_gen=0,release_offset_unfit=1"
            "unfit_off|12000:300/7000:100/24000:600|stays_armed|adaptive_frame_gen=0"
            "unfit_back|12000:300/7000:100/24000:200/12000:600|reopened|adaptive_frame_gen=0,release_offset_unfit=1"
            "shallow|${release_offset_return}|fixed|adaptive_frame_gen=0,deep_pipeline=0,pipelined_deep_hold=0")
        foreach(release_offset_case IN LISTS release_offset_cases)
            string(REPLACE "|" ";" release_offset_fields "${release_offset_case}")
            list(GET release_offset_fields 0 release_offset_name)
            list(GET release_offset_fields 1 release_offset_shape)
            list(GET release_offset_fields 2 release_offset_expect)
            list(GET release_offset_fields 3 release_offset_keys)
            add_test(
                NAME xrfg_layer_release_offset_deep_hold_${release_offset_name}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_pipelined_deep_hold.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/release-offset-${release_offset_name}"
                    "-DSHAPE=${release_offset_shape}"
                    "-DEXPECT=${release_offset_expect}"
                    "-DEXTRA_KEYS=${release_offset_keys}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_release_offset.cmake")
            set_tests_properties(xrfg_layer_release_offset_deep_hold_${release_offset_name}
                PROPERTIES TIMEOUT 180)
        endforeach()
        # DCS Control (0284): the stall note through the real layer.
        add_test(
            NAME xrfg_layer_stall_note
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_pipelined_deep_hold.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/stall-note"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_stall_note.cmake")
        set_tests_properties(xrfg_layer_stall_note PROPERTIES TIMEOUT 60)
        set(release_offset_quiet_cases
            "hold|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|release_offset_unfit=1|-"
            "triple|dcs-triple-deep|ofxr_bridge_triple_deep.ini|pipelined_deep_hold=1,release_offset_unfit=1|-"
            "cadence|dcs-cadence|ofxr_bridge_adaptive_cadence_shallow.ini|release_offset_unfit=1|-"
            "held|dcs-cadence-held|ofxr_bridge_adaptive_cadence_shallow.ini|release_offset_unfit=1|3")
        foreach(release_offset_case IN LISTS release_offset_quiet_cases)
            string(REPLACE "|" ";" release_offset_fields "${release_offset_case}")
            list(GET release_offset_fields 0 release_offset_name)
            list(GET release_offset_fields 1 release_offset_mode)
            list(GET release_offset_fields 2 release_offset_ini)
            list(GET release_offset_fields 3 release_offset_keys)
            list(GET release_offset_fields 4 release_offset_c23)
            set(release_offset_arguments "")
            if(NOT release_offset_keys STREQUAL "-")
                list(APPEND release_offset_arguments "-DEXTRA_KEYS=${release_offset_keys}")
            endif()
            if(NOT release_offset_c23 STREQUAL "-")
                list(APPEND release_offset_arguments "-DC23_EXPECT=${release_offset_c23}")
            endif()
            add_test(
                NAME xrfg_layer_release_offset_adaptive_quiet_${release_offset_name}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/${release_offset_ini}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/release-offset-quiet-${release_offset_name}"
                    "-DMODE=${release_offset_mode}"
                    ${release_offset_arguments}
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_release_offset_quiet.cmake")
            set_tests_properties(xrfg_layer_release_offset_adaptive_quiet_${release_offset_name}
                PROPERTIES TIMEOUT 180)
        endforeach()
        # DCS Control (0050): the 2X deeper pipeline's hold on a pipelined
        # presenter (pipelined_deep_hold on and off), and frame generation
        # armed on a thread of its own while the runtime takes 80 ms per
        # private swapchain (async_arm on and off).
        foreach(deep_hold_case IN ITEMS pipelined_deep_hold pipelined_deep_hold_off
                async_arm async_arm_off)
            if(deep_hold_case MATCHES "^async_arm")
                set(deep_hold_mode dcs-async-arm)
            else()
                set(deep_hold_mode dcs-deep-hold)
            endif()
            if(deep_hold_case MATCHES "_off$")
                set(deep_hold_expect 0)
            else()
                set(deep_hold_expect 1)
            endif()
            add_test(
                NAME xrfg_layer_${deep_hold_case}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DHOLD_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_${deep_hold_case}.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/${deep_hold_case}"
                    "-DMODE=${deep_hold_mode}"
                    "-DEXPECT=${deep_hold_expect}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_pipelined_deep_hold.cmake")
            set_tests_properties(xrfg_layer_${deep_hold_case} PROPERTIES TIMEOUT 180)
        endforeach()
        # A second layer refused its private swapchains while the runtime keeps
        # the frame: the first one's go back once the runtime answers.
        add_test(
            NAME xrfg_layer_arm_refused_stalled
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_pipelined_deep_hold.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/arm-refused-stalled"
                "-DMODE=dcs-arm-refused"
                "-DEXPECT_FLIGHT=op=presenter_transition result=950 "
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_arm_refused_stalled PROPERTIES TIMEOUT 120)
        # Start-up stall (foveated round 5): `[ofxr] warm_private_images` on
        # and off, on the scenario whose first frames pass through and prime
        # (pacing tests: "async_arm" in their names puts them in that group)
        # on the application's thread (generation armed on the frame path).
        add_test(
            NAME xrfg_layer_async_arm_warm_private_images
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DWARM_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_warm_private_images.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/warm-private-images"
                "-DMODE=dcs-async-arm"
                "-DEXPECT=1"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_warm_private_images.cmake")
        set_tests_properties(xrfg_layer_async_arm_warm_private_images PROPERTIES TIMEOUT 180)
        add_test(
            NAME xrfg_layer_async_arm_warm_private_images_off
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DWARM_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_async_arm_off.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/warm-private-images-off"
                "-DMODE=dcs-async-arm"
                "-DEXPECT=0"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_warm_private_images.cmake")
        set_tests_properties(xrfg_layer_async_arm_warm_private_images_off PROPERTIES TIMEOUT 180)
        # Foveated frame generation: the two-layer shape (a periphery and a
        # focus projection layer per frame, each on one swapchain of two
        # slices) through the call chain's scenarios, with the Smoothness
        # buffer on (deep_pipeline=1; pipelined_deep_hold=1 where the scenario
        # has it): plain, the 2X hold, 3X, adaptive cadence between 2 and 3;
        # and once with the buffer off. Each scenario's composed twin is the
        # suite's own test of it where there is one (pipelined_deep_hold,
        # adaptive_cadence, shallow_dcs) and is added here where there is
        # none. Pacing tests: "deep_hold" in their names.
        # Not here: the scenarios that hold 1X (two:dcs-cadence-pause,
        # two:dcs-cadence-exit). On the WARP device an application with two
        # swapchains measures 14.7 ms of work a frame against the fake
        # runtime's 10 ms period, so adaptive cadence leaves 1X after its
        # first second (adaptive_switch 10), with the foveated key off as
        # well: the scenario cannot hold 1X in this shape on that device.
        set(two_layer_cases
            "off|dcs|ofxr_bridge_shallow_pipeline.ini|-"
            "plain|dcs|ofxr_bridge_pipelined_deep_hold.ini|-"
            "2x|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|-"
            "3x|dcs-triple-deep|ofxr_bridge_triple_deep.ini|pipelined_deep_hold=1"
            "auto|dcs-cadence|ofxr_bridge_adaptive_cadence.ini|-")
        foreach(two_layer_case IN LISTS two_layer_cases)
            string(REPLACE "|" ";" two_layer_fields "${two_layer_case}")
            list(GET two_layer_fields 0 two_layer_name)
            list(GET two_layer_fields 1 two_layer_mode)
            list(GET two_layer_fields 2 two_layer_ini)
            list(GET two_layer_fields 3 two_layer_extra)
            if(two_layer_extra STREQUAL "-")
                set(two_layer_extra "")
            endif()
            set(two_layer_variants 1)
            if(two_layer_name MATCHES "^(plain|3x)$")
                list(APPEND two_layer_variants 0)
            endif()
            foreach(two_layer_two IN LISTS two_layer_variants)
                if(two_layer_two)
                    set(two_layer_test xrfg_layer_two_layers_deep_hold_${two_layer_name})
                else()
                    set(two_layer_test xrfg_layer_two_layers_deep_hold_${two_layer_name}_twin)
                endif()
                add_test(
                    NAME ${two_layer_test}
                    COMMAND "${CMAKE_COMMAND}"
                        "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                        "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                        "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/${two_layer_ini}"
                        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/${two_layer_test}"
                        "-DMODE=${two_layer_mode}"
                        "-DTWO=${two_layer_two}"
                        "-DEXTRA_KEYS=${two_layer_extra}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_two_layers.cmake")
                set_tests_properties(${two_layer_test} PROPERTIES TIMEOUT 180)
            endforeach()
        endforeach()
        # The 2X release offset's scenario (0081: an application whose frame
        # Bugfix round (review finding 3 on 0080): a frame with one
        # projection layer while the swapchains of a two-layer frame are still
        # arming on their threads (the runtime slow at creating private
        # swapchains: 250 ms each, past the 400 ms the first frame waits).
        add_test(
            NAME xrfg_layer_two_layers_deep_hold_arming_single
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_shallow_pipeline.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/xrfg_layer_two_layers_deep_hold_arming_single"
                "-DMODE=dcs"
                "-DTWO=1"
                "-DSINGLE_SLOW_MS=250"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_two_layers.cmake")
        set_tests_properties(xrfg_layer_two_layers_deep_hold_arming_single PROPERTIES TIMEOUT 180)
        # DCS Control (0089): the first frame's focus layer comes with an
        # unfilled, wide field of view (a headset not tracked when the session
        # starts); the periphery role must still go to the periphery
        # swapchain (tests/layer_two_layers.cmake, ROLES).
        add_test(
            NAME xrfg_layer_two_layers_deep_hold_roles
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_shallow_pipeline.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/xrfg_layer_two_layers_deep_hold_roles"
                "-DMODE=dcs"
                "-DTWO=1"
                "-DROLES=1"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_two_layers.cmake")
        set_tests_properties(xrfg_layer_two_layers_deep_hold_roles PROPERTIES TIMEOUT 180)
        # DCS Control (0094): the same with Quad Views' opaque focus: no layer
        # blends, the focus layer cut to a rectangle; the layer order names the
        # periphery (tests/layer_two_layers.cmake, OPAQUE).
        add_test(
            NAME xrfg_layer_two_layers_deep_hold_roles_opaque
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_shallow_pipeline.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/xrfg_layer_two_layers_deep_hold_roles_opaque"
                "-DMODE=dcs"
                "-DTWO=1"
                "-DROLES=1"
                "-DOPAQUE=1"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_two_layers.cmake")
        set_tests_properties(xrfg_layer_two_layers_deep_hold_roles_opaque PROPERTIES TIMEOUT 180)
        # DCS Control (0099): the foveated single layer (COMPOSED: the layer
        # composes each frame's two layers into one): the shallow pipeline, the
        # 2X hold, 3X, adaptive cadence and Quad Views' opaque focus, every
        # frame checked by the fake runtime (one opaque layer on the composed
        # swapchain's two slices, alpha 255) besides the scenario's own verdict.
        set(two_layer_composed_cases
            "off|dcs|ofxr_bridge_shallow_pipeline.ini|-|-"
            "2x|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|-|-"
            "3x|dcs-triple-deep|ofxr_bridge_triple_deep.ini|pipelined_deep_hold=1|-"
            "auto|dcs-cadence|ofxr_bridge_adaptive_cadence.ini|-|-"
            "opaque|dcs|ofxr_bridge_shallow_pipeline.ini|-|-DOPAQUE=1"
            # DCS Control (0101): three compositions refused as a timed-out
            # slot wait: those frames go as two layers, composing comes back.
            "refused|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|-|-DREFUSALS=3"
            "too_large|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|foveated_single_layer_scale=150|-DLARGEST=16")
        foreach(two_layer_case IN LISTS two_layer_composed_cases)
            string(REPLACE "|" ";" two_layer_fields "${two_layer_case}")
            list(GET two_layer_fields 0 two_layer_name)
            list(GET two_layer_fields 1 two_layer_mode)
            list(GET two_layer_fields 2 two_layer_ini)
            list(GET two_layer_fields 3 two_layer_extra)
            list(GET two_layer_fields 4 two_layer_define)
            if(two_layer_extra STREQUAL "-")
                set(two_layer_extra "")
            endif()
            if(two_layer_define STREQUAL "-")
                set(two_layer_define "-DUNUSED=1")
            endif()
            set(two_layer_test xrfg_layer_two_layers_deep_hold_composed_${two_layer_name})
            add_test(
                NAME ${two_layer_test}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/${two_layer_ini}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/${two_layer_test}"
                    "-DMODE=${two_layer_mode}"
                    "-DTWO=1"
                    "-DCOMPOSED=1"
                    "${two_layer_define}"
                    "-DEXTRA_KEYS=${two_layer_extra}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_two_layers.cmake")
            set_tests_properties(${two_layer_test} PROPERTIES TIMEOUT 180)
        endforeach()
        # DCS Control (0289): an overlay's swapchain made and given back, then
        # both layers' swapchains replaced, with the foveated single layer and
        # the new ones armed on threads of their own.
        add_test(
            NAME xrfg_layer_two_layers_deep_hold_live_swapchains
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_async_arm.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/xrfg_layer_two_layers_deep_hold_live_swapchains"
                "-DMODE=dcs-async-arm"
                "-DTWO=1"
                "-DCOMPOSED=1"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_two_layers.cmake")
        set_tests_properties(xrfg_layer_two_layers_deep_hold_live_swapchains PROPERTIES TIMEOUT 180
            ENVIRONMENT "XRFG_TEST_LIVE_SWAPCHAINS=1;XRFG_TEST_OWN_BINDING_QUEUE=1")
        # DCS Control (0258): `[ofxr] private_ring_textures`: every image shown
        # has its own frame's colour, with the key off (the judge itself) and
        # on: 2X, 3X, adaptive (1X to 3X and back), the shallow depth, and
        # refused compositions whose runtime swapchains had gone back. Judged on
        # the images alone, never on the scenario's pacing (TINT in
        # tests/layer_call_chain.cpp): no quiet machine needed, no label.
        set(two_layer_tint_cases
            "off_2x|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|-|-DTINT=1"
            "off_3x|dcs-triple-deep|ofxr_bridge_triple_deep.ini|pipelined_deep_hold=1|-DTINT=1"
            "off_auto|dcs-cadence|ofxr_bridge_adaptive_cadence.ini|-|-DTINT=1"
            "shallow|dcs|ofxr_bridge_shallow_pipeline.ini|private_ring_textures=1|-DTEXTURES=1"
            "2x|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1|-DTEXTURES=1"
            "3x|dcs-triple-deep|ofxr_bridge_triple_deep.ini|pipelined_deep_hold=1,private_ring_textures=1|-DTEXTURES=1,-DFALLBACK_IDLE_MS=1"
            "auto|dcs-cadence|ofxr_bridge_adaptive_cadence.ini|private_ring_textures=1|-DTEXTURES=1,-DFALLBACK_IDLE_MS=1"
            "off_modes|dcs-cadence|ofxr_bridge_adaptive_cadence.ini|-|-DMODES=1"
            "modes|dcs-cadence|ofxr_bridge_adaptive_cadence.ini|private_ring_textures=1|-DTEXTURES=1,-DMODES=1,-DFALLBACK_IDLE_MS=1"
            "refused|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1|-DTEXTURES=1,-DREFUSALS=3,-DFALLBACK_IDLE_MS=1"
            # 0280: the runtime refuses the swapchains made again for 250 ms: not asked at every frame.
            "refused_create|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1|-DTEXTURES=1,-DWAIT_TIMEOUTS=90,-DREMAKE_REFUSE_MS=250,-DFALLBACK_IDLE_MS=1"
            # 0279: the runtime gives the composed image late: the same image waited for again, then composed again.
            "off_wait_late|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|-|-DWAIT_TIMEOUTS=5"
            "wait_late|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1|-DTEXTURES=1,-DWAIT_TIMEOUTS=5,-DFALLBACK_IDLE_MS=1"
            # 0286: several composed images late: one long wait a session, and after ten of them two layers for good.
            "off_images_late|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|-|-DLATE_IMAGES=3"
            "off_always_late|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|-|-DLATE_IMAGES=10000"
            "always_late|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1|-DTEXTURES=1,-DLATE_IMAGES=10000"
            # 0258: with a refused prime every 60th frame, passed through or kept by cold_busy_wait_us (0256).
            "off_late_kept|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|cold_busy_wait_us=10000|-DREFUSE_US=2000,-DEXPECT_KEPT=1"
            "late|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1|-DTEXTURES=1,-DREFUSE_US=60000,-DFALLBACK_IDLE_MS=1"
            "late_kept|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1,cold_busy_wait_us=10000|-DTEXTURES=1,-DREFUSE_US=2000,-DEXPECT_KEPT=1,-DFALLBACK_IDLE_MS=1"
            "late_bound|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1,cold_busy_wait_us=10000|-DTEXTURES=1,-DREFUSE_US=60000,-DFALLBACK_IDLE_MS=1"
            # A pair refused as busy (GitHub #100): the frame is composed as every other, never two layers
            # (with ring textures only: without them the old path stays).
            "pair_busy|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1|-DTEXTURES=1,-DREFUSE_PAIRS=1,-DFALLBACK_IDLE_MS=1"
            "pair_busy_3x|dcs-triple-deep|ofxr_bridge_triple_deep.ini|pipelined_deep_hold=1,private_ring_textures=1|-DTEXTURES=1,-DREFUSE_PAIRS=1,-DFALLBACK_IDLE_MS=1"
            "in_place_pair_busy|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1,current_in_place=1|-DTEXTURES=1,-DIN_PLACE=1,-DREFUSE_PAIRS=1,-DFALLBACK_IDLE_MS=1"
            # 0264: late with the last read of the history slot instead: refused without a key, kept or given
            # up at the bound with one, a prime by either key and a second swapchain's pair by busy_wait_us.
            "source|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1|-DTEXTURES=1,-DREFUSE_US=2000,-DSOURCE=prime,-DEXPECT=refused"
            "source_kept|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1,cold_busy_wait_us=10000|-DTEXTURES=1,-DREFUSE_US=2000,-DSOURCE=prime,-DEXPECT=kept"
            "source_prime|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1,prime_busy_wait_us=10000|-DTEXTURES=1,-DREFUSE_US=2000,-DSOURCE=prime,-DEXPECT=kept"
            "source_bound|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1,cold_busy_wait_us=10000|-DTEXTURES=1,-DREFUSE_US=60000,-DSOURCE=prime,-DEXPECT=bound"
            "source_pair|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1|-DTEXTURES=1,-DREFUSE_US=500,-DSOURCE=pair,-DEXPECT=refused"
            "source_pair_kept|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1,busy_wait_us=2000|-DTEXTURES=1,-DREFUSE_US=500,-DSOURCE=pair,-DEXPECT=kept"
            # 0270: the second synthetic slot's first two textures fail: tried again, and 3X comes later.
            "second_slot|dcs-cadence|ofxr_bridge_adaptive_cadence_shallow.ini|private_ring_textures=1|-DTEXTURES=1,-DSECOND_TEXTURE_FAILS=2"
            # 0281: the first two second slots come with another image count: tried again, and 3X comes later.
            "off_second_slot_count|dcs-cadence|ofxr_bridge_adaptive_cadence_shallow.ini|-|-DSECOND_TEXTURE_FAILS=0,-DSECOND_SLOT_SHORT=2"
            # The first four second slots of the real frames, too: made again, and generation comes as ever.
            "off_current_slot_count|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|-|-DTINT=1,-DCURRENT_SLOT_SHORT=4"
            # And with triple_depth_keep (0257), every 40th release a slot late.
            "3x_keep|dcs-triple-deep|ofxr_bridge_triple_deep.ini|pipelined_deep_hold=1,private_ring_textures=1,triple_depth_keep=1|-DTEXTURES=1,-DHOLD_WAKE_LATE=40,-DFALLBACK_IDLE_MS=1"
            # DCS Control (0278): `[ofxr] current_in_place`: real frames composed from the history's texture itself.
            "in_place_shallow|dcs|ofxr_bridge_shallow_pipeline.ini|private_ring_textures=1,current_in_place=1|-DTEXTURES=1,-DIN_PLACE=1"
            "in_place_2x|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1,current_in_place=1|-DTEXTURES=1,-DIN_PLACE=1"
            "in_place_3x|dcs-triple-deep|ofxr_bridge_triple_deep.ini|pipelined_deep_hold=1,private_ring_textures=1,current_in_place=1|-DTEXTURES=1,-DIN_PLACE=1,-DFALLBACK_IDLE_MS=1"
            "in_place_auto|dcs-cadence|ofxr_bridge_adaptive_cadence.ini|private_ring_textures=1,current_in_place=1|-DTEXTURES=1,-DIN_PLACE=1,-DFALLBACK_IDLE_MS=1"
            "in_place_modes|dcs-cadence|ofxr_bridge_adaptive_cadence.ini|private_ring_textures=1,current_in_place=1|-DTEXTURES=1,-DIN_PLACE=1,-DMODES=1,-DFALLBACK_IDLE_MS=1"
            "in_place_refused|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1,current_in_place=1|-DTEXTURES=1,-DIN_PLACE=1,-DREFUSALS=3,-DFALLBACK_IDLE_MS=1"
            "in_place_late|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|private_ring_textures=1,current_in_place=1|-DTEXTURES=1,-DIN_PLACE=1,-DREFUSE_US=60000,-DFALLBACK_IDLE_MS=1")
        foreach(two_layer_case IN LISTS two_layer_tint_cases)
            string(REPLACE "|" ";" two_layer_fields "${two_layer_case}")
            list(GET two_layer_fields 0 two_layer_name)
            list(GET two_layer_fields 1 two_layer_mode)
            list(GET two_layer_fields 2 two_layer_ini)
            list(GET two_layer_fields 3 two_layer_extra)
            list(GET two_layer_fields 4 two_layer_define)
            string(REPLACE "," ";" two_layer_define "${two_layer_define}")
            if(two_layer_extra STREQUAL "-")
                set(two_layer_extra "")
            endif()
            set(two_layer_test xrfg_layer_private_ring_textures_${two_layer_name})
            add_test(
                NAME ${two_layer_test}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/${two_layer_ini}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/${two_layer_test}"
                    "-DMODE=${two_layer_mode}"
                    "-DTWO=1"
                    "-DCOMPOSED=1"
                    "-DTINT=1"
                    ${two_layer_define}
                    "-DEXTRA_KEYS=${two_layer_extra}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_two_layers.cmake")
            set_tests_properties(${two_layer_test} PROPERTIES TIMEOUT 180)
        endforeach()
        # DCS Control (0277): `[ofxr] composed_ring_textures`: the same judge without
        # foveated layers: every image reaches the runtime through one swapchain per
        # application swapchain. The flat_ cases run it with the key off.
        foreach(two_layer_case IN ITEMS
                "flat_2x|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|0"
                "2x|dcs-deep-hold|ofxr_bridge_pipelined_deep_hold.ini|1"
                "shallow|dcs|ofxr_bridge_shallow_pipeline.ini|1"
                "flat_3x|dcs-triple-deep|ofxr_bridge_triple_deep.ini|0"
                "3x|dcs-triple-deep|ofxr_bridge_triple_deep.ini|1"
                "auto|dcs-cadence|ofxr_bridge_adaptive_cadence.ini|1"
                "second_slot|dcs-cadence|ofxr_bridge_adaptive_cadence_shallow.ini|1"
                "modes|dcs-cadence|ofxr_bridge_adaptive_cadence.ini|1M")
            string(REPLACE "|" ";" two_layer_fields "${two_layer_case}")
            list(GET two_layer_fields 0 two_layer_name)
            list(GET two_layer_fields 1 two_layer_mode)
            list(GET two_layer_fields 2 two_layer_ini)
            list(GET two_layer_fields 3 two_layer_key)
            set(two_layer_define "")
            if(NOT two_layer_key STREQUAL "0")
                set(two_layer_define "-DSHARED=1" "-DEXTRA_KEYS=composed_ring_textures=1")
            endif()
            if(two_layer_key STREQUAL "1M")
                list(APPEND two_layer_define "-DMODES=1")
            endif()
            set(two_layer_test xrfg_layer_composed_ring_textures_${two_layer_name})
            add_test(
                NAME ${two_layer_test}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/${two_layer_ini}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/${two_layer_test}"
                    "-DMODE=${two_layer_mode}"
                    "-DTWO=1"
                    "-DFLAT=1"
                    "-DTINT=1"
                    "-DFALLBACK_IDLE_MS=1"
                    ${two_layer_define}
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_two_layers.cmake")
            set_tests_properties(${two_layer_test} PROPERTIES TIMEOUT 180)
        endforeach()
        # is heavy, light, then heavy again; tests/layer_release_offset.cmake)
        # in the two-layer shape, where the tree has that patch: the flight
        # that showed the stale offset was a two-layer one.
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_release_offset.cmake")
            add_test(
                NAME xrfg_layer_two_layers_deep_hold_release_offset
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DBASE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_pipelined_deep_hold.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/xrfg_layer_two_layers_deep_hold_release_offset"
                    "-DSHAPE=12000:300/17000:20/3000:300/12000:600"
                    "-DEXPECT=fixed"
                    "-DTWO=1"
                    "-DEXTRA_KEYS=adaptive_frame_gen=0"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_release_offset.cmake")
            set_tests_properties(xrfg_layer_two_layers_deep_hold_release_offset
                PROPERTIES TIMEOUT 180)
        endif()
        # DCS Control (0034): adaptive at the shallow depth, starting in 2X:
        # the synthetic ring's second slot is made only when 3X first needs
        # it, and 3X starts only once it is in (one synthetic slot while 2X
        # holds: xrfg_layer_adaptive_2x_*).
        add_test(
            NAME xrfg_layer_adaptive_lazy_slot
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DADAPTIVE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_adaptive_lazy.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/adaptive-lazy-slot"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_adaptive_lazy_slot.cmake")
        set_tests_properties(xrfg_layer_adaptive_lazy_slot PROPERTIES TIMEOUT 120)
        # DCS Control (0032): the same with `adaptive_cadence=0` written out:
        # whole-mode 2X/3X exactly as with no key.
        add_test(
            NAME xrfg_layer_adaptive_frame_gen_cadence_off
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DADAPTIVE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_adaptive_cadence_off.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/adaptive-frame-gen-cadence-off"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_adaptive_frame_gen.cmake")
        set_tests_properties(xrfg_layer_adaptive_frame_gen_cadence_off PROPERTIES TIMEOUT 120)
        # DCS Control (0032): adaptive cadence - each application frame's own
        # synthetics, alternating one and two, in 2X's shape.
        add_test(
            NAME xrfg_layer_adaptive_cadence
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DCADENCE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_adaptive_cadence.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/adaptive-cadence"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_adaptive_cadence.cmake")
        set_tests_properties(xrfg_layer_adaptive_cadence PROPERTIES TIMEOUT 120)
        # DCS Control (0059): adaptive cadence under pipelined_deep_hold - the
        # exit from 1X (told time and synthetic), a light application handed
        # over a few ms after its slot (no slot missed at 1X), and a prime
        # held 150 ms (the presenter keeps its slots). Pacing tests: their
        # names have "adaptive" in them (build-ofxr-djules75.ps1).
        # DCS Control (0060): and an application gone idle at 1X (no slot
        # re-presented after two periods).
        # DCS Control (0061): an idle again after re-entering 1X (one 408
        # each), a 95 ms stall at 1X (re-presented, no 408) and a close at 1X
        # (the teardown's 408).
        # DCS Control (0135): and stall_left, the stall's prime held as 1X is
        # left on the work.
        # DCS Control (0138): and stall_two / steady_two, the stall's shape at
        # a steady 2X (adaptive cadence held at 2), with and without the held
        # pair; their fixed-2X twins follow the loop.
        # slots_two / slots_one: a refresh the runtime predicts twice, and one it
        # skips, at 2 and at 1X (the told times after it). kept_two: the frame a
        # late slot shows, dropped by a settings change after it was chosen.
        foreach(cadence_case IN ITEMS exit jitter stall stall_left stall_two steady_two
                slots_two slots_one kept_two
                idle reidle pause close)
            add_test(
                NAME xrfg_layer_adaptive_cadence_${cadence_case}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DCADENCE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_adaptive_cadence_deep_hold.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/adaptive-cadence-${cadence_case}"
                    "-DMODE=dcs-cadence-${cadence_case}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_adaptive_cadence_59.cmake")
            set_tests_properties(xrfg_layer_adaptive_cadence_${cadence_case}
                PROPERTIES TIMEOUT 120)
        endforeach()
        # DCS Control (0160): free cadence's key absent on dcs-cadence's load
        # and ini (no free cadence record); the key on in the call chain's
        # dcs-free-cadence (a load of 2.6 periods, a heavy stretch, 1.5
        # periods; on a fixed display grid), without and with
        # pipelined_deep_hold (the app's default). Pacing tests ("adaptive"
        # in the name).
        # DCS Control (0210): and `slots`, free cadence's slots on the
        # deep-hold copy (dcs-free-cadence-slots): configured (42 a=0), a pair
        # placed for nearly every free frame (42 a=1; one per engagement while
        # a free frame's release stood at the last hold's) and record 41 a=2
        # once a second, each window timed and never over 1.5 s; and the
        # readiness latency stays that of a frame (MAX_LATENCY_US): a free
        # frame's release is its xrWaitFrame's return (the on cases log no
        # readiness latency in this scenario).
        # DCS Control (0220): and live, dcs-free-cadence-live: the same
        # load with free_cadence and free_cadence_slots rewritten while the
        # session runs (free cadence on, its slots on, slots off, free cadence
        # off): four record 43 in that order, each with the QPC of its switch,
        # the watcher's four live_settings 147, the modes' own records (40 a=0
        # three times, 42 a=0 once), free cadence active again after the
        # switches (40 a=1 at least three times), no request ignored (44).
        # DCS Control (0219): and `ahead`, the slots case with DCS's one-ahead
        # wait (dcs-free-cadence-ahead): the next frame's wait joined only
        # after this frame's xrEndFrame; the planner's second (40 a=7) once a
        # second.
        # DCS Control (0219, harness amendment 2026-12-10): the deep-pipeline
        # cases (on_deep_hold as dcs-free-cadence-deep, slots, ahead) judged by
        # the deep hold's arithmetic (the call chain's validation) and never
        # fallen back (FORBID record 40 a=2); and `light`, the ahead case at
        # 1.6 periods, where 2 fits and the planner has to take it (0160 held
        # 3: the B arms' lock).
        set(free_fell_back "-DFORBID=op=adaptive_switch result=40 dur_us=[0-9]+ a=2 ")
        foreach(free_case IN ITEMS off on on_deep_hold slots ahead light live)
            set(free_count "")
            set(free_latency "")
            set(free_forbid "")
            if(free_case STREQUAL "on")
                set(free_ini "ofxr_bridge_free_cadence.ini")
                set(free_mode "dcs-free-cadence")
                set(free_off "")
            elseif(free_case STREQUAL "on_deep_hold")
                set(free_ini "ofxr_bridge_free_cadence_deep_hold.ini")
                set(free_mode "dcs-free-cadence-deep")
                set(free_off "")
                set(free_forbid "${free_fell_back}")
            elseif(free_case STREQUAL "slots")
                set(free_ini "ofxr_bridge_free_cadence_slots.ini")
                set(free_mode "dcs-free-cadence-slots")
                set(free_off "")
                set(free_forbid "${free_fell_back}")
                set(free_count
                    "-DREQUIRE_COUNT=op=adaptive_switch result=42 dur_us=0 a=0 =>1@@op=adaptive_switch result=42 dur_us=0 a=1 =>200@@op=adaptive_switch result=41 dur_us=[0-9]+ a=2 =>5"
                    "-DSLOT_WINDOW_MAX_US=1500000")
                set(free_latency "-DMAX_LATENCY_US=150000")
            elseif(free_case STREQUAL "ahead")
                set(free_ini "ofxr_bridge_free_cadence_slots.ini")
                set(free_mode "dcs-free-cadence-ahead")
                set(free_off "")
                set(free_forbid "${free_fell_back}")
                set(free_count
                    "-DREQUIRE_COUNT=op=adaptive_switch result=42 dur_us=0 a=1 =>200@@op=adaptive_switch result=40 dur_us=[0-9]+ a=7 =>5"
                    "-DSLOT_WINDOW_MAX_US=1500000")
                set(free_latency "-DMAX_LATENCY_US=150000")
            elseif(free_case STREQUAL "light")
                set(free_ini "ofxr_bridge_free_cadence_slots.ini")
                set(free_mode "dcs-free-cadence-light")
                set(free_off "")
                set(free_forbid "${free_fell_back}")
                set(free_count
                    "-DREQUIRE_COUNT=op=adaptive_switch result=42 dur_us=0 a=1 =>200@@op=adaptive_switch result=40 dur_us=[0-9]+ a=7 =>5"
                    "-DSLOT_WINDOW_MAX_US=1500000")
                set(free_latency "-DMAX_LATENCY_US=150000")
            elseif(free_case STREQUAL "live")
                set(free_ini "ofxr_bridge_free_cadence_live.ini")
                set(free_mode "dcs-free-cadence-live")
                set(free_off "")
                set(free_forbid "${free_fell_back}")
                set(free_count
                    "-DREQUIRE=op=adaptive_switch result=43 dur_us=0 a=1 b=0 c=[1-9][0-9]*.*op=adaptive_switch result=43 dur_us=0 a=3 b=1 c=[1-9][0-9]*.*op=adaptive_switch result=43 dur_us=0 a=1 b=3 c=[1-9][0-9]*.*op=adaptive_switch result=43 dur_us=0 a=0 b=1 c=[1-9][0-9]*@@op=live_settings result=147 dur_us=0 a=1 b=0 @@op=live_settings result=147 dur_us=0 a=3 b=1 @@op=live_settings result=147 dur_us=0 a=1 b=3 @@op=live_settings result=147 dur_us=0 a=0 b=1 "
                    "-DREQUIRE_COUNT=op=adaptive_switch result=40 dur_us=0 a=0 =>3@@op=adaptive_switch result=40 dur_us=0 a=1 =>3@@op=adaptive_switch result=42 dur_us=0 a=0 =>1"
                    "-DREQUIRE_EXACT=op=adaptive_switch result=43 =>4@@op=adaptive_switch result=44 =>0@@op=adaptive_switch result=42 dur_us=0 a=0 =>1@@op=live_settings result=147 =>4")
            else()
                set(free_ini "ofxr_bridge_adaptive_cadence.ini")
                set(free_mode "dcs-cadence")
                set(free_off "-DKEY_OFF=1")
            endif()
            add_test(
                NAME xrfg_layer_adaptive_free_cadence_${free_case}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DCADENCE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/${free_ini}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/adaptive-free-cadence-${free_case}"
                    "-DMODE=${free_mode}"
                    ${free_off}
                    ${free_count}
                    ${free_latency}
                    ${free_forbid}
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_free_cadence.cmake")
            set_tests_properties(xrfg_layer_adaptive_free_cadence_${free_case}
                PROPERTIES TIMEOUT 120)
        endforeach()
        # DCS Control (0138): the steady 2X deadline at a fixed 2X (no
        # adaptive control), with and without the held pair.
        foreach(fixed_two_case IN ITEMS stall steady)
            add_test(
                NAME xrfg_layer_fixed_two_${fixed_two_case}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DCADENCE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_fixed_two_deep_hold.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/fixed-two-${fixed_two_case}"
                    "-DMODE=dcs-cadence-${fixed_two_case}_two"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_adaptive_cadence_59.cmake")
            set_tests_properties(xrfg_layer_fixed_two_${fixed_two_case}
                PROPERTIES TIMEOUT 120)
        endforeach()
        # DCS Control (0138): the kill switch, `steady_2x_deadline=0`: the
        # held pair leaves the presenter waiting, as before 0138.
        add_test(
            NAME xrfg_layer_fixed_two_stall_off
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DCADENCE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_fixed_two_deep_hold_off.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/fixed-two-stall-off"
                "-DMODE=dcs-cadence-stall_two"
                "-DEXPECT_TWO_GAP=1"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_adaptive_cadence_59.cmake")
        set_tests_properties(xrfg_layer_fixed_two_stall_off PROPERTIES TIMEOUT 120)
        # DCS Control (0079): adaptive cadence at the shallow depth, which no
        # scenario above runs: dcs-cadence itself, and GitHub #23's flights
        # of 2026-11-15 (layer_cadence_23.cmake) - a runtime that holds
        # xrEndFrame for a first synthetic (held), missed slots a cadence of
        # 3 does not cure (limit) and long frames at 1X (hitch) - each with
        # `[ofxr] cadence_accountable` on (no key) and off. Pacing tests:
        # their names have "adaptive" in them.
        set(cadence_23_records
            "op=presenter_transition result=80[23] @@op=adaptive_switch result=1[67] ")
        set(cadence_23_armed "op=presenter_transition result=410 dur_us=0 a=[0-9]+ b=1")
        set(cadence_23_cases
            "shallow|dcs-cadence||-DREQUIRE=op=adaptive_switch result=8 "
            "held|dcs-cadence-held|3|-DAFTER=${cadence_23_armed}|-DAFTER_FORBID=op=adaptive_switch result=16 "
            "limit|dcs-cadence-limit|2|-DREQUIRE=op=adaptive_switch result=16 "
            "hitch|dcs-cadence-hitch|1|-DFORBID=op=adaptive_switch result=9 @@${cadence_23_records}"
            "shallow_off|dcs-cadence||-DFORBID=${cadence_23_records}"
            "held_off|dcs-cadence-held|3|-DREQUIRE=${cadence_23_armed}|-DFORBID=${cadence_23_records}"
            "limit_off|dcs-cadence-limit|3|-DFORBID=${cadence_23_records}"
            "hitch_off|dcs-cadence-hitch|1|-DFORBID=op=adaptive_switch result=9 @@${cadence_23_records}"
            # DCS Control (0241), GitHub #79: the Smoothness buffer on and a
            # panel on every frame, so the buffer's hold has nothing to
            # re-present (no 406). From 1X through a load (11): the release
            # is moved a slot earlier instead (802) and 2 is kept; off, as
            # before 0241, 3 is stayed at. And limit's missed slots, which 3
            # does not cure: 2 is gone back to (16). DCS Control (0291): since
            # then the hold works beside a panel, so these four are with
            # `pipelined_deep_hold_panels=0`; panel_hold is the first without
            # it: 2 is kept by the hold, and no release is moved.
            "panel|dcs-cadence-panel|2|-DDEEP=1|-DREQUIRE=op=adaptive_switch result=11 @@op=presenter_transition result=802 |-DFORBID=op=presenter_transition result=406 "
            "panel_limit|dcs-cadence-panel-limit|2|-DDEEP=1|-DREQUIRE=op=adaptive_switch result=16 |-DFORBID=op=presenter_transition result=406 "
            "panel_limit_off|dcs-cadence-panel-limit|3|-DDEEP=1|-DKEYS=cadence_accountable=0|-DFORBID=${cadence_23_records}"
            "panel_off|dcs-cadence-panel|3|-DDEEP=1|-DKEYS=cadence_accountable=0|-DFORBID=${cadence_23_records}"
            "panel_hold|dcs-cadence-panel|2|-DDEEP=1|-DREQUIRE=op=adaptive_switch result=11 @@op=presenter_transition result=406 |-DFORBID=${cadence_23_records}"
            # One frame in a hundred with the panel: the buffer as ever.
            "panel_single|dcs-cadence-panel-single|2|-DDEEP=1|-DREQUIRE=op=presenter_transition result=406 |-DFORBID=${cadence_23_records}")
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_adaptive_cadence_deep_hold.ini" cadence_23_panel_ini)
        string(REPLACE "[ofxr]" "[ofxr]\npipelined_deep_hold_panels=0" cadence_23_panel_ini "${cadence_23_panel_ini}")
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_adaptive_cadence_panel.ini" "${cadence_23_panel_ini}")
        foreach(cadence_23_case IN LISTS cadence_23_cases)
            string(REPLACE "|" ";" cadence_23_fields "${cadence_23_case}")
            list(GET cadence_23_fields 0 cadence_23_name)
            list(GET cadence_23_fields 1 cadence_23_mode)
            list(GET cadence_23_fields 2 cadence_23_expect)
            list(SUBLIST cadence_23_fields 3 -1 cadence_23_checks)
            list(REMOVE_ITEM cadence_23_checks "")
            if(NOT cadence_23_expect STREQUAL "")
                list(APPEND cadence_23_checks "-DEXPECT=${cadence_23_expect}")
            endif()
            if(cadence_23_name MATCHES "^panel_(hold|single)$")
                set(cadence_23_ini "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_adaptive_cadence_deep_hold.ini")
            elseif(cadence_23_name MATCHES "^panel")
                set(cadence_23_ini "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_adaptive_cadence_panel.ini")
            elseif(cadence_23_name MATCHES "_off$")
                set(cadence_23_ini "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_adaptive_cadence_shallow_off.ini")
            else()
                set(cadence_23_ini "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_adaptive_cadence_shallow.ini")
            endif()
            add_test(
                NAME xrfg_layer_adaptive_cadence_${cadence_23_name}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DCADENCE_INI=${cadence_23_ini}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/adaptive-cadence-${cadence_23_name}"
                    "-DMODE=${cadence_23_mode}"
                    ${cadence_23_checks}
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_cadence_23.cmake")
            set_tests_properties(xrfg_layer_adaptive_cadence_${cadence_23_name}
                PROPERTIES TIMEOUT 120)
        endforeach()
        # DCS Control (0131): the same runtime at a FIXED 2X with adaptive
        # control off (review finding 2): 0078's detector arms on the frame's
        # own fence and the lead steps; on a runtime that returns at once
        # neither is ever written. Pacing tests ("adaptive" in the name).
        set(leader_fixed_armed "op=presenter_transition result=410 dur_us=0 a=[0-9]+ b=1")
        # DCS Control (0133): both with `leader_lead_fixed=1`; "off" is the
        # held runtime without that key (the default): nothing may arm, as in
        # 0.7.2, and the rate is not judged.
        set(leader_fixed_cases
            "held|dcs-leader-fixed|ofxr_bridge_leader_fixed.ini|-DREQUIRE=${leader_fixed_armed}@@op=presenter_transition result=411 "
            "free|dcs-leader-fixed-free|ofxr_bridge_leader_fixed.ini|-DFORBID=op=presenter_transition result=41[01] "
            "off|dcs-leader-fixed-off|ofxr_bridge_leader_fixed_off.ini|-DFORBID=op=presenter_transition result=41[01] ")
        foreach(leader_fixed_case IN LISTS leader_fixed_cases)
            string(REPLACE "|" ";" leader_fixed_fields "${leader_fixed_case}")
            list(GET leader_fixed_fields 0 leader_fixed_name)
            list(GET leader_fixed_fields 1 leader_fixed_mode)
            list(GET leader_fixed_fields 2 leader_fixed_ini)
            list(GET leader_fixed_fields 3 leader_fixed_check)
            add_test(
                NAME xrfg_layer_adaptive_off_leader_fixed_${leader_fixed_name}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DCADENCE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/${leader_fixed_ini}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/leader-fixed-${leader_fixed_name}"
                    "-DMODE=${leader_fixed_mode}"
                    "-DFIXED=1"
                    "-DEXPECT=2"
                    "${leader_fixed_check}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_cadence_23.cmake")
            set_tests_properties(xrfg_layer_adaptive_off_leader_fixed_${leader_fixed_name}
                PROPERTIES TIMEOUT 120)
        endforeach()
        # DCS VR Control (0004): adaptive control judges throughput, not
        # pipeline latency. An application whose frames take far longer end to
        # end than either its CPU or its GPU needs per frame goes to 2X; one
        # whose GPU cannot hold two periods stays in 3X.
        foreach(case down gpu)
            add_test(
                NAME xrfg_layer_adaptive_throughput_${case}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DADAPTIVE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_adaptive.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/adaptive-throughput-${case}"
                    "-DCASE=${case}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_adaptive_throughput.cmake")
            set_tests_properties(xrfg_layer_adaptive_throughput_${case} PROPERTIES TIMEOUT 120)
        endforeach()
        # Adaptive starting in 2X with the deeper pipeline off still reserves
        # 3X's synthetic ring (the call chain expects two synthetic slots
        # whenever adaptive_frame_gen=1), and the scenarios hold as they are.
        foreach(mode default steamvr-presenter flight-simulator dcs)
            add_test(
                NAME xrfg_layer_adaptive_2x_${mode}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_adaptive_shallow.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/adaptive-2x-${mode}"
                    "-DMODE=${mode}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
            set_tests_properties(xrfg_layer_adaptive_2x_${mode} PROPERTIES TIMEOUT 60)
        endforeach()

        # The D3D11 bridge needs d3d11_bridge=1, which the shipped ini
        # leaves off: the application binds a real D3D11 device and the fake
        # runtime takes the D3D12 session the layer hands it.
        add_test(
            NAME xrfg_layer_d3d11_bridge
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/d3d11-bridge"
                "-DMODE=d3d11-bridge"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_d3d11_bridge PROPERTIES TIMEOUT 60)

        # DCS Control (0289): the same bridge, an overlay's swapchain made and
        # given back twice while pairs go out, then the projection's replaced:
        # generation pauses for none of the creations. With the lazy runtime
        # swapchains (0008), and without them the overlay's part.
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge.ini" live_swapchains_ini)
        string(REPLACE "[ofxr]" "[ofxr]\nlazy_runtime_swapchains=0" live_swapchains_ini "${live_swapchains_ini}")
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_d3d11_bridge_not_lazy.ini" "${live_swapchains_ini}")
        foreach(live_swapchains_case IN ITEMS lazy not_lazy)
            set(live_swapchains_ini "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge.ini")
            if(live_swapchains_case STREQUAL "not_lazy")
                set(live_swapchains_ini "${CMAKE_CURRENT_BINARY_DIR}/ofxr_bridge_d3d11_bridge_not_lazy.ini")
            endif()
            add_test(
                NAME xrfg_layer_d3d11_bridge_live_swapchains_${live_swapchains_case}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DPIPELINE_INI=${live_swapchains_ini}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/d3d11-bridge-live-swapchains-${live_swapchains_case}"
                    "-DMODE=d3d11-bridge"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
            set_tests_properties(xrfg_layer_d3d11_bridge_live_swapchains_${live_swapchains_case} PROPERTIES
                TIMEOUT 60 ENVIRONMENT "XRFG_TEST_LIVE_SWAPCHAINS=1")
        endforeach()

        # The same bridge with an application that keeps one image acquired
        # ahead and restarts the session with it outstanding: the runtime
        # image has to receive what was painted, every frame.
        add_test(
            NAME xrfg_layer_d3d11_bridge_acquire_ahead
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/d3d11-bridge-acquire-ahead"
                "-DMODE=d3d11-bridge-acquire-ahead"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_d3d11_bridge_acquire_ahead PROPERTIES TIMEOUT 60)

        # The same bridge with a swapchain the application keeps releasing
        # through a stretch of frames that name no layer, as DCS's quad-view
        # swapchains behind Quad Views: copies and history captures stop after
        # 30 such frames, the frame that names it again carries its last
        # release, and generation restarts from a prime.
        add_test(
            NAME xrfg_layer_d3d11_bridge_unsubmitted
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/d3d11-bridge-unsubmitted"
                "-DMODE=d3d11-bridge-unsubmitted"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_d3d11_bridge_unsubmitted PROPERTIES TIMEOUT 60)

        # DCS VR Control (0006): while generation runs the bridge leaves the
        # runtime's images alone, and a frame that falls back to the
        # application's own composition mid-run (a sub-image change
        # quarantines generation) finds them caught up at its submission;
        # and a colour swapchain no frame names never takes a history ring.
        add_test(
            NAME xrfg_layer_d3d11_bridge_fallback
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge_logging.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/d3d11-bridge-fallback"
                "-DEXPECT_LAZY=ON"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_lazy_history.cmake")
        set_tests_properties(xrfg_layer_d3d11_bridge_fallback PROPERTIES TIMEOUT 60)
        # DCS Control (0180-0182): the same run with the VRAM levers on: lazy
        # runtime swapchains Evicted when unused and made resident again, high
        # residency priority on the private rings, the VRAM registry's records.
        add_test(
            NAME xrfg_layer_d3d11_bridge_vram_levers
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge_vram_levers.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/d3d11-bridge-vram-levers"
                "-DEXPECT_LAZY=ON"
                "-DEXPECT_VRAM_LEVERS=ON"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_lazy_history.cmake")
        set_tests_properties(xrfg_layer_d3d11_bridge_vram_levers PROPERTIES TIMEOUT 60)
        # DCS Control (0213): the same with every make-resident failing: one
        # record 18, the runtime swapchain given back and made again.
        add_test(
            NAME xrfg_layer_d3d11_bridge_resident_fail
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge_vram_levers.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/d3d11-bridge-resident-fail"
                "-DEXPECT_LAZY=ON"
                "-DEXPECT_VRAM_LEVERS=ON"
                "-DRESIDENT_FAIL=50"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_lazy_history.cmake")
        set_tests_properties(xrfg_layer_d3d11_bridge_resident_fail PROPERTIES TIMEOUT 120)
        # DCS Control (0213): the vram-levers run with the named swapchain
        # left to xrDestroySession: the registry still ends with every
        # runtime swapchain given back (record 21 per record 20).
        add_test(
            NAME xrfg_layer_d3d11_bridge_registry_session
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge_vram_levers.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/d3d11-bridge-registry-session"
                "-DEXPECT_LAZY=ON"
                "-DEXPECT_VRAM_LEVERS=ON"
                "-DIMPLICIT_DESTROY=ON"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_lazy_history.cmake")
        set_tests_properties(xrfg_layer_d3d11_bridge_registry_session PROPERTIES TIMEOUT 60)
        # DCS Control (0146): a pair refused as busy after the lazy runtime
        # swapchain was given back: with [ofxr] reset_prime_private=1 the
        # frame is primed on the private swapchains and nothing is made
        # again; with 0 it passes through and the runtime swapchain is made
        # again on the frame's thread (both runs, compared).
        add_test(
            NAME xrfg_layer_busy_prime
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge_logging.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/layer-busy-prime"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_busy_prime.cmake")
        set_tests_properties(xrfg_layer_busy_prime PROPERTIES TIMEOUT 120)
        # DCS Control (0255, 0256): a prime refused because the GPU is late:
        # said in the flight log, and kept by `[ofxr] cold_busy_wait_us` when
        # the runtime swapchain was given back, or `prime_busy_wait_us`.
        add_test(
            NAME xrfg_layer_prime_busy
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge_logging.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/layer-prime-busy"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_prime_busy.cmake")
        set_tests_properties(xrfg_layer_prime_busy PROPERTIES TIMEOUT 300)

        # DCS VR Control (0008): lazy runtime swapchains are the default; the
        # bridge's own runtime swapchains (`lazy_runtime_swapchains=0`) keep
        # their tests: the plain run and the fall-back's deferred copies.
        add_test(
            NAME xrfg_layer_d3d11_bridge_eager
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge_eager.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/d3d11-bridge-eager"
                "-DMODE=d3d11-bridge"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_d3d11_bridge_eager PROPERTIES TIMEOUT 60)
        add_test(
            NAME xrfg_layer_d3d11_bridge_fallback_eager
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_d3d11_bridge_logging_eager.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/d3d11-bridge-fallback-eager"
                "-DEXPECT_LAZY=OFF"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_lazy_history.cmake")
        set_tests_properties(xrfg_layer_d3d11_bridge_fallback_eager PROPERTIES TIMEOUT 60)

        # DCS VR Control (0006): late submissions and the 3X late-frame skip
        # on a runtime that paces like a display, with the skip turned on and
        # off by the ini (off by default since 0009).
        foreach(skip_case on off)
            if(skip_case STREQUAL "on")
                set(skip_ini "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_late_skip.ini")
                set(skip_expected ON)
            else()
                set(skip_ini "${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_late_skip_off.ini")
                set(skip_expected OFF)
            endif()
            add_test(
                NAME xrfg_layer_late_skip_${skip_case}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DSKIP_INI=${skip_ini}"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/late-skip-${skip_case}"
                    "-DEXPECT_SKIP=${skip_expected}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_late_skip.cmake")
            set_tests_properties(xrfg_layer_late_skip_${skip_case} PROPERTIES TIMEOUT 120)
        endforeach()

        # DCS VR Control (0007): 3X with the deeper pipeline, an application
        # steady at a third of the display rate, and the same with its frame
        # varying by 3 ms either way: every slot fresh, no first synthetic
        # late.
        # DCS VR Control (0008): and with a quad layer in every real frame,
        # where no slot can be taken: the display time correction and the
        # release delay must treat it as 3X's own shallow pipeline.
        foreach(deep_case steady jitter quad)
            add_test(
                NAME xrfg_layer_triple_deep_${deep_case}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DTRIPLE_DEEP_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_triple_deep.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/triple-deep-${deep_case}"
                    "-DCASE=${deep_case}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_triple_deep.cmake")
            set_tests_properties(xrfg_layer_triple_deep_${deep_case} PROPERTIES TIMEOUT 120)
        endforeach()
        # DCS Control (0257): the steady case with `triple_depth_keep=1`, and
        # with every 40th hold waking a slot late (XRFG_TEST_HOLD_WAKE_LATE)
        # with the key and without it: with it the depth holds.
        foreach(keep_case plain late late_off)
            add_test(
                NAME xrfg_layer_triple_deep_keep_${keep_case}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DTRIPLE_DEEP_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_triple_deep.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/triple-deep-keep-${keep_case}"
                    "-DCASE=steady"
                    "-DKEEP_CASE=${keep_case}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_triple_deep.cmake")
            set_tests_properties(xrfg_layer_triple_deep_keep_${keep_case} PROPERTIES TIMEOUT 120)
        endforeach()
        # DCS VR Control (0009): light -> heavy -> a mission load -> light, as
        # the live flight of 2026-10-05 23:22: in 3X with the deeper pipeline
        # (every slot fresh in each phase, a third slot for the heavy one,
        # the depth re-armed by the scene change, the late-frame skip off by
        # default), and under adaptive 2X/3X (no switch on the new scene's
        # first frames).
        foreach(scene_case triple adaptive)
            add_test(
                NAME xrfg_layer_scene_change_${scene_case}
                COMMAND "${CMAKE_COMMAND}"
                    "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                    "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                    "-DSCENES_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_scenes_${scene_case}.ini"
                    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/scene-change-${scene_case}"
                    "-DCASE=${scene_case}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_scene_change.cmake")
            set_tests_properties(xrfg_layer_scene_change_${scene_case} PROPERTIES TIMEOUT 150)
        endforeach()
        # DCS Control (0029): the heavy phase of the scene change scenario
        # with no load after it: the depth it took is given back a slot at a
        # time while the light tail stays fresh. Named for the pacing tests'
        # pass (a real-timing scenario).
        add_test(
            NAME xrfg_layer_triple_deep_shrink
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DSCENES_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_scenes_triple.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/triple-deep-shrink"
                "-DCASE=shrink"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_scene_change.cmake")
        set_tests_properties(xrfg_layer_triple_deep_shrink PROPERTIES TIMEOUT 200)
        # DCS Control (0029): the runtime stalls the presenter for 2.5 s in
        # 3X with the deeper pipeline: the application's frame calls stay
        # bounded, generation fails open once (result=950) and the frames
        # pass through after it. DCS Control (0040): until the latch re-arms
        # in flight (result=951 a= 4), without a second trip.
        add_test(
            NAME xrfg_layer_presenter_stall
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_scenes_triple.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/presenter-stall"
                "-DMODE=dcs-presenter-stall"
                "-DEXPECT_FLIGHT=op=presenter_transition result=950 "
                "-DEXPECT_FLIGHT_COUNT=1"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_presenter_stall PROPERTIES TIMEOUT 120)
        # The same in the runtime's xrEndFrame, which the presenter calls with
        # the lock the application's thread hands its frame over under.
        add_test(
            NAME xrfg_layer_presenter_stall_end
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_scenes_triple.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/presenter-stall-end"
                "-DMODE=dcs-presenter-stall-end"
                "-DEXPECT_FLIGHT=op=presenter_transition result=950 "
                "-DEXPECT_FLIGHT_COUNT=1"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_presenter_stall_end PROPERTIES TIMEOUT 120)
        # And at 2X without the deeper pipeline, where the application's thread
        # meets that lock before the bounded wait for a queue slot.
        add_test(
            NAME xrfg_layer_presenter_stall_end_two
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_leader_fixed_off.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/presenter-stall-end-two"
                "-DMODE=dcs-presenter-stall-end"
                "-DEXPECT_FLIGHT=op=presenter_transition result=950 "
                "-DEXPECT_FLIGHT_COUNT=1"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_presenter_stall_end_two PROPERTIES TIMEOUT 120)

        # NVIDIA optical flow cannot initialise on the fake runtime's WARP
        # device, so an ini asking for it exercises the layer's fallback to
        # FidelityFX: the default scenario's exact expectations only hold if
        # generation still runs.
        add_test(
            NAME xrfg_layer_nvidia_fallback
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DPIPELINE_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_nvidia_fallback.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/nvidia-fallback"
                "-DMODE=default"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_call_chain_depth.cmake")
        set_tests_properties(xrfg_layer_nvidia_fallback PROPERTIES TIMEOUT 60)

        add_test(
            NAME xrfg_layer_flight_logging
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DENABLED_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_logging_enabled.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/flight-logging-contract"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_flight_logging.cmake")

        add_test(
            NAME xrfg_layer_d3d11_interop_logging
            COMMAND "${CMAKE_COMMAND}"
                "-DLAYER_DLL=$<TARGET_FILE:XR_APILAYER_XRFrameBridge_diagnostic>"
                "-DCALL_CHAIN=$<TARGET_FILE:xrfg_layer_call_chain>"
                "-DENABLED_INI=${CMAKE_CURRENT_SOURCE_DIR}/tests/ofxr_bridge_logging_enabled.ini"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/d3d11-interop-logging-contract"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/layer_d3d11_interop_logging.cmake")

        add_executable(xrfg_d3d11_bridge_tests tests/d3d11_bridge_tests.cpp)
        target_include_directories(xrfg_d3d11_bridge_tests PRIVATE include)
        target_link_libraries(xrfg_d3d11_bridge_tests PRIVATE
            xrfg_d3d12_history
            d3d11
            d3d12
            dxgi)
        target_compile_features(xrfg_d3d11_bridge_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_d3d11_bridge_tests PRIVATE
                /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_d3d11_bridge_tests PRIVATE
                NOMINMAX
                WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME xrfg_d3d11_bridge_tests COMMAND xrfg_d3d11_bridge_tests)
        # DCS Control (0236): the calling thread's cost of sources no frame names.
        add_test(NAME xrfg_d3d11_bridge_bench_skipped COMMAND xrfg_d3d11_bridge_tests)
        set_tests_properties(xrfg_d3d11_bridge_bench_skipped PROPERTIES
            ENVIRONMENT "XRFG_TEST_BRIDGE_SKIPPED_BENCH=1" LABELS bench TIMEOUT 300)

        add_executable(xrfg_d3d12_history_tests tests/d3d12_history_tests.cpp)
        target_include_directories(xrfg_d3d12_history_tests PRIVATE include)
        target_link_libraries(xrfg_d3d12_history_tests PRIVATE
            xrfg_d3d12_history
            d3d12
            dxgi)
        target_compile_features(xrfg_d3d12_history_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_d3d12_history_tests PRIVATE
                /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_d3d12_history_tests PRIVATE
                NOMINMAX
                WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME xrfg_d3d12_history_tests COMMAND xrfg_d3d12_history_tests)
        # DCS Control (0145): a pair's busy checks in submit_pair's order, the
        # bound of [ofxr] busy_wait_us and the bounded fence wait (WARP).
        add_executable(xrfg_pair_busy_tests tests/pair_busy_tests.cpp)
        target_include_directories(xrfg_pair_busy_tests PRIVATE include)
        target_link_libraries(xrfg_pair_busy_tests PRIVATE d3d12 dxgi)
        target_compile_features(xrfg_pair_busy_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_pair_busy_tests PRIVATE /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_pair_busy_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME xrfg_pair_busy_tests COMMAND xrfg_pair_busy_tests)
        # DCS Control (0099): the foveated single layer's composition on WARP
        # (both eyes against a CPU reference of the runtime's blend), and its
        # GPU time at a Pimax flight's sizes on hardware (label bench).
        add_executable(xrfg_foveated_composer_tests tests/foveated_composer_tests.cpp)
        target_include_directories(xrfg_foveated_composer_tests PRIVATE include)
        target_link_libraries(xrfg_foveated_composer_tests PRIVATE xrfg_d3d12_history d3d12 dxgi)
        target_compile_features(xrfg_foveated_composer_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_foveated_composer_tests PRIVATE /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_foveated_composer_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME xrfg_foveated_composer_tests COMMAND xrfg_foveated_composer_tests)
        add_test(NAME xrfg_d3d12_bench_foveated_compose COMMAND xrfg_foveated_composer_tests)
        set_tests_properties(xrfg_d3d12_bench_foveated_compose PROPERTIES
            ENVIRONMENT "XRFG_TEST_FOVEATED_COMPOSE_BENCH=1" LABELS bench TIMEOUT 600 SKIP_RETURN_CODE 77)
        # DCS Control (0057): 0033's xrfg_d3d12_fast_composition is gone with
        # [ofxr] fast_composition. The NVIDIA-only tests below exit with 77
        # without NVIDIA hardware, which ctest shows as skipped.
        # DCS Control (0036): DCS's motion vectors against the true middle
        # frame (thin wires over a rolling world, an occlusion, transparent
        # overlays without MVs, the sky), against the flow alone and the MVs
        # without checks, on NVIDIA hardware; skipped without one.
        add_test(NAME xrfg_d3d12_dcs_motion COMMAND xrfg_d3d12_history_tests)
        set_tests_properties(xrfg_d3d12_dcs_motion PROPERTIES
            ENVIRONMENT "XRFG_TEST_DCS_MOTION=1" TIMEOUT 600 SKIP_RETURN_CODE 77)
        # DCS Control (0128): [ofxr] dcs_motion_focus (motion contract revision 4:
        # the focus views' MVs and the depth plane) against today's composition
        # on flight, F2-orbit and small-aircraft scenes by day and in the dark;
        # the key off and an older producer byte for byte as today; on NVIDIA
        # hardware, skipped without one.
        add_test(NAME xrfg_d3d12_fg_focus_motion COMMAND xrfg_d3d12_history_tests)
        set_tests_properties(xrfg_d3d12_fg_focus_motion PROPERTIES
            ENVIRONMENT "XRFG_TEST_FG_FOCUS_MOTION=1" TIMEOUT 900 SKIP_RETURN_CODE 77)
        # DCS Control (0130): [ofxr] dcs_motion_cover (distant aircraft's
        # vector spread over its edge, the sky gather checked against it)
        # against the true middle frame and the composition without the key;
        # NVIDIA hardware, skipped without one.
        add_test(NAME xrfg_d3d12_fg_cover COMMAND xrfg_d3d12_history_tests)
        set_tests_properties(xrfg_d3d12_fg_cover PROPERTIES
            ENVIRONMENT "XRFG_TEST_FG_COVER=1" TIMEOUT 900 SKIP_RETURN_CODE 77)
        # "Fast head-turn compensation" (docs/EDGE_LEAD.md): generated pictures between views that lead the head (WARP, known motion).
        add_test(NAME xrfg_d3d12_edge_lead_frames COMMAND xrfg_d3d12_history_tests)
        set_tests_properties(xrfg_d3d12_edge_lead_frames PROPERTIES
            ENVIRONMENT "XRFG_TEST_EDGE_LEAD_FRAMES=1" TIMEOUT 600)
        # DCS Control (0038): [ofxr] parallel_eye_synthesis (a synthesis queue
        # per eye swapchain) against the shared queue, every byte of every
        # output, then back to back; on NVIDIA hardware, skipped without one.
        add_test(NAME xrfg_d3d12_parallel_eye_synthesis COMMAND xrfg_d3d12_history_tests)
        set_tests_properties(xrfg_d3d12_parallel_eye_synthesis PROPERTIES
            ENVIRONMENT "XRFG_TEST_PARALLEL_EYES=1" TIMEOUT 600 SKIP_RETURN_CODE 77)
        # DCS Control (0125): a quality key turned on right after the start
        # never waits for the _extras compositions on the submitting thread
        # (made in the background at creation with DCS's MVs); timed, so run
        # alone. NVIDIA hardware, skipped without one.
        add_test(NAME xrfg_d3d12_fg_extras_async COMMAND xrfg_d3d12_history_tests)
        set_tests_properties(xrfg_d3d12_fg_extras_async PROPERTIES
            ENVIRONMENT "XRFG_TEST_FG_EXTRAS_ASYNC=1" LABELS alone TIMEOUT 300 SKIP_RETURN_CODE 77)
        # HUD fix: [ofxr] hud_fix against the true middle frame, and off the
        # same bytes as never on. NVIDIA hardware, skipped without one.
        add_test(NAME xrfg_d3d12_hud_fix COMMAND xrfg_d3d12_history_tests)
        set_tests_properties(xrfg_d3d12_hud_fix PROPERTIES
            ENVIRONMENT "XRFG_TEST_HUD_FIX=1" TIMEOUT 280 SKIP_RETURN_CODE 77)
        # DCS Control (0057): the benches (GPU times printed, nothing
        # required), labelled bench: `ctest -L bench` runs them, a build
        # leaves them out (-LE bench). Skipped without NVIDIA hardware.
        # DCS Control (0059): and WARM_ONE, adaptive cadence's 1X.
        foreach(XRFG_BENCH PARALLEL_EYES DCS_MOTION COCKPIT_DEPTH OCCLUSION TRIPLE CURSOR WARM_ONE FOVEATED STEREO_LAYERS)
            string(TOLOWER "${XRFG_BENCH}" XRFG_BENCH_NAME)
            add_test(NAME xrfg_d3d12_bench_${XRFG_BENCH_NAME} COMMAND xrfg_d3d12_history_tests)
            set_tests_properties(xrfg_d3d12_bench_${XRFG_BENCH_NAME} PROPERTIES
                ENVIRONMENT "XRFG_TEST_${XRFG_BENCH}_BENCH=1" LABELS bench TIMEOUT 1800 SKIP_RETURN_CODE 77)
        endforeach()
        # Foveated layers: the quality of generated frames per view against
        # composed, each against the true frame between (CPU-rendered world;
        # tests/foveated_quality.inc). Numbers printed, nothing required.
        add_test(NAME xrfg_d3d12_bench_foveated_quality COMMAND xrfg_d3d12_history_tests)
        set_tests_properties(xrfg_d3d12_bench_foveated_quality PROPERTIES
            ENVIRONMENT "XRFG_TEST_FOVEATED_QUALITY=1" LABELS bench TIMEOUT 3600 SKIP_RETURN_CODE 77)

        # DCS Control (0031): the cockpit mask consumer against a fake producer
        # (shared atlases and fences with NT handles, as DCS Control's engine
        # module makes them), and `[ofxr] cockpit_mask`. The masked composition
        # is tested with the synthesis (xrfg_d3d12_history_tests).
        add_executable(xrfg_cockpit_mask_tests tests/cockpit_mask_tests.cpp)
        # DCS Control (0230): the re-add's GPU time with the helmet rotation
        # (tests/hud_symbology_tests.inc, run_hud_helmet_bench), hardware only.
        add_test(NAME xrfg_d3d12_bench_hud_helmet COMMAND xrfg_cockpit_mask_tests)
        set_tests_properties(xrfg_d3d12_bench_hud_helmet PROPERTIES
            ENVIRONMENT "XRFG_TEST_HUD_HELMET_BENCH=1" LABELS bench TIMEOUT 600 SKIP_RETURN_CODE 77)
        # DCS Control (0282): the head-mesh pass in tiles against the whole view (tests/head_mesh_tiles.inc).
        add_test(NAME xrfg_d3d12_bench_head_mesh COMMAND xrfg_cockpit_mask_tests)
        set_tests_properties(xrfg_d3d12_bench_head_mesh PROPERTIES
            ENVIRONMENT "XRFG_TEST_HEAD_MESH_BENCH=1" LABELS bench TIMEOUT 600 SKIP_RETURN_CODE 77)
        # DCS Control (0049): with the HUD symbology's tests
        # (tests/hud_symbology_tests.inc), which also run the synthesizer's
        # cockpit mask resample (a generated shader header).
        target_include_directories(xrfg_cockpit_mask_tests PRIVATE include "${XRFG_GENERATED_SHADER_DIR}")
        target_link_libraries(xrfg_cockpit_mask_tests PRIVATE
            xrfg_d3d12_history
            xrfg_implicit_layer
            d3d12
            dxgi)
        target_compile_features(xrfg_cockpit_mask_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_cockpit_mask_tests PRIVATE
                /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_cockpit_mask_tests PRIVATE
                NOMINMAX
                WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME xrfg_cockpit_mask_tests COMMAND xrfg_cockpit_mask_tests)

        # DCS Control (0156): the copy GPU timers and their ledger (WARP).
        add_executable(xrfg_copy_gpu_timer_tests tests/copy_gpu_timer_tests.cpp)
        target_include_directories(xrfg_copy_gpu_timer_tests PRIVATE include)
        target_link_libraries(xrfg_copy_gpu_timer_tests PRIVATE d3d12 dxgi)
        target_compile_features(xrfg_copy_gpu_timer_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_copy_gpu_timer_tests PRIVATE
                /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_copy_gpu_timer_tests PRIVATE
                NOMINMAX
                WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME xrfg_copy_gpu_timer_tests COMMAND xrfg_copy_gpu_timer_tests)

        # DCS Control (0044): the producer's generations reinstalled over and
        # over (a D3D11 producer, the D3D12 reader, a hardware adapter), the
        # process's dedicated video memory per generation. Run by hand, not by
        # ctest: xrfg_cockpit_mask_import_bench consumer|idle|raw12|none.
        add_executable(xrfg_cockpit_mask_import_bench tests/cockpit_mask_import_bench.cpp)
        target_include_directories(xrfg_cockpit_mask_import_bench PRIVATE include)
        target_link_libraries(xrfg_cockpit_mask_import_bench PRIVATE
            xrfg_d3d12_history
            d3d11
            d3d12
            dxgi
            pdh)
        target_compile_features(xrfg_cockpit_mask_import_bench PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_cockpit_mask_import_bench PRIVATE
                /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_cockpit_mask_import_bench PRIVATE
                NOMINMAX
                WIN32_LEAN_AND_MEAN)
        endif()

        add_executable(xrfg_vertical_fov_tests tests/vertical_fov_tests.cpp)
        target_include_directories(xrfg_vertical_fov_tests PRIVATE include)
        target_link_libraries(xrfg_vertical_fov_tests PRIVATE xrfg_d3d12_history d3d12 dxgi)
        target_compile_features(xrfg_vertical_fov_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_vertical_fov_tests PRIVATE /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_vertical_fov_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME xrfg_vertical_fov_tests COMMAND xrfg_vertical_fov_tests)
        # Foveated layers: the focus layers cases (a FOV that moved between A
        # and B, the alpha edge) on the NVIDIA path. Skipped without NVIDIA hardware.
        add_test(NAME xrfg_foveated_focus_tests COMMAND xrfg_vertical_fov_tests medium foveated)
        set_tests_properties(xrfg_foveated_focus_tests PROPERTIES
            LABELS foveated TIMEOUT 600 SKIP_RETURN_CODE 77)
        # Foveated layers, round 4: the same cases, which now end with the
        # smooth cursor on two layers (test_two_layer_cursor), on the fast
        # preset too. The HUD symbology's two-layer tests and the link's are
        # part of xrfg_cockpit_mask_tests (WARP, no hardware adapter).
        add_test(NAME xrfg_foveated_focus_tests_fast COMMAND xrfg_vertical_fov_tests fast foveated)
        set_tests_properties(xrfg_foveated_focus_tests_fast PROPERTIES
            LABELS foveated TIMEOUT 600 SKIP_RETURN_CODE 77)
        # DCS Control (0260): the flow engines' input ([ofxr] flow_input_fill,
        # 0261: flow_input_srgb with a night pair on the FidelityFX flow),
        # the pack shaders by themselves on WARP; with a list file it composes
        # pairs of captured images (DCS Control's tools/bench/fg_flow_input.py).
        add_executable(xrfg_flow_input_tests tests/flow_input_tests.cpp)
        set_source_files_properties(tests/flow_input_tests.cpp PROPERTIES
            OBJECT_DEPENDS "${XRFG_NVIDIA_PACK_INPUT_HEADER}")
        target_include_directories(xrfg_flow_input_tests PRIVATE include "${XRFG_GENERATED_SHADER_DIR}")
        target_link_libraries(xrfg_flow_input_tests PRIVATE xrfg_d3d12_history d3d12 dxgi)
        target_compile_features(xrfg_flow_input_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_flow_input_tests PRIVATE /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_flow_input_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        # A stand-in for NVIDIA's driver with the input limits the test sets
        # (tests/flow_size_limit.inc), away from the other programs.
        add_library(xrfg_fake_nvofapi SHARED tests/fake_nvofapi.cpp)
        set_target_properties(xrfg_fake_nvofapi PROPERTIES OUTPUT_NAME nvofapi64
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fake_nvofapi")
        target_include_directories(xrfg_fake_nvofapi PRIVATE "${XRFG_NVIDIA_OPTICAL_FLOW_INCLUDE_DIR}")
        target_link_libraries(xrfg_fake_nvofapi PRIVATE d3d12)
        target_compile_features(xrfg_fake_nvofapi PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_fake_nvofapi PRIVATE /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_fake_nvofapi PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        add_dependencies(xrfg_flow_input_tests xrfg_fake_nvofapi)
        add_test(NAME xrfg_flow_size_limit_tests COMMAND xrfg_flow_input_tests
            "-DFAKE_NVOFAPI=$<TARGET_FILE:xrfg_fake_nvofapi>")
        add_test(NAME xrfg_flow_input_tests COMMAND xrfg_flow_input_tests)
        set_tests_properties(xrfg_flow_input_tests PROPERTIES TIMEOUT 300)
        add_executable(xrfg_synthetic_marker_tests tests/synthetic_marker_tests.cpp)
        target_include_directories(xrfg_synthetic_marker_tests PRIVATE include)
        target_link_libraries(xrfg_synthetic_marker_tests PRIVATE xrfg_d3d12_history d3d12 dxgi)
        target_compile_features(xrfg_synthetic_marker_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_synthetic_marker_tests PRIVATE /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_synthetic_marker_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        add_test(NAME xrfg_synthetic_marker_tests COMMAND xrfg_synthetic_marker_tests)

        add_executable(xrfg_nvidia_optical_flow_probe
            tests/nvidia_optical_flow_probe.cpp)
        target_include_directories(xrfg_nvidia_optical_flow_probe PRIVATE
            "${XRFG_NVIDIA_OPTICAL_FLOW_INCLUDE_DIR}")
        target_link_libraries(xrfg_nvidia_optical_flow_probe PRIVATE d3d12 dxgi)
        target_compile_features(xrfg_nvidia_optical_flow_probe PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(xrfg_nvidia_optical_flow_probe PRIVATE
                /W4 /permissive- /EHsc)
            target_compile_definitions(xrfg_nvidia_optical_flow_probe PRIVATE
                NOMINMAX
                WIN32_LEAN_AND_MEAN)
        endif()
    endif()
endif()

# SteamVR compositor delivery probe. Deliberately outside the layer block: it
# needs no D3D12, no FidelityFX and no layer, only openvr.h, so it stays
# buildable on a checkout that cannot build the layer at all.
#
# external/openvr is not committed, for the same reason the FidelityFX SDK is
# not - see docs/BUILDING.md. Nothing from OpenVR is redistributed: the probe
# loads SteamVR's own openvr_api.dll at runtime.
#
# Not registered as a test. It needs a live SteamVR session with an application
# running, so it is run by hand, like xrfg_nvidia_optical_flow_probe.
if(WIN32 AND EXISTS "${XRFG_OPENVR_INCLUDE_DIR}/openvr.h")
    add_executable(xrfg_steamvr_delivery_probe tests/steamvr_delivery_probe.cpp)
    target_include_directories(xrfg_steamvr_delivery_probe PRIVATE
        "${XRFG_OPENVR_INCLUDE_DIR}")
    target_compile_features(xrfg_steamvr_delivery_probe PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(xrfg_steamvr_delivery_probe PRIVATE
            /W4 /permissive- /EHsc)
        target_compile_definitions(xrfg_steamvr_delivery_probe PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN)
    endif()
endif()

# DCS Control (0091): two ctest labels, so that the build script names no test. A test without either runs in the first
# phase, beside several others: it needs a folder and names of its own, and no verdict on how long something took.
#   alone  - the test runs in the second phase, one at a time with no neighbour: every test that measures pacing, and
#            the correctness tests that were given a quiet machine on purpose (async_arm_*, release_offset_*, a wait
#            that must end within its bound).
#   pacing - also in the second phase, and its verdict is a pacing measure (deadlines, missed slots, the time of a 408)
#            that CPU contention can fail: the build script may run it again, up to 3 times in all.
# A test with `alone` and without `pacing` is never run again: a failure there is a fault in the layer. The two_layers_*
# tests check which image, role and alpha a layer names and warm_private_images a start-up record: they stay out of
# `pacing` whatever they are named; the two_layers_* ones here have a cadence verdict besides, or a timed arming, and
# the others run in the first phase. A new test that needs either label is added here; a name that is no test stops
# the configuration.
set(XRFG_DCS_PACING_TESTS
        xrfg_layer_pipelined_deep_hold
        xrfg_layer_pipelined_deep_hold_off
        xrfg_layer_pipelined_deep_hold_panel_quad
        xrfg_layer_adaptive_cadence
        xrfg_layer_adaptive_cadence_exit
        xrfg_layer_adaptive_cadence_jitter
        xrfg_layer_adaptive_cadence_stall
        xrfg_layer_adaptive_cadence_stall_left
        # 0160: free cadence's key absent on dcs-cadence's load, and on.
        xrfg_layer_adaptive_free_cadence_off
        xrfg_layer_adaptive_free_cadence_on
        xrfg_layer_adaptive_free_cadence_on_deep_hold
        # 0210: free cadence's slots, its pairs placed.
        xrfg_layer_adaptive_free_cadence_slots
        # 0219: with DCS's one-ahead wait.
        xrfg_layer_adaptive_free_cadence_ahead
        # 0219: and at 1.6 periods, where 2 fits.
        xrfg_layer_adaptive_free_cadence_light
        # 0220: free cadence and its slots switched while the session runs.
        xrfg_layer_adaptive_free_cadence_live
        xrfg_layer_adaptive_cadence_stall_two
        xrfg_layer_adaptive_cadence_steady_two
        xrfg_layer_adaptive_cadence_slots_two
        xrfg_layer_adaptive_cadence_slots_one
        xrfg_layer_adaptive_cadence_kept_two
        xrfg_layer_fixed_two_stall
        xrfg_layer_fixed_two_steady
        xrfg_layer_fixed_two_stall_off
        xrfg_layer_adaptive_cadence_idle
        xrfg_layer_adaptive_cadence_reidle
        xrfg_layer_adaptive_cadence_pause
        xrfg_layer_adaptive_cadence_close
        xrfg_layer_adaptive_cadence_shallow
        xrfg_layer_adaptive_cadence_held
        xrfg_layer_adaptive_cadence_limit
        xrfg_layer_adaptive_cadence_hitch
        xrfg_layer_adaptive_cadence_shallow_off
        xrfg_layer_adaptive_cadence_held_off
        xrfg_layer_adaptive_cadence_limit_off
        xrfg_layer_adaptive_cadence_hitch_off
        # 0131: 0078's detector at a fixed 2X with adaptive control off; judged by missed slots and rate.
        xrfg_layer_adaptive_off_leader_fixed_held
        xrfg_layer_adaptive_off_leader_fixed_free
        # 0133: the same runtime without leader_lead_fixed=1 (the default): nothing arms.
        xrfg_layer_adaptive_off_leader_fixed_off
        xrfg_layer_scene_change_triple
        xrfg_layer_scene_change_adaptive
        # 0096: one presenter stall expected, judged by count; a busy PC adds a second real one (seen in the
        # first phase, two at a time beside other builds: a=1 then a=4 11 s later; alone it passes).
        xrfg_layer_presenter_stall
        xrfg_layer_presenter_stall_end
        xrfg_layer_presenter_stall_end_two
        # An adaptive cadence with a panel (0291): under load it held 3X for 31 of 81 judged frames; alone it passes.
        xrfg_layer_adaptive_cadence_panel_hold
        # And its five others: the level each settles at is judged, too.
        xrfg_layer_adaptive_cadence_panel
        xrfg_layer_adaptive_cadence_panel_off
        xrfg_layer_adaptive_cadence_panel_limit
        xrfg_layer_adaptive_cadence_panel_limit_off
        xrfg_layer_adaptive_cadence_panel_single)
set(XRFG_DCS_ALONE_ONLY_TESTS
        xrfg_layer_dcs_pipelined_wait
        xrfg_layer_adaptive_frame_gen
        xrfg_layer_release_offset_deep_hold_return
        xrfg_layer_release_offset_deep_hold_return_off
        xrfg_layer_release_offset_deep_hold_light
        xrfg_layer_release_offset_deep_hold_lasting
        xrfg_layer_release_offset_deep_hold_shallow
        xrfg_layer_release_offset_deep_hold_unfit
        xrfg_layer_release_offset_deep_hold_unfit_off
        xrfg_layer_release_offset_deep_hold_unfit_back
        xrfg_layer_release_offset_adaptive_quiet_hold
        xrfg_layer_release_offset_adaptive_quiet_triple
        xrfg_layer_release_offset_adaptive_quiet_cadence
        xrfg_layer_release_offset_adaptive_quiet_held
        xrfg_layer_async_arm
        xrfg_layer_async_arm_off
        xrfg_layer_async_arm_warm_private_images
        xrfg_layer_async_arm_warm_private_images_off
        xrfg_layer_arm_refused_stalled
        # The scenario must show a held slot's repeat (in refused_frames as its last refusal), which a full processor may
        # leave out.
        xrfg_layer_pipelined_deep_hold_refused_frames
        xrfg_layer_two_layers_deep_hold_2x
        xrfg_layer_two_layers_deep_hold_composed_2x
        xrfg_layer_two_layers_deep_hold_composed_refused
        xrfg_layer_two_layers_deep_hold_3x
        xrfg_layer_two_layers_deep_hold_3x_twin
        xrfg_layer_two_layers_deep_hold_auto
        xrfg_layer_two_layers_deep_hold_arming_single
        xrfg_layer_two_layers_deep_hold_composed_3x
        xrfg_layer_two_layers_deep_hold_composed_auto
        xrfg_layer_two_layers_deep_hold_release_offset
        # A GPU 0.5 to 2 ms late must be waited for within 2 or 10 ms, or given up at that bound: beside other tests the
        # wait itself comes back later than that.
        xrfg_layer_private_ring_textures_off_late_kept
        xrfg_layer_private_ring_textures_late_kept
        xrfg_layer_private_ring_textures_source_kept
        xrfg_layer_private_ring_textures_source_prime
        xrfg_layer_private_ring_textures_source_bound
        xrfg_layer_private_ring_textures_source_pair_kept
        xrfg_layer_prime_busy
        xrfg_layer_edge_lead_1x
        xrfg_layer_edge_lead_2x
        xrfg_layer_edge_lead_3x
        xrfg_layer_adaptive_lazy_slot
        xrfg_layer_adaptive_frame_gen_cadence_off
        xrfg_layer_adaptive_throughput_down
        xrfg_layer_adaptive_throughput_gpu
        xrfg_layer_adaptive_2x_default
        xrfg_layer_adaptive_2x_steamvr-presenter
        xrfg_layer_steamvr_presenter_transition
        xrfg_layer_shallow_steamvr-presenter
        xrfg_layer_compositor_pacing_steamvr-presenter
        xrfg_layer_triple_steamvr-presenter
        xrfg_layer_triple_frame_gen_presenter
        xrfg_layer_triple_helmet_real
        xrfg_layer_adaptive_2x_flight-simulator
        xrfg_layer_adaptive_2x_dcs
        xrfg_layer_triple_deep_steady
        xrfg_layer_triple_deep_jitter
        xrfg_layer_triple_deep_quad
        xrfg_layer_triple_deep_keep_plain
        xrfg_layer_triple_deep_keep_late
        xrfg_layer_triple_deep_keep_late_off
        xrfg_layer_triple_deep_shrink
        xrfg_layer_late_skip_on
        xrfg_layer_late_skip_off
        xrfg_layer_display_time_deep
        xrfg_layer_display_time_shallow
        xrfg_layer_display_time_triple
        xrfg_layer_frame_records
        xrfg_layer_copy_timers
        xrfg_bridge_flight_logger_tests
        xrfg_stall_note_tests
        xrfg_layer_stall_note
        xrfg_pair_busy_tests
        xrfg_gpu_stats_sampler_tests
        xrfg_cockpit_mask_tests)
if(TEST xrfg_layer_adaptive_cadence)
    foreach(XRFG_DCS_TEST IN LISTS XRFG_DCS_PACING_TESTS XRFG_DCS_ALONE_ONLY_TESTS)
        if(NOT TEST ${XRFG_DCS_TEST})
            message(FATAL_ERROR "DCS Control: labelled test ${XRFG_DCS_TEST} is not registered")
        endif()
    endforeach()
    set_property(TEST ${XRFG_DCS_PACING_TESTS} APPEND PROPERTY LABELS pacing alone)
    set_property(TEST ${XRFG_DCS_ALONE_ONLY_TESTS} APPEND PROPERTY LABELS alone)
    # The time limits of the others are only there for a hang: side by side on a full processor a scenario of 12 s took over
    # two minutes, so they get four times the limit it has alone (ctest's 300 s where it has none), at most half an hour.
    get_property(XRFG_DCS_SHARED_TESTS DIRECTORY PROPERTY TESTS)
    list(REMOVE_ITEM XRFG_DCS_SHARED_TESTS ${XRFG_DCS_PACING_TESTS} ${XRFG_DCS_ALONE_ONLY_TESTS})
    foreach(XRFG_DCS_TEST IN LISTS XRFG_DCS_SHARED_TESTS)
        get_test_property(${XRFG_DCS_TEST} TIMEOUT XRFG_DCS_LIMIT)
        if(NOT XRFG_DCS_LIMIT)
            set(XRFG_DCS_LIMIT 300)
        endif()
        if(XRFG_DCS_LIMIT LESS 1800) # the longest benches have more
            math(EXPR XRFG_DCS_LIMIT "${XRFG_DCS_LIMIT} * 4")
            if(XRFG_DCS_LIMIT GREATER 1800)
                set(XRFG_DCS_LIMIT 1800)
            endif()
            set_tests_properties(${XRFG_DCS_TEST} PROPERTIES TIMEOUT ${XRFG_DCS_LIMIT})
        endif()
    endforeach()
    # The long tests of the first phase start first (COST), so that none of them is what the phase waits for at its end:
    # the two longest on WARP, and those on the real graphics card in two lanes, so that no more than two of them use it at
    # once however many tests run.
    foreach(XRFG_DCS_TEST IN ITEMS xrfg_d3d12_edge_lead_frames xrfg_d3d12_history_tests)
        if(TEST ${XRFG_DCS_TEST})
            set_tests_properties(${XRFG_DCS_TEST} PROPERTIES COST 1100)
        endif()
    endforeach()
    set(XRFG_DCS_GPU_LANE_1 xrfg_foveated_focus_tests xrfg_d3d12_dcs_motion)
    set(XRFG_DCS_GPU_LANE_2 xrfg_foveated_focus_tests_fast xrfg_d3d12_fg_cover
        xrfg_d3d12_fg_focus_motion xrfg_d3d12_parallel_eye_synthesis)
    foreach(XRFG_DCS_LANE RANGE 1 2)
        set(XRFG_DCS_COST 1000)
        foreach(XRFG_DCS_TEST IN LISTS XRFG_DCS_GPU_LANE_${XRFG_DCS_LANE})
            if(TEST ${XRFG_DCS_TEST})
                set_tests_properties(${XRFG_DCS_TEST} PROPERTIES
                    RESOURCE_LOCK xrfg_gpu_lane_${XRFG_DCS_LANE} COST ${XRFG_DCS_COST})
            endif()
            math(EXPR XRFG_DCS_COST "${XRFG_DCS_COST} - 100")
        endforeach()
    endforeach()
endif()
