cmake_minimum_required(VERSION 3.20)
project(DcsQvCull C CXX)

# DcsQvCull: CPU-side optimizations inside DCS (streaming timer cache, culling partition boost, model allocator
# slabs, texture streaming dedupe, effect constant-buffer skip, plain statistics counter), loaded by
# Saved Games\DCS\Scripts\Hooks\DcsQvCull.lua. Built by scripts/build-dcsqvcull.ps1.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

# /Brepro: a relink of unchanged sources gives the same bytes (no PE timestamp), so the test cache (scripts/test-cache.ps1)
# and KnownComponents.txt see an unchanged payload as unchanged. Nothing compares this module's own timestamp.
set(DCSQV_OPTS /W4 /O2 /wd4201 /Brepro $<$<COMPILE_LANGUAGE:CXX>:/EHsc /permissive->)
set(DCSQV_DEFS WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)

# Stable loader, loaded once by the Lua hook; hot-reloads the payload.
add_library(DcsQvCull SHARED src/loader.cpp)
target_compile_options(DcsQvCull PRIVATE ${DCSQV_OPTS})
target_compile_definitions(DcsQvCull PRIVATE ${DCSQV_DEFS})
target_link_options(DcsQvCull PRIVATE /Brepro)

# Binaural audio (docs/BINAURAL_AUDIO.md): the interface headers live in native/binaural/include (no copies).
# BinauralCore (the HRTF renderer, native/binaural/src) is built here from its sources as a static library and linked
# into the payload; native/binaural is not add_subdirectory'd, its own tests belong to scripts/build-binaural.ps1, not
# to this ctest. The default HRTF set is embedded as RCDATA HRTF_DEFAULT when native/binaural/data/sadie2_ku100.dcshrtf
# exists; without it the module stays off ("audio: off (no HRTF set: this build has no default HRTF set)").
set(DCSQV_BINAURAL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../binaural)
set(DCSQV_BINAURAL_INCLUDE ${DCSQV_BINAURAL_DIR}/include)
set(DCSQV_HRTF_DEFAULT ${DCSQV_BINAURAL_DIR}/data/sadie2_ku100.dcshrtf)
add_library(DcsQvBinauralCore STATIC
  ${DCSQV_BINAURAL_DIR}/src/hrtf_set.cpp
  ${DCSQV_BINAURAL_DIR}/src/renderer.cpp
  ${DCSQV_BINAURAL_DIR}/src/kernels_sse.cpp
  ${DCSQV_BINAURAL_DIR}/src/kernels_avx2.cpp)
target_include_directories(DcsQvBinauralCore PUBLIC ${DCSQV_BINAURAL_INCLUDE})
target_compile_options(DcsQvBinauralCore PRIVATE /W4 /O2 /fp:precise /EHsc /permissive- /Brepro)
target_compile_definitions(DcsQvBinauralCore PRIVATE ${DCSQV_DEFS})
# kernels_avx2.cpp is the only file built with /arch:AVX2; it runs only when the CPU reports AVX2 and FMA.
set_source_files_properties(${DCSQV_BINAURAL_DIR}/src/kernels_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
# Cockpit space (docs/COCKPIT_SPACE.md): the core's Room (native/binaural/src/room.cpp, include/binaural_room.h and
# cockpit_space.h). The payload and the end-to-end test link it (DCSQV_HAVE_ROOM=1); DcsQvCullTests links the recording
# fake Room of test/audio_fake_core.cpp instead.
target_sources(DcsQvBinauralCore PRIVATE ${DCSQV_BINAURAL_DIR}/src/room.cpp)

# Measurements and optimizations; can be replaced while DCS runs.
set(DCSQV_PAYLOAD_SOURCES src/main.cpp src/d3d_vtbl.c)
if(EXISTS ${DCSQV_HRTF_DEFAULT})
  file(TO_CMAKE_PATH "${DCSQV_HRTF_DEFAULT}" DCSQV_HRTF_DEFAULT_RC)
  # Written only when its text changes (a rewrite at every configure relinked the payload); the set itself is a
  # dependency of the resource, so a changed .dcshrtf is embedded again.
  file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/payload_hrtf.rc CONTENT "HRTF_DEFAULT RCDATA \"${DCSQV_HRTF_DEFAULT_RC}\"\n" @ONLY)
  set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/payload_hrtf.rc PROPERTIES OBJECT_DEPENDS ${DCSQV_HRTF_DEFAULT})
  list(APPEND DCSQV_PAYLOAD_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/payload_hrtf.rc)
