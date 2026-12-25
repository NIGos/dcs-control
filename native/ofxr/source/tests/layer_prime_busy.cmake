# DCS Control (0255, 0256): a prime (a frame shown without generated ones)
# refused because the GPU still owes its destination earlier work. The call
# chain's d3d11-bridge-busy mode with XRFG_TEST_PRIME_BUSY=<us>: the layer
# holds its synthesis queue for that long, so the fences are really late. The
# call chain checks every frame's real pixels in each run.
#
#   off      given back, both keys 0: refused, said (check 1, flags prime), the
#            runtime swapchain is made again, the continuity reset.
#   kept     given back, cold_busy_wait_us=10000, the GPU 1 ms late: the wait
#            keeps the frame: nothing made again, no reset.
#   late     the same, the GPU 80 ms late: the wait ends at its bound and the
#            frame takes the old way.
#   warm     not given back, prime_busy_wait_us=2000, the GPU
#            80 ms late: ends at 2 ms; cold_busy_wait_us=10000 is not used.
#   source_* (0264) off, kept and late again, the late work the last read of
#            the history slot the prime reads from (here the application's own
#            shared texture, read in place): check 5, or 0, unasked, with no key.
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN PIPELINE_INI WORK_DIR)
    if(NOT DEFINED ${required_variable})
        message(FATAL_ERROR "${required_variable} was not provided")
    endif()
endforeach()
file(READ "${PIPELINE_INI}" base_ini)
if(NOT base_ini MATCHES "lazy_runtime_reclaim_ms=200")
    message(FATAL_ERROR "${PIPELINE_INI} has no lazy_runtime_reclaim_ms=200")
endif()
get_filename_component(layer_name "${LAYER_DLL}" NAME)

function(run_arm arm hold_us keys out_contents)
    set(arm_dir "${WORK_DIR}/${arm}")
    file(REMOVE_RECURSE "${arm_dir}")
    file(MAKE_DIRECTORY "${arm_dir}")
    file(COPY "${LAYER_DLL}" DESTINATION "${arm_dir}")
    string(REPLACE "lazy_runtime_reclaim_ms=200" "${keys}" arm_ini "${base_ini}")
    file(WRITE "${arm_dir}/ofxr_bridge.ini" "${arm_ini}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env "XRFG_TEST_PRIME_BUSY=${hold_us}" ${ARGN}
            "${CALL_CHAIN}" "${arm_dir}/${layer_name}" "${arm_dir}/fake-runtime.log" d3d11-bridge-busy
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "prime busy (${arm}): call chain failed (${result}):\n${output}\n${error}")
    endif()
    file(GLOB flight_logs "${arm_dir}/ofxr-bridge-flight-*.log")
    list(LENGTH flight_logs flight_log_count)
    if(NOT flight_log_count EQUAL 1)
        message(FATAL_ERROR "prime busy (${arm}): expected one flight log, found ${flight_log_count}")
    endif()
    file(READ "${flight_logs}" contents)
    set(${out_contents} "${contents}" PARENT_SCOPE)
endfunction()

function(count_matches contents pattern out_count)
    string(REGEX MATCHALL "${pattern}" matches "${contents}")
    list(LENGTH matches count)
    set(${out_count} ${count} PARENT_SCOPE)
endfunction()

# The one synthesis_busy record of a kind: how long it waited (us), and b.
function(busy_record contents result arm out_us out_b)
    if(NOT "${contents}" MATCHES "op=synthesis_busy result=${result} dur_us=([0-9]+) a=[0-9]+ b=([0-9]+)")
        message(FATAL_ERROR "prime busy (${arm}): no synthesis_busy result=${result}")
    endif()
    set(${out_us} ${CMAKE_MATCH_1} PARENT_SCOPE)
    set(${out_b} ${CMAKE_MATCH_2} PARENT_SCOPE)
endfunction()

# After the hold: runtime swapchains made, continuity resets.
function(expect_after contents arm made resets)
    string(FIND "${contents}" "op=synthesis_busy" at)
    string(SUBSTRING "${contents}" ${at} -1 after)
    count_matches("${after}" "op=d3d11_bridge result=9 " made_now)
    count_matches("${after}" "op=continuity_reset result=0 " resets_now)
    if(NOT made_now EQUAL made OR NOT resets_now EQUAL resets)
        message(FATAL_ERROR "prime busy (${arm}): ${made_now} runtime swapchains made again (expected ${made}), "
            "${resets_now} continuity resets (expected ${resets})")
    endif()
endfunction()

function(expect_given_back contents arm expected)
    count_matches("${contents}" "op=d3d11_bridge result=10 " back)
    if((expected AND back EQUAL 0) OR (NOT expected AND NOT back EQUAL 0))
        message(FATAL_ERROR "prime busy (${arm}): ${back} runtime swapchains given back")
    endif()
