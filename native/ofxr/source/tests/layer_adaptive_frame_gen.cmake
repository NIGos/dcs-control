# DCS VR Control: runs the dcs-adaptive call-chain scenario with
# `adaptive_frame_gen=1` (ADAPTIVE_INI beside the layer DLL) and checks, from
# the flight log, that adaptive control took the session 3X -> 2X on headroom
# and 2X -> 3X when the application turned heavy, through the live switch,
# with the status and display time records a flight log is read by.
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN ADAPTIVE_INI WORK_DIR)
    if(NOT DEFINED ${required_variable})
        message(FATAL_ERROR "${required_variable} was not provided")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(COPY "${LAYER_DLL}" DESTINATION "${WORK_DIR}")
file(COPY "${ADAPTIVE_INI}" DESTINATION "${WORK_DIR}")
get_filename_component(adaptive_ini_name "${ADAPTIVE_INI}" NAME)
file(RENAME "${WORK_DIR}/${adaptive_ini_name}" "${WORK_DIR}/ofxr_bridge.ini")

get_filename_component(layer_name "${LAYER_DLL}" NAME)
execute_process(
    COMMAND "${CALL_CHAIN}"
        "${WORK_DIR}/${layer_name}"
        "${WORK_DIR}/fake-runtime.log"
        dcs-adaptive
    RESULT_VARIABLE call_chain_result
    OUTPUT_VARIABLE call_chain_output
    ERROR_VARIABLE call_chain_error)
if(NOT call_chain_result EQUAL 0)
    message(FATAL_ERROR
        "Call chain 'dcs-adaptive' failed (${call_chain_result}):\n"
        "${call_chain_output}\n${call_chain_error}")
endif()

file(GLOB flight_logs "${WORK_DIR}/ofxr-bridge-flight-*.log")
list(LENGTH flight_logs flight_log_count)
if(NOT flight_log_count EQUAL 1)
    message(FATAL_ERROR "Expected one OFXR flight log, found ${flight_log_count}")
endif()
list(GET flight_logs 0 flight_log)
file(READ "${flight_log}" contents)

foreach(expected IN ITEMS
        # Adaptive on at creation, starting in 3X as triple_frame_gen says.
        "op=adaptive_switch result=5 dur_us=0 a=0 b=3 c=0"
        # The ring 3X needs, and the session's shape: 3X with the deeper
        # pipeline the ini asks for (DCS VR Control 0007).
        "op=presenter_transition result=700 dur_us=0 a=3 b=1 c=1"
        # Headroom: 3X -> 2X, then the live switch's own record.
        "op=adaptive_switch result=1 dur_us=0 a=3 b=2 c="
        "op=presenter_transition result=700 dur_us=0 a=2 b=1 c=2"
        # Heavy in 2X: back to 3X.
        "op=presenter_transition result=700 dur_us=0 a=3 b=1 c=2"
        # Status under adaptive control, in each mode.
        "op=latency_status result=13 "
        "op=latency_status result=12 "
        # The display time correction, measured and rebased on a switch.
        "op=display_time_correction result=0 dur_us=0 ")
    string(FIND "${contents}" "${expected}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "The flight log is missing: ${expected}")
    endif()
endforeach()
string(REGEX MATCH "op=adaptive_switch result=[23] dur_us=0 a=2 b=3 c=[0-9]+" upshift "${contents}")
if(upshift STREQUAL "")
    message(FATAL_ERROR "No 2X -> 3X adaptive switch for a slow or late application")
endif()
# DCS Control (0032): without `adaptive_cadence=1` (no key, or 0) adaptive
# cadence never runs: whole-mode 2X/3X as before.
string(REGEX MATCH "op=adaptive_switch result=(8|9|1[0-3]) " cadence "${contents}")
if(NOT cadence STREQUAL "")
    message(FATAL_ERROR "Adaptive cadence ran without adaptive_cadence=1: ${cadence}")
endif()
string(FIND "${contents}" "op=adaptive_throughput result=6 " cadence_status)
if(NOT cadence_status EQUAL -1)
    message(FATAL_ERROR "An adaptive cadence record without adaptive_cadence=1")
endif()
# DCS Control (0048, 0156): the ini has neither `frame_records` nor
# `copy_timers`: none of their records.
file(STRINGS "${flight_log}" unasked REGEX " op=(frame|frame_slot|frame_gpu|frame_hold|copy_gpu) result=")
list(LENGTH unasked unasked_count)
if(NOT unasked_count EQUAL 0)
    list(GET unasked 0 unasked_first)
    message(FATAL_ERROR "frame_records and copy_timers off, yet the log has ${unasked_count} of their records: ${unasked_first}")
endif()