endif()
add_library(DcsQvCullPayload SHARED ${DCSQV_PAYLOAD_SOURCES})
target_compile_options(DcsQvCullPayload PRIVATE ${DCSQV_OPTS} /bigobj)  # main.cpp passed the COFF section limit (C1128)
target_compile_definitions(DcsQvCullPayload PRIVATE ${DCSQV_DEFS})
target_include_directories(DcsQvCullPayload PRIVATE ${DCSQV_BINAURAL_INCLUDE})
target_link_libraries(DcsQvCullPayload PRIVATE DcsQvBinauralCore)
target_link_options(DcsQvCullPayload PRIVATE /Brepro)
target_compile_definitions(DcsQvCullPayload PRIVATE DCSQV_HAVE_BINAURAL_CORE=1 DCSQV_HAVE_ROOM=1)
# The linker maps next to the module's two DLLs: a crash or a render-thread profile (profile_*.txt: "active_<n>.dll+0x...") can be read with our
# function names (artifacts/rt-audit-2026-12-05/measure/tools/symbolize_profile.py). /MAP writes a text file only: the DLLs' bytes are the same with or
# without it. On in every build of scripts/build-dcsqvcull.ps1; no map is in the package.
option(DCSQV_LINK_MAP "Write DcsQvCull.map and DcsQvCullPayload.map next to the DLLs" OFF)
if(DCSQV_LINK_MAP)
  foreach(t DcsQvCull DcsQvCullPayload)
    target_link_options(${t} PRIVATE /MAP:$<TARGET_FILE_DIR:${t}>/${t}.map)
  endforeach()
