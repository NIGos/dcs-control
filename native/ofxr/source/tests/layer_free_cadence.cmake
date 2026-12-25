# DCS Control (0160): free cadence (`[ofxr] free_cadence=1` under adaptive
# cadence at the deep pipeline; CADENCE_INI beside the layer DLL) in a
# call-chain scenario (MODE). The call chain checks what was shown (the
# synthetics between every two real frames, real frames at their told time,
# nothing out of order). The flight log must show free cadence configured and
# active, adaptive cadence on in 2X's shape at the deep pipeline, and every
# pattern of REQUIRE and none of FORBID (regular expressions, separated by
# @@). KEY_OFF=1: the key absent (dcs-cadence's ini): no free cadence record.
# (KEY_OFF, not OFF: if(OFF) reads the constant OFF, never the variable.)
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN CADENCE_INI WORK_DIR MODE)
    if(NOT DEFINED ${required_variable})
        message(FATAL_ERROR "${required_variable} was not provided")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(COPY "${LAYER_DLL}" DESTINATION "${WORK_DIR}")
file(COPY "${CADENCE_INI}" DESTINATION "${WORK_DIR}")
get_filename_component(cadence_ini_name "${CADENCE_INI}" NAME)
file(RENAME "${WORK_DIR}/${cadence_ini_name}" "${WORK_DIR}/ofxr_bridge.ini")

get_filename_component(layer_name "${LAYER_DLL}" NAME)
execute_process(
    COMMAND "${CALL_CHAIN}"
        "${WORK_DIR}/${layer_name}"
        "${WORK_DIR}/fake-runtime.log"
        "${MODE}"
    RESULT_VARIABLE call_chain_result
    OUTPUT_VARIABLE call_chain_output
    ERROR_VARIABLE call_chain_error)
message(STATUS "${call_chain_output}")
if(NOT call_chain_result EQUAL 0)
    message(FATAL_ERROR
        "Call chain '${MODE}' failed (${call_chain_result}):\n"
        "${call_chain_output}\n${call_chain_error}")
endif()

file(GLOB flight_logs "${WORK_DIR}/ofxr-bridge-flight-*.log")
list(LENGTH flight_logs flight_log_count)
if(NOT flight_log_count EQUAL 1)
    message(FATAL_ERROR "Expected one OFXR flight log, found ${flight_log_count}")
endif()
list(GET flight_logs 0 flight_log)
file(READ "${flight_log}" contents)

set(expected_records
    # Adaptive cadence on at creation, in 2X's shape at the deep pipeline.
    "op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=0"
    "op=presenter_transition result=700 dur_us=0 a=2 b=1 c=0"
    "op=adaptive_throughput result=6 ")
if(NOT KEY_OFF)
    list(APPEND expected_records
        # Free cadence configured (no latency cap; the GPU-queue guard's
        # default 1000 us in the lead's bits, the planner's most periods, 3,
        # in the samples' bits: 1000 | 3 << 32), then active.
        "op=adaptive_switch result=40 dur_us=0 a=0 b=0 c=12884902888"
        "op=adaptive_switch result=40 dur_us=0 a=1 ")
