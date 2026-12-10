cmake_minimum_required(VERSION 3.20)
project(DcsVrBinaural LANGUAGES CXX)

# Binaural (HRTF) audio for DCS: the interface headers (include/), BinauralCore and its offline harness (the core in
# docs/BINAURAL_AUDIO.md). The audio module in native/dcsqvcull and the pose publisher in native/pupil_shift include
# include/ from here (no copies).
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
add_compile_options(/W4 /WX /permissive- /EHsc /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /Brepro)
add_link_options(/Brepro)

add_library(binaural_headers INTERFACE)
target_include_directories(binaural_headers INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

# BinauralCore: the renderer (include/binaural_core.h). Static, no DCS dependency. Consumers link `binaural_core` and
# get include/ (the interface) on their include path; src/ is private (the harness adds it for its probes).
# kernels_avx2.cpp is the only file built with /arch:AVX2; it runs only when the CPU reports AVX2 and FMA.
add_library(binaural_core STATIC
    src/hrtf_set.cpp
    src/renderer.cpp
    src/room.cpp
    src/kernels_sse.cpp
    src/kernels_avx2.cpp)
target_link_libraries(binaural_core PUBLIC binaural_headers)
target_compile_options(binaural_core PRIVATE /O2 /fp:precise)
set_source_files_properties(src/kernels_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")

enable_testing()

# The contract: every interface header compiles together (with windows.h), layouts hold, pure helpers behave.
add_executable(binaural_contract_test test/contract_test.cpp)
target_link_libraries(binaural_contract_test PRIVATE binaural_headers)
add_test(NAME binaural_contract COMMAND binaural_contract_test)
set_tests_properties(binaural_contract PROPERTIES PASS_REGULAR_EXPRESSION " 0 failure\\(s\\)")

# The BinauralCore harness: tests A1-A13 of docs/BINAURAL_AUDIO.md 8.2 on a synthetic spherical-head set (no download
# needed), the format round trip, and the C#-converter fixture. Listening dumps (WAV/CSV) go to
# BINAURAL_DUMP_DIR when that environment variable is set.
add_executable(binaural_core_test test/core_test.cpp)
target_link_libraries(binaural_core_test PRIVATE binaural_core)
target_include_directories(binaural_core_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/test)
target_compile_options(binaural_core_test PRIVATE /O2)
target_compile_definitions(binaural_core_test PRIVATE
    BINAURAL_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test/data"
    BINAURAL_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
add_test(NAME binaural_core COMMAND binaural_core_test)
set_tests_properties(binaural_core PROPERTIES PASS_REGULAR_EXPRESSION " 0 failure\\(s\\)")

# The AVX2 object defines no function outside binaural::kernels (no AVX2 COMDAT can replace an SSE2 copy at link).
add_test(NAME binaural_avx2_object
    COMMAND pwsh -NoProfile -File ${CMAKE_CURRENT_SOURCE_DIR}/test/check_avx2_object.ps1 "$<TARGET_OBJECTS:binaural_core>")
set_tests_properties(binaural_avx2_object PROPERTIES PASS_REGULAR_EXPRESSION " 0 failure\\(s\\)")

# The cockpit space (docs/COCKPIT_SPACE.md 13, CORE C2-C14 with the metrics of section 10) on the synthetic set, and
# its metrics on the bundled set (prints SKIP until it exists). `binaural_room_test --cpu` repeats C9 alone,
# `--long` runs R10 for 10 minutes.
add_executable(binaural_room_test test/room_test.cpp)
target_link_libraries(binaural_room_test PRIVATE binaural_core)
target_include_directories(binaural_room_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/test)
target_compile_options(binaural_room_test PRIVATE /O2)
target_compile_definitions(binaural_room_test PRIVATE BINAURAL_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
add_test(NAME binaural_room COMMAND binaural_room_test)
set_tests_properties(binaural_room PROPERTIES PASS_REGULAR_EXPRESSION " 0 failure\\(s\\)")
add_test(NAME binaural_room_default_data COMMAND binaural_room_test --default-data)
set_tests_properties(binaural_room_default_data PROPERTIES PASS_REGULAR_EXPRESSION " 0 failure\\(s\\)")

# binaural_room_render: WAV + metrics JSON per run, for the listening-test kit (tools/listening-test) and by hand.
add_executable(binaural_room_render test/room_render.cpp)
target_link_libraries(binaural_room_render PRIVATE binaural_core)
target_include_directories(binaural_room_render PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/test)
target_compile_options(binaural_room_render PRIVATE /O2)
target_compile_definitions(binaural_room_render PRIVATE BINAURAL_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
add_test(NAME binaural_room_render_smoke
    COMMAND binaural_room_render --out ${CMAKE_CURRENT_BINARY_DIR}/room_render_smoke --name smoke --family bubble --strength 2
            --source 0.45,0.2,0 --source 20,0,0 --signal pinkbursts --seconds 0.5)
set_tests_properties(binaural_room_render_smoke PROPERTIES PASS_REGULAR_EXPRESSION "smoke.wav written \\(0 clipped")

# A14: the bundled generic set (generated by scripts/fetch-hrtf.ps1 + the CLI). Prints "SKIP A14" until it exists.
add_test(NAME binaural_default_data COMMAND binaural_core_test --default-data)
set_tests_properties(binaural_default_data PROPERTIES PASS_REGULAR_EXPRESSION " 0 failure\\(s\\)")
# Wall-clock verdicts: label alone, so msvc.cmd's ctest gate runs them under the exclusive quiet lock and
# scripts/build-binaural.ps1 leaves them out while the pilot uses the PC. binaural_core: A12 real time (fails below
# 10 % load with a 1 + load margin) and A11 denormal <= 2x normal; binaural_room: C11 worst block < 25 % of 170 ms,
# C9 p99 <= 0.30 / 0.50 ms, R10 last/first cycles < 1.5.
set_tests_properties(binaural_core binaural_room PROPERTIES LABELS alone)
