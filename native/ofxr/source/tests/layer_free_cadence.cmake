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
if(DEFINED FORBID)
    string(REPLACE "@@" ";" forbidden_patterns "${FORBID}")
    foreach(pattern IN LISTS forbidden_patterns)
        string(REGEX MATCH "${pattern}[^\n]*" matched "${contents}")
        if(NOT matched STREQUAL "")
            message(FATAL_ERROR "The flight log must not have: ${matched}")
        endif()
    endforeach()
endif()