endif()
# Measurement builds only (levers audit 2026-12-06 C5): the payload logs the git commit it was built from (EmptyOracle
# lines "build="). Off by default: with it the payload's bytes change with every commit (the shipped build keeps /Brepro's
# "unchanged sources = unchanged bytes").
option(DCSQV_STAMP_COMMIT "Log the build's git commit (measurement builds)" OFF)
if(DCSQV_STAMP_COMMIT)
  set(DCSQV_STAMP_H ${CMAKE_CURRENT_BINARY_DIR}/gen/dcsqv_commit.h)
  add_custom_target(DcsQvCommitStamp ALL
    COMMAND ${CMAKE_COMMAND} -DOUT=${DCSQV_STAMP_H} -DSRC=${CMAKE_CURRENT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/commit_stamp.cmake
    BYPRODUCTS ${DCSQV_STAMP_H})
  add_dependencies(DcsQvCullPayload DcsQvCommitStamp)
  target_include_directories(DcsQvCullPayload PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen)
  target_compile_definitions(DcsQvCullPayload PRIVATE DCSQV_HAVE_COMMIT_STAMP=1)
endif()

# Offline checks (frustum decoding, Scene.dll export lookup, timer cache, partition boost, kill switch, suite report).
# The audio module's scenarios link a stand-in BinauralCore (test/audio_fake_core.cpp: a core whose output and refusals
# they control) and an allocation counter for the real-time threads (test/audio_rt_alloc.cpp); the end-to-end test
# below links the real one.
enable_testing()
# The suite is one program per part (test/part_<name>.cpp): each has its own copy of the module (src/main.cpp and its parts,
# all of it internal: DCSQV_TEST_UNIT), so the parts share no state, and each compiles alone. The module and the harness are
# compiled once, into the precompiled header (test/qv_test.h); a test header recompiles only the parts that include it.
set(DCSQV_TEST_PARTS base resolve models terrain view colour dlss trees cull device audio)
add_library(DcsQvCullTestSupport OBJECT src/d3d_vtbl.c test/audio_fake_core.cpp test/audio_rt_alloc.cpp)
# C4505: a part uses some of the module's functions; the payload's own build warns of one nobody uses.
# DCSQV_FAST_TESTS: the parts unoptimised, for work on the tests or the module: about a seventh of the compile time, but
# not the code the compiler makes of the shipped payload, and no wall-clock verdicts (no _timing entries). A release is
# tested without it (scripts/build-dcsqvcull.ps1 turns it off at every call).
option(DCSQV_FAST_TESTS "Compile the test parts with /Od (development only)" OFF)
set(DCSQV_TEST_OPTS /W4 $<IF:$<BOOL:${DCSQV_FAST_TESTS}>,/Od,/O2> /wd4201 /wd4505 /bigobj $<$<COMPILE_LANGUAGE:CXX>:/EHsc>)
set(DCSQV_TEST_DEFS UNICODE _UNICODE NOMINMAX DCSQV_HAVE_BINAURAL_CORE=1 DCSQV_HAVE_ROOM=1)
target_compile_options(DcsQvCullTestSupport PRIVATE ${DCSQV_TEST_OPTS})
target_compile_definitions(DcsQvCullTestSupport PRIVATE ${DCSQV_TEST_DEFS})
target_include_directories(DcsQvCullTestSupport PRIVATE ${DCSQV_BINAURAL_INCLUDE})
# The owner of the precompiled header: a library of one empty file that nobody links, so the parts wait for the header only
# (with a part as the owner they would wait for its link) and then compile side by side.
add_library(DcsQvCullTestUnit OBJECT test/qv_test.cpp)
target_compile_options(DcsQvCullTestUnit PRIVATE ${DCSQV_TEST_OPTS})
target_compile_definitions(DcsQvCullTestUnit PRIVATE ${DCSQV_TEST_DEFS})
target_include_directories(DcsQvCullTestUnit PRIVATE ${DCSQV_BINAURAL_INCLUDE})
target_precompile_headers(DcsQvCullTestUnit PRIVATE test/qv_test.h)
add_custom_target(DcsQvCullTests ALL)  # every part
foreach(part IN LISTS DCSQV_TEST_PARTS)
  set(t DcsQvCullTests_${part})
  add_executable(${t} test/part_${part}.cpp)
  target_compile_options(${t} PRIVATE ${DCSQV_TEST_OPTS})
  target_compile_definitions(${t} PRIVATE ${DCSQV_TEST_DEFS})
  target_include_directories(${t} PRIVATE ${DCSQV_BINAURAL_INCLUDE})
  target_link_libraries(${t} PRIVATE DcsQvCullTestSupport user32 kernel32)
  target_precompile_headers(${t} REUSE_FROM DcsQvCullTestUnit)
  # The Lua hook check (r63_lua_hook_test.h) runs ..\lua\DcsQvCull.lua with the stand-in module next to the program, as in
  # the module's own tree: the parts go to <build>\test, the hook to <build>\lua.
  set_target_properties(${t} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/test)
  add_dependencies(DcsQvCullTests ${t})
  add_dependencies(${t} DcsQvCullTestDlls DcsQvCullAppIni)  # below: also when one part is built alone
endforeach()
# #61 / REVIEW_R1 #2 (r61_test.h): two stand-in dxgi.dll proxies, DCS Control's Cheeky loader and another program's.
add_library(DcsQvCullFakeCheekyDxgi SHARED test/r61_fake_dxgi.cpp)
target_compile_definitions(DcsQvCullFakeCheekyDxgi PRIVATE R61_CHEEKY=1 NOMINMAX)
add_library(DcsQvCullFakeProxyDxgi SHARED test/r61_fake_dxgi.cpp)
target_compile_definitions(DcsQvCullFakeProxyDxgi PRIVATE NOMINMAX)
# The stand-in DLLs next to the parts that load them.
add_custom_target(DcsQvCullTestDlls ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/test/r61_cheeky ${CMAKE_CURRENT_BINARY_DIR}/test/r61_proxy
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:DcsQvCullFakePayload> ${CMAKE_CURRENT_BINARY_DIR}/test/qv_fake_payload.dll
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:DcsQvCullFakeCheekyDxgi> ${CMAKE_CURRENT_BINARY_DIR}/test/r61_cheeky/dxgi.dll
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:DcsQvCullFakeProxyDxgi> ${CMAKE_CURRENT_BINARY_DIR}/test/r61_proxy/dxgi.dll)
# Files the tests read, not compiled into them, copied by a target that runs at every build, not after a program links:
# a change that relinks nothing (a Lua hook edit, fixtures the C# suite regenerates with DCSVR_UPDATE_WRITTEN_KEYS=1) left
# the old copies, and the tests passed on them.
#   app_ini: the app's own DcsQvCull.ini for every Engine option off and on (invariants_test.h);
#   lua: the hook scripts/build-release.ps1 packages (r63_lua_hook_test.h);
#   src: the log-phrase and ini-key checks (R107) read the sources at ..\src next to the test programs, as in the module's tree.
add_custom_target(DcsQvCullAppIni ALL
  COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_CURRENT_BINARY_DIR}/app_ini
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/test/app_ini ${CMAKE_CURRENT_BINARY_DIR}/app_ini
  COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_CURRENT_BINARY_DIR}/lua
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/lua ${CMAKE_CURRENT_BINARY_DIR}/lua
  COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_CURRENT_BINARY_DIR}/src
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR}/src
  COMMENT "Test inputs: app_ini, lua, src")