endif()
foreach(expected IN LISTS expected_records)
    string(FIND "${contents}" "${expected}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "The flight log is missing: ${expected}")
    endif()
endforeach()
if(KEY_OFF)
    string(REGEX MATCH "op=adaptive_switch result=40 [^\n]*" free_record "${contents}")
    if(NOT free_record STREQUAL "")
        message(FATAL_ERROR "Free cadence ran with its key off: ${free_record}")
    endif()
endif()
if(DEFINED REQUIRE)
    string(REPLACE "@@" ";" required_patterns "${REQUIRE}")
    foreach(pattern IN LISTS required_patterns)
        string(REGEX MATCH "${pattern}" matched "${contents}")
        if(matched STREQUAL "")
            message(FATAL_ERROR "The flight log has nothing matching: ${pattern}")
        endif()
    endforeach()
endif()
# DCS Control (0210): REQUIRE_COUNT, "<regular expression>=><least count>"
# items separated by @@: the flight log has at least that many lines
# matching (free cadence's slots: a placed pair per free frame, not one per
# engagement).
if(DEFINED REQUIRE_COUNT)
    string(REPLACE "@@" ";" counted_items "${REQUIRE_COUNT}")
    foreach(item IN LISTS counted_items)
        string(FIND "${item}" "=>" arrow REVERSE)
        if(arrow EQUAL -1)
            message(FATAL_ERROR "REQUIRE_COUNT item without =>: ${item}")
        endif()
        string(SUBSTRING "${item}" 0 ${arrow} pattern)
        math(EXPR count_at "${arrow} + 2")
        string(SUBSTRING "${item}" ${count_at} -1 least)
        string(REGEX MATCHALL "${pattern}[^\n]*" matches "${contents}")
        list(LENGTH matches found_count)
        message(STATUS "${found_count} flight log lines match ${pattern} (at least ${least})")
        if(found_count LESS least)
            message(FATAL_ERROR
                "The flight log has ${found_count} lines matching ${pattern}, fewer than ${least}")
        endif()
    endforeach()
endif()
# DCS Control (0220): REQUIRE_EXACT, as REQUIRE_COUNT but the flight log has
# exactly that many lines matching (the live switches: one record per switch,
# none ignored).
if(DEFINED REQUIRE_EXACT)
    string(REPLACE "@@" ";" exact_items "${REQUIRE_EXACT}")
    foreach(item IN LISTS exact_items)
        string(FIND "${item}" "=>" arrow REVERSE)
        if(arrow EQUAL -1)
            message(FATAL_ERROR "REQUIRE_EXACT item without =>: ${item}")
        endif()
        string(SUBSTRING "${item}" 0 ${arrow} pattern)
        math(EXPR count_at "${arrow} + 2")
        string(SUBSTRING "${item}" ${count_at} -1 exact)
        string(REGEX MATCHALL "${pattern}[^\n]*" matches "${contents}")
        list(LENGTH matches found_count)
        message(STATUS "${found_count} flight log lines match ${pattern} (exactly ${exact})")
        if(NOT found_count EQUAL exact)
            message(FATAL_ERROR
                "The flight log has ${found_count} lines matching ${pattern}, not ${exact}")
        endif()
    endforeach()
endif()
# DCS Control (0210): MAX_LATENCY_US, the readiness latency (adaptive_throughput
# result=2 c, release to first synthetic, p90 of a second) stays under it in
# every second that has one, and at least one second has one: a free frame's
# release is its own xrWaitFrame's return. Taken from the last hold's release,
# which stands still while free cadence runs, it grew with every free frame.
if(DEFINED MAX_LATENCY_US)
    string(REGEX MATCHALL "op=adaptive_throughput result=2 dur_us=[0-9]+ a=[0-9]+ b=[0-9]+ c=[0-9]+" latency_lines
        "${contents}")
    set(latency_samples 0)
    set(latency_max 0)
    foreach(line IN LISTS latency_lines)
        string(REGEX MATCH "c=([0-9]+)$" latency_field "${line}")
        set(latency "${CMAKE_MATCH_1}")
        if(latency GREATER 0)
            math(EXPR latency_samples "${latency_samples} + 1")
            if(latency GREATER latency_max)
                set(latency_max ${latency})
            endif()
        endif()
    endforeach()
    message(STATUS "Readiness latency: ${latency_samples} seconds with a p90, largest ${latency_max} us (at most ${MAX_LATENCY_US})")
    if(latency_samples EQUAL 0)
        message(FATAL_ERROR "No second with a readiness latency (adaptive_throughput result=2 c)")
    endif()
    if(latency_max GREATER MAX_LATENCY_US)
        message(FATAL_ERROR "Readiness latency ${latency_max} us over ${MAX_LATENCY_US} us: a free frame's release is stale")
    endif()
endif()
# DCS Control (0210): SLOT_WINDOW_MAX_US, every window of record 41 a=2 is
# timed (dur_us= its span, from its first pair to its close) and spans at most
# that: a second, less where it closed at its last pair; never a reset or a gap.
if(DEFINED SLOT_WINDOW_MAX_US)
    string(REGEX MATCHALL "op=adaptive_switch result=41 dur_us=[0-9]+ a=2 " window_lines "${contents}")
    list(LENGTH window_lines window_count)
    if(window_count EQUAL 0)
        message(FATAL_ERROR "No record 41 a=2")
    endif()
    set(window_max 0)
    foreach(line IN LISTS window_lines)
        string(REGEX MATCH "dur_us=([0-9]+)" window_field "${line}")
        set(span "${CMAKE_MATCH_1}")
        if(span EQUAL 0)
            message(FATAL_ERROR "A window of record 41 a=2 without its span: ${line}")
        endif()
        if(span GREATER window_max)
            set(window_max ${span})
        endif()
    endforeach()
    message(STATUS "Record 41 a=2: ${window_count} windows, the longest ${window_max} us (at most ${SLOT_WINDOW_MAX_US})")
    if(window_max GREATER SLOT_WINDOW_MAX_US)
        message(FATAL_ERROR "A window of record 41 a=2 spans ${window_max} us, over ${SLOT_WINDOW_MAX_US} us")
    endif()
endif()
if(DEFINED FORBID)
    string(REPLACE "@@" ";" forbidden_patterns "${FORBID}")
    foreach(pattern IN LISTS forbidden_patterns)
        string(REGEX MATCH "${pattern}[^\n]*" matched "${contents}")
        if(NOT matched STREQUAL "")
            message(FATAL_ERROR "The flight log must not have: ${matched}")
        endif()
    endforeach()
endif()