endfunction()

set(prime 8)
set(cold 16)

run_arm(off 80000 "lazy_runtime_reclaim_ms=200" off)
expect_given_back("${off}" off TRUE)
busy_record("${off}" 1 off waited b)
math(EXPR expected "1 | (${prime} << 8)")
if(NOT waited EQUAL 0 OR NOT b EQUAL expected)
    message(FATAL_ERROR "prime busy (off): waited ${waited} us, b=${b} (expected 0, ${expected})")
endif()
expect_after("${off}" off 1 1)

# A loaded machine can be later than the bound by itself: run again then.
foreach(attempt RANGE 1 4)
    run_arm(kept 1000 "lazy_runtime_reclaim_ms=200\ncold_busy_wait_us=10000" kept)
    if(kept MATCHES "op=synthesis_busy result=2 ")
        break()
    endif()
endforeach()
expect_given_back("${kept}" kept TRUE)
busy_record("${kept}" 2 kept waited b)
math(EXPR expected "1 | ((${prime} | ${cold}) << 8) | (10000 << 32)")
if(waited EQUAL 0 OR NOT b EQUAL expected)
    message(FATAL_ERROR "prime busy (kept): waited ${waited} us, b=${b} (expected more than 0, ${expected})")
endif()
expect_after("${kept}" kept 0 0)
set(kept_us ${waited})

run_arm(late 80000 "lazy_runtime_reclaim_ms=200\ncold_busy_wait_us=10000" late)
expect_given_back("${late}" late TRUE)
busy_record("${late}" 1 late waited b)
if(waited LESS 9900 OR NOT b EQUAL expected)
    message(FATAL_ERROR "prime busy (late): waited ${waited} us, b=${b} (expected 10000, ${expected})")
endif()
expect_after("${late}" late 1 1)
set(late_us ${waited})

run_arm(warm 80000 "lazy_runtime_reclaim_ms=600000\nprime_busy_wait_us=2000\ncold_busy_wait_us=10000" warm)
expect_given_back("${warm}" warm FALSE)
busy_record("${warm}" 1 warm waited b)
math(EXPR expected "1 | (${prime} << 8) | (2000 << 32)")
if(waited LESS 1900 OR NOT b EQUAL expected)
    message(FATAL_ERROR "prime busy (warm): waited ${waited} us, b=${b} (expected 2000, ${expected})")
endif()
expect_after("${warm}" warm 0 1)

# DCS Control (0264): the history slot's last read.
set(late_source "XRFG_TEST_SOURCE_BUSY=1")
run_arm(source_off 80000 "lazy_runtime_reclaim_ms=200" source_off ${late_source})
expect_given_back("${source_off}" source_off TRUE)
busy_record("${source_off}" 1 source_off source_us b)
math(EXPR expected "${prime} << 8")
if(NOT source_us EQUAL 0 OR NOT b EQUAL expected)
    message(FATAL_ERROR "prime busy (source_off): waited ${source_us} us, b=${b} (expected 0, ${expected})")
endif()
expect_after("${source_off}" source_off 1 1)

foreach(attempt RANGE 1 4)
    run_arm(source_kept 1000 "lazy_runtime_reclaim_ms=200\ncold_busy_wait_us=10000" source_kept ${late_source})
    if(source_kept MATCHES "op=synthesis_busy result=2 ")
        break()
    endif()
endforeach()
expect_given_back("${source_kept}" source_kept TRUE)
busy_record("${source_kept}" 2 source_kept source_us b)
math(EXPR expected "5 | ((${prime} | ${cold}) << 8) | (10000 << 32)")
if(source_us EQUAL 0 OR NOT b EQUAL expected)
    message(FATAL_ERROR "prime busy (source_kept): waited ${source_us} us, b=${b} (expected more than 0, ${expected})")
endif()
expect_after("${source_kept}" source_kept 0 0)

run_arm(source_late 80000 "lazy_runtime_reclaim_ms=200\ncold_busy_wait_us=10000" source_late ${late_source})
expect_given_back("${source_late}" source_late TRUE)
busy_record("${source_late}" 1 source_late source_late_us b)
if(source_late_us LESS 9900 OR NOT b EQUAL expected)
    message(FATAL_ERROR "prime busy (source_late): waited ${source_late_us} us, b=${b} (expected 10000, ${expected})")
endif()
expect_after("${source_late}" source_late 1 1)
message(STATUS "the source's last read: kept after ${source_us} us; given up after ${source_late_us} us")

message(STATUS "refused prime: off made 1 again; kept after ${kept_us} us, none made; late gave up after ${late_us} us; warm after ${waited} us")