set(DCSQV_TEST_DIR ${CMAKE_CURRENT_BINARY_DIR}/test-run)
file(MAKE_DIRECTORY ${DCSQV_TEST_DIR})
# How ctest runs the parts (test/qv_shard.h). Each kind of group is a process of its own per part, each group in exactly one:
#   DcsQvCullTests_<part>          the groups without a wall-clock verdict, on the CPU or WARP, side by side (ctest --parallel);
#   DcsQvCullTests_<part>_s<k>     ... of a part with long groups, balanced over that many processes;
#   DcsQvCullTests_<part>_gpu      the groups on the real GPU: never two at once (RESOURCE_LOCK here and on the label-alone
#                                  entries; test/gpu_lock.h for another worktree's run). TIMEOUT includes the wait for that lock;
#   DcsQvCullTests_<part>_sources  the long compiles of DCS's model sources, whose result a hardware device creates at the end:
#                                  beside the GPU processes, it takes the machine's GPU lock for that moment only;
#   DcsQvCullTests_<part>_timing   wall-clock verdicts, label alone.
# DcsQvCullTests_groups fails when a group is missing, is there twice, or its kind has no entry here (test/groups.txt).
set(DCSQV_SHARDS_models 4)
set(DCSQV_SHARDS_cull 4)
set(DCSQV_SHARDS_trees 3)
set(DCSQV_SHARDS_view 2)
set(DCSQV_TIMING_PARTS base resolve models terrain view colour device audio)
set(DCSQV_GPU_PARTS base resolve models device)
set(DCSQV_SOURCES_PARTS models)
set(DCSQV_PASS "\n0 failure\\(s\\)")
# A few minutes at most on an idle PC; the limit is for one that hangs: beside other builds a shard was cut off at 900 s, none failed.
function(dcsqv_part name part shard)  # further arguments: test properties
  add_test(NAME ${name} COMMAND DcsQvCullTests_${part} --shard ${shard} WORKING_DIRECTORY ${DCSQV_TEST_DIR})
  set_tests_properties(${name} PROPERTIES PASS_REGULAR_EXPRESSION "${DCSQV_PASS}" TIMEOUT 1800 ${ARGN})
endfunction()
function(dcsqv_shards prefix part count)
  if(NOT count)
    dcsqv_part(${prefix}_${part} ${part} 1/1)
  else()
    foreach(k RANGE 1 ${count})
      dcsqv_part(${prefix}_${part}_s${k} ${part} ${k}/${count})
    endforeach()
  endif()
endfunction()
foreach(part IN LISTS DCSQV_TEST_PARTS)
  dcsqv_shards(DcsQvCullTests ${part} "${DCSQV_SHARDS_${part}}")
endforeach()
if(NOT DCSQV_FAST_TESTS)
foreach(part IN LISTS DCSQV_TIMING_PARTS)
  dcsqv_part(DcsQvCullTests_${part}_timing ${part} timing LABELS alone RESOURCE_LOCK gpu)
endforeach()
endif()
# COST: a first run (ctest has no times yet) starts the longest chain first, the GPU processes one after the other.
foreach(part IN LISTS DCSQV_GPU_PARTS)
  dcsqv_part(DcsQvCullTests_${part}_gpu ${part} gpu RESOURCE_LOCK gpu COST 300)
