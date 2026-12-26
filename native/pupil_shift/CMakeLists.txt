cmake_minimum_required(VERSION 3.20)
project(DcsVrPupilShift LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
add_compile_options(/W4 /WX /permissive- /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /Brepro)
add_link_options(/Brepro)
# The OpenXR headers come with the Cheeky checkout; -DOPENXR_INCLUDE=... points elsewhere (a separate worktree).
if(NOT OPENXR_INCLUDE)
    set(OPENXR_INCLUDE ${CMAKE_CURRENT_SOURCE_DIR}/../../external/cheeky/third_party/openxr/include)
endif()
# The binaural audio interface headers (head_pose_shm.h, head_pose_reader.h): the layer publishes the head pose.
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../binaural/include)
# OpenXR API layer, loaded by the OpenXR loader from the profile's explicit layer manifest.
add_library(pupil_shift SHARED pupil_shift_layer.cpp)
set_target_properties(pupil_shift PROPERTIES OUTPUT_NAME XR_APILAYER_DCSVR_pupil_shift)
target_include_directories(pupil_shift PRIVATE ${OPENXR_INCLUDE})
add_executable(pupil_shift_tests pupil_shift_tests.cpp)
# End-to-end harness: loads the built layer DLL through the loader negotiation with a fake runtime below it and drives
# it with synthetic gaze traces (pupil_shift_harness.cpp). Writes CSV and SVG traces to harness_out/.
add_executable(pupil_shift_harness pupil_shift_harness.cpp)
target_include_directories(pupil_shift_harness PRIVATE ${OPENXR_INCLUDE})
# A stand-in for the bundled Quad Views' gaze export (DcsVr_QuadViewsGaze), named like its DLL, in its own folder.
add_library(fake_quadviews SHARED fake_quadviews.cpp)
set_target_properties(fake_quadviews PROPERTIES OUTPUT_NAME XR_APILAYER_MBUCCHIA_quad_views_foveated
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/fake_quadviews)
# A stand-in for Pimax's PVR client (LibPVRClient64.dll, getPvrInterface), in its own folder.
add_library(fake_pvr SHARED fake_pvr.cpp)
set_target_properties(fake_pvr PROPERTIES OUTPUT_NAME LibPVRClient64
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/fake_pvr)
add_dependencies(pupil_shift_harness pupil_shift fake_quadviews fake_pvr)
# The read-only DRS preset filter the layer installs for [DlssPreset] IgnoreDriverPreset (dcsvr_drs_preset_filter.h),
# tested against this PC's real NvAPI DRS (read-only). The probe DLL is named like DLSS ("nvngx_dlss*") and sits next
# to the test, which loads it by name. Without an NVIDIA driver the test exits 2: ctest reports it as skipped.
add_executable(drs_filter_test drs_filter_test.cpp)
add_library(drs_filter_probe SHARED drs_filter_probe.cpp)
set_target_properties(drs_filter_probe PROPERTIES OUTPUT_NAME nvngx_dlss_r122b_probe)
add_dependencies(drs_filter_test drs_filter_probe)
enable_testing()
add_test(NAME pupil_shift COMMAND pupil_shift_tests)
# The head pose feed for binaural audio: the layer's writer and the audio module's reader (head_pose_tests.cpp).
add_executable(head_pose_tests head_pose_tests.cpp)
add_test(NAME head_pose COMMAND head_pose_tests)
# The high-rate gaze sampler's ring (gaze_ring.hpp): a writer at varying rates, a reader stalled more than a ring.
add_executable(gaze_ring_tests gaze_ring_tests.cpp)
add_test(NAME gaze_ring COMMAND gaze_ring_tests)
# The harness runs split (--part, pupil_shift_harness.cpp): pupil_shift_harness_p<k> the scripted scenarios, side by side
# (ctest --parallel); pupil_shift_harness those the wall clock judges (label alone below). Together they are the run
# without --part. Each scenario has its own folder, and its shared-memory names carry the process id.
set(PUPIL_HARNESS_PARTS 8)
set(PUPIL_HARNESS_ARGS $<TARGET_FILE:pupil_shift> ${CMAKE_CURRENT_BINARY_DIR}/harness_out $<TARGET_FILE:fake_quadviews> $<TARGET_FILE:fake_pvr>)
add_test(NAME pupil_shift_harness COMMAND pupil_shift_harness --part clock ${PUPIL_HARNESS_ARGS})
foreach(k RANGE 1 ${PUPIL_HARNESS_PARTS})
    add_test(NAME pupil_shift_harness_p${k} COMMAND pupil_shift_harness --part ${k}/${PUPIL_HARNESS_PARTS} ${PUPIL_HARNESS_ARGS})
