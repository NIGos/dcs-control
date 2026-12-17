# DCS Control (0079): adaptive cadence at the shallow depth (`adaptive_cadence=1`,
# `deep_pipeline=0`; CADENCE_INI beside the layer DLL) in a call-chain scenario
# (MODE): dcs-cadence, or one of GitHub #23's flights - dcs-cadence-held (a
# runtime that holds xrEndFrame for a first synthetic), dcs-cadence-limit
# (missed slots that a cadence of 3 does not cure) and dcs-cadence-hitch (long
# frames at 1X). The call chain checks what was shown and, where EXPECT is
# given (1, 2 or 3), the cadence most of its judged stretch was handed. The
# flight log must show adaptive cadence on in 2X's shape at the shallow depth,
# every pattern of REQUIRE and none of FORBID (regular expressions, separated
# by @@), and after the first record matching AFTER nothing matching
# AFTER_FORBID.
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

# DCS Control (0241): KEYS - further lines of the [ofxr] section.
if(DEFINED KEYS)
    file(READ "${WORK_DIR}/ofxr_bridge.ini" cadence_ini_text)
    string(REPLACE "[ofxr]" "[ofxr]\n${KEYS}" cadence_ini_text "${cadence_ini_text}")
    file(WRITE "${WORK_DIR}/ofxr_bridge.ini" "${cadence_ini_text}")
endif()
if(DEFINED EXPECT)
    set(ENV{XRFG_TEST_C23_EXPECT} "${EXPECT}")
else()
    unset(ENV{XRFG_TEST_C23_EXPECT})
endif()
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

# DCS Control (0131): FIXED - a fixed 2X at the shallow depth with adaptive
# control off (dcs-leader-fixed): the session's shape only, and no adaptive
# record at all.
# DCS Control (0241): DEEP - the deeper pipeline's shape (dcs-cadence-panel).
set(cadence_depth 0)
if(DEFINED DEEP)
    set(cadence_depth 1)
endif()
if(DEFINED FIXED)
    set(expected_records
        "op=presenter_transition result=700 dur_us=0 a=2 b=0 c=0")
    string(REGEX MATCH "op=adaptive_switch [^\n]*" adaptive_record "${contents}")
    if(NOT adaptive_record STREQUAL "")
        message(FATAL_ERROR "Adaptive control acted at a fixed 2X: ${adaptive_record}")
    endif()
else()
    set(expected_records
        # Adaptive cadence on at creation, in 2X's shape at the shallow depth.
        "op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=0"
        "op=presenter_transition result=700 dur_us=0 a=2 b=${cadence_depth} c=0"
        "op=adaptive_throughput result=6 ")
endif()
foreach(expected IN LISTS expected_records)
    string(FIND "${contents}" "${expected}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "The flight log is missing: ${expected}")
    endif()
endforeach()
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
if(DEFINED AFTER)
    string(REGEX MATCH "${AFTER}" first "${contents}")
    if(first STREQUAL "")
        message(FATAL_ERROR "The flight log has nothing matching: ${AFTER}")
    endif()
    string(FIND "${contents}" "${first}" first_at)
    string(SUBSTRING "${contents}" ${first_at} -1 tail)
    string(REGEX MATCH "${AFTER_FORBID}[^\n]*" matched "${tail}")
    if(NOT matched STREQUAL "")
        message(FATAL_ERROR "After '${first}' the flight log must not have: ${matched}")
    endif()
endif()