endforeach()
foreach(part IN LISTS DCSQV_SOURCES_PARTS)
  dcsqv_part(DcsQvCullTests_${part}_sources ${part} sources COST 200)
endforeach()
foreach(k TEST TIMING GPU SOURCES)
  string(REPLACE ";" "," arg "${DCSQV_${k}_PARTS}")
  list(APPEND DCSQV_GROUP_ARGS "-D${k}=${arg}")
endforeach()
add_test(NAME DcsQvCullTests_groups COMMAND ${CMAKE_COMMAND} -DDIR=$<TARGET_FILE_DIR:DcsQvCullTests_base> ${DCSQV_GROUP_ARGS}
  -DWANT=${CMAKE_CURRENT_SOURCE_DIR}/test/groups.txt
  -P ${CMAKE_CURRENT_SOURCE_DIR}/test/groups.cmake)
add_test(NAME DcsQvCullTests_wiring COMMAND ${CMAKE_COMMAND} -DDIR=${CMAKE_CURRENT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/test/wiring.cmake)

# Binaural audio end to end: the payload's audio module on the fake ed_sound image with the real BinauralCore and the
# core harness's synthetic spherical-head set (native/binaural/test): ITD / ILD trajectory of a circling source, the
# radio centred, no allocation on the audio threads.
add_executable(DcsQvCullAudioE2ETests test/audio_e2e_test.cpp src/d3d_vtbl.c test/audio_rt_alloc.cpp)
target_compile_options(DcsQvCullAudioE2ETests PRIVATE ${DCSQV_TEST_OPTS})
target_compile_definitions(DcsQvCullAudioE2ETests PRIVATE ${DCSQV_TEST_DEFS})
target_precompile_headers(DcsQvCullAudioE2ETests REUSE_FROM DcsQvCullTestUnit)
set_source_files_properties(test/audio_rt_alloc.cpp src/d3d_vtbl.c PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
target_include_directories(DcsQvCullAudioE2ETests PRIVATE ${DCSQV_BINAURAL_DIR}/test ${DCSQV_BINAURAL_DIR}/src)
target_link_libraries(DcsQvCullAudioE2ETests PRIVATE DcsQvBinauralCore user32 kernel32)
set_target_properties(DcsQvCullAudioE2ETests PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/test)
add_test(NAME DcsQvCullAudioE2ETests COMMAND DcsQvCullAudioE2ETests --functional WORKING_DIRECTORY ${DCSQV_TEST_DIR})
add_test(NAME DcsQvCullAudioE2EClock COMMAND DcsQvCullAudioE2ETests --clock WORKING_DIRECTORY ${DCSQV_TEST_DIR})
set_tests_properties(DcsQvCullAudioE2ETests DcsQvCullAudioE2EClock PROPERTIES PASS_REGULAR_EXPRESSION "\n0 failure\\(s\\)" TIMEOUT 600)
# Wall-clock verdicts: label alone, so msvc.cmd's ctest gate runs them under the exclusive quiet lock and
# scripts/build-dcsqvcull.ps1 leaves them out while the pilot uses the PC. The DcsQvCullTests_<part>_timing
# entries run the suite's groups with ungated time checks (QvTimingGroup), among them (ownship matcher < 5 ms, OVL idle end < 50 us, R90 log p99 < 50 us, frame A/B
# ON < OFF per pair, prefetch spin 0.5-2 ms, log writer kick < 100 ms, shadow plan wait < 10 ms, R97 cost < full/4);
# DcsQvCullAudioE2EClock: the module's wall-clock p99 <= 2.5 ms, the room's <= 0.5 ms, no budget back-off.
set_tests_properties(DcsQvCullAudioE2EClock PROPERTIES LABELS alone)
# The payload's own copy of kernels_avx2.cpp (DcsQvBinauralCore, compiled here, not native/binaural's object): it must
# define no function outside binaural::kernels, or the linker may keep an AVX2 COMDAT for SSE2 code (the same check as
# native/binaural's ctest binaural_avx2_object).
add_test(NAME DcsQvBinauralCoreAvx2Object
    COMMAND pwsh -NoProfile -File ${DCSQV_BINAURAL_DIR}/test/check_avx2_object.ps1 "$<TARGET_OBJECTS:DcsQvBinauralCore>")
set_tests_properties(DcsQvBinauralCoreAvx2Object PROPERTIES PASS_REGULAR_EXPRESSION " 0 failure\\(s\\)")

# offline tool (notes/empty-items.md step 0), built on request only
add_executable(EmptyItemsCount EXCLUDE_FROM_ALL tools/empty_items/empty_items_count.cpp)
target_compile_options(EmptyItemsCount PRIVATE /W4 /O2 /EHsc)
# its flight study (notes/empty-items-flight.md), the same
add_executable(EmptyItemsFlight EXCLUDE_FROM_ALL tools/empty_items/empty_items_flight.cpp)
target_compile_options(EmptyItemsFlight PRIVATE /W4 /O2 /EHsc)
# the count for items out of view (notes/empty-items-view.md), the same
add_executable(EmptyItemsView EXCLUDE_FROM_ALL tools/empty_items/empty_items_view.cpp)
target_compile_options(EmptyItemsView PRIVATE /W4 /O2 /EHsc)
# the count for items outside a cascade (notes/empty-items-cascade.md), the same
add_executable(EmptyItemsCascade EXCLUDE_FROM_ALL tools/empty_items/empty_items_cascade.cpp)
target_compile_options(EmptyItemsCascade PRIVATE /W4 /O2 /EHsc)

# Motion contract revision 4 (docs/FOCUS_MOTION.md): the vendored header compiles on its own, keeps the revision 3
# layout for older readers, and its reader helpers (focus views, depth plane, previous slot) behave as documented.
add_executable(DcsQvMotionContractTests test/motion_contract_test.cpp)
target_compile_options(DcsQvMotionContractTests PRIVATE /W4 /WX /O2 /EHsc)
target_compile_definitions(DcsQvMotionContractTests PRIVATE NOMINMAX)
add_test(NAME DcsQvMotionContractTests COMMAND DcsQvMotionContractTests WORKING_DIRECTORY ${DCSQV_TEST_DIR})
set_tests_properties(DcsQvMotionContractTests PROPERTIES PASS_REGULAR_EXPRESSION "\n0 failure\\(s\\)" TIMEOUT 60)

# The rule of the in-flight keys (src/dcsvr_keys.h, the same text in every native part): states of the keyboard, AltGr
# among them, against saved modifiers.
add_executable(DcsQvKeysTests test/keys_test.cpp)
target_compile_options(DcsQvKeysTests PRIVATE /W4 /WX /O2 /EHsc)
add_test(NAME DcsQvKeysTests COMMAND DcsQvKeysTests WORKING_DIRECTORY ${DCSQV_TEST_DIR})
set_tests_properties(DcsQvKeysTests PROPERTIES PASS_REGULAR_EXPRESSION "\n0 failure\\(s\\)" TIMEOUT 60)

# The in-flight keys the app presses without the keyboard (src/dcsvr_flight_keys.h): one press is taken once, by the DCS it
# is for, and a stale one never.
add_executable(DcsQvFlightKeysTests test/flight_keys_test.cpp)
target_compile_options(DcsQvFlightKeysTests PRIVATE /W4 /WX /O2 /EHsc)
target_compile_definitions(DcsQvFlightKeysTests PRIVATE NOMINMAX)
add_test(NAME DcsQvFlightKeysTests COMMAND DcsQvFlightKeysTests WORKING_DIRECTORY ${DCSQV_TEST_DIR})
set_tests_properties(DcsQvFlightKeysTests PROPERTIES PASS_REGULAR_EXPRESSION "\n0 failure\\(s\\)" TIMEOUT 60)

# The detour stub's code and pointer pages: a hot reload must never leave the stub without execute rights (the shipped
# page builder, src/detour_page.h, rewritten by the loader's own WriteSlot while six threads run through it).
add_executable(DcsQvCullDetourTests test/detour_test.cpp)
target_compile_options(DcsQvCullDetourTests PRIVATE /O2 /EHa)
target_compile_definitions(DcsQvCullDetourTests PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(DcsQvCullDetourTests PRIVATE user32 kernel32)
add_test(NAME DcsQvCullDetourTests COMMAND DcsQvCullDetourTests WORKING_DIRECTORY ${DCSQV_TEST_DIR})
set_tests_properties(DcsQvCullDetourTests PROPERTIES PASS_REGULAR_EXPRESSION "\n0 failure\\(s\\)" TIMEOUT 300)

# Signature scanner and relocation of the hook sites after a DCS patch ([General] SigScan), checked offline.
add_executable(DcsQvCullSigscanTests test/sigscan_test_main.cpp)
target_compile_options(DcsQvCullSigscanTests PRIVATE /W4 /O2 /EHsc)
target_compile_definitions(DcsQvCullSigscanTests PRIVATE UNICODE _UNICODE NOMINMAX)
add_test(NAME DcsQvCullSigscanTests COMMAND DcsQvCullSigscanTests WORKING_DIRECTORY ${DCSQV_TEST_DIR})
set_tests_properties(DcsQvCullSigscanTests PROPERTIES TIMEOUT 300)

# The loader with a stand-in payload next to it: payload swaps, DCS exit during a swap, the previous log kept.
set(DCSQV_LOADER_TEST_DIR ${CMAKE_CURRENT_BINARY_DIR}/loader-test)
add_library(DcsQvCullFakePayload SHARED test/qv_fake_payload.cpp)
target_compile_options(DcsQvCullFakePayload PRIVATE /W4 /O2 /EHsc)
target_compile_definitions(DcsQvCullFakePayload PRIVATE UNICODE _UNICODE NOMINMAX)
set_target_properties(DcsQvCullFakePayload PROPERTIES OUTPUT_NAME qv_fake_payload RUNTIME_OUTPUT_DIRECTORY ${DCSQV_LOADER_TEST_DIR})
add_executable(DcsQvCullLoaderTests test/loader_test.cpp)
target_compile_options(DcsQvCullLoaderTests PRIVATE /W4 /O2 /EHsc)
target_compile_definitions(DcsQvCullLoaderTests PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(DcsQvCullLoaderTests PRIVATE user32 kernel32)
set_target_properties(DcsQvCullLoaderTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${DCSQV_LOADER_TEST_DIR})
add_dependencies(DcsQvCullLoaderTests DcsQvCullFakePayload)
add_test(NAME DcsQvCullLoaderTests COMMAND DcsQvCullLoaderTests WORKING_DIRECTORY ${DCSQV_LOADER_TEST_DIR})
set_tests_properties(DcsQvCullLoaderTests PROPERTIES PASS_REGULAR_EXPRESSION "(^|\n)0 failure\\(s\\)" TIMEOUT 300)

# The DLSS edge repair on real DLSS (the jitter sign: src/dlss_repair.h AfterParams): an NVIDIA GPU
# (the driver's NGX core, DCS's nvngx_dlss.dll) around the module's own After code on synthetic sequences with a ground
# truth. Not part of the default build nor run by ctest (it needs the GPU and DCS's DLSS directory): build it with
# cmake --build <build> --target DcsQvCullDlssJitterHarness, then run
# <build>/test/dlss_jitter_harness.exe <_nvngx.dll> <DLSS directory> <out dir> [all|quick].
add_executable(DcsQvCullDlssJitterHarness EXCLUDE_FROM_ALL test/dlss_jitter_harness.cpp src/d3d_vtbl.c test/audio_fake_core.cpp test/audio_rt_alloc.cpp)
target_compile_options(DcsQvCullDlssJitterHarness PRIVATE /W4 /O2 /wd4201 /bigobj $<$<COMPILE_LANGUAGE:CXX>:/EHsc>)
target_compile_definitions(DcsQvCullDlssJitterHarness PRIVATE UNICODE _UNICODE NOMINMAX DCSQV_HAVE_BINAURAL_CORE=1 DCSQV_HAVE_ROOM=1)
target_include_directories(DcsQvCullDlssJitterHarness PRIVATE ${DCSQV_BINAURAL_INCLUDE})
target_link_libraries(DcsQvCullDlssJitterHarness PRIVATE user32 kernel32 d3d11 dxgi)
set_target_properties(DcsQvCullDlssJitterHarness PROPERTIES OUTPUT_NAME dlss_jitter_harness RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/test)