endforeach()
# Wall-clock verdicts, so they run with the machine to themselves (label alone: msvc.cmd's ctest gate takes the
# exclusive quiet lock; scripts/build-pupil-shift.ps1 leaves them out while the pilot uses the PC):
# pupil_shift: worker start/stop/wake within 50-300 ms; head_pose: publish/write throughput per second;
# pupil_shift_harness (--part clock): head_pose_cost added p99 < 20 us, head_pose_yaw_realtime at 90 Hz, io_restart
# < 1000 ms, flight_dual_camera (acknowledgements fresh for 300 ms).
set_tests_properties(pupil_shift head_pose pupil_shift_harness PROPERTIES LABELS alone)
add_test(NAME drs_filter COMMAND drs_filter_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(drs_filter PROPERTIES SKIP_RETURN_CODE 2)
# GitHub #43: motion compensation above pupil shift above the real Quad Views above a fake runtime, with 3D audio's head
# pose path on (layer_chain_test.cpp). QUADVIEWS_DLL is the one scripts/build-quadviews.ps1 builds; without it: a skip.
if(NOT QUADVIEWS_DLL)
    set(QUADVIEWS_DLL ${CMAKE_CURRENT_SOURCE_DIR}/../../external/quadviews/bin/x64/Release/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll)
endif()
add_executable(layer_chain_test layer_chain_test.cpp)
target_include_directories(layer_chain_test PRIVATE ${OPENXR_INCLUDE})
add_dependencies(layer_chain_test pupil_shift)
add_test(NAME layer_chain COMMAND layer_chain_test $<TARGET_FILE:pupil_shift> ${QUADVIEWS_DLL} ${CMAKE_CURRENT_BINARY_DIR}/test-run/layer_chain)
set_tests_properties(layer_chain PROPERTIES SKIP_RETURN_CODE 2)
# The same chain with an older pair of DLLs (before PR #46) must still fault at address 0 (--expect-null-call): shows
# the test reproduces the crash. Only when both are given (-DLAYER_CHAIN_OLD_PUPIL_DLL=... -DLAYER_CHAIN_OLD_QUADVIEWS_DLL=...).
if(LAYER_CHAIN_OLD_PUPIL_DLL AND LAYER_CHAIN_OLD_QUADVIEWS_DLL)
    add_test(NAME layer_chain_old_dlls COMMAND layer_chain_test ${LAYER_CHAIN_OLD_PUPIL_DLL} ${LAYER_CHAIN_OLD_QUADVIEWS_DLL}
        ${CMAKE_CURRENT_BINARY_DIR}/test-run/layer_chain_old --expect-null-call)
    set_tests_properties(layer_chain_old_dlls PROPERTIES SKIP_RETURN_CODE 2)
endif()
# "Fast head-turn compensation": the built layer under a runtime whose views are turned ahead, against the same flight without
# (edge_views_test.cpp).
add_executable(edge_views_test edge_views_test.cpp)
target_include_directories(edge_views_test PRIVATE ${OPENXR_INCLUDE} ${CMAKE_CURRENT_SOURCE_DIR})
add_dependencies(edge_views_test pupil_shift fake_quadviews fake_pvr)
add_test(NAME edge_views COMMAND edge_views_test $<TARGET_FILE:pupil_shift> ${CMAKE_CURRENT_BINARY_DIR}/test-run/edge_views
    $<TARGET_FILE:fake_quadviews> $<TARGET_FILE:fake_pvr>)
# And with the built Quad Views and OFXR below it, all three as DCS loads them (tests/edge-lead/chain_test.cpp). OFXR_DLL is
# the one scripts/build-ofxr-djules75.ps1 builds; without one of the two, or with one from before the option: a skip.
if(NOT OFXR_DLL)
    set(OFXR_DLL ${CMAKE_CURRENT_SOURCE_DIR}/../../artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll)
endif()
add_executable(edge_chain_test ../../tests/edge-lead/chain_test.cpp)
target_include_directories(edge_chain_test PRIVATE ${OPENXR_INCLUDE})
target_link_libraries(edge_chain_test PRIVATE d3d11)
add_dependencies(edge_chain_test pupil_shift)
add_test(NAME edge_chain COMMAND edge_chain_test $<TARGET_FILE:pupil_shift> ${QUADVIEWS_DLL} ${OFXR_DLL} ${CMAKE_CURRENT_BINARY_DIR}/test-run/edge_chain)
set_tests_properties(edge_chain PROPERTIES SKIP_RETURN_CODE 2 TIMEOUT 600)
