# DCS Control (0034): runs the dcs-adaptive call-chain scenario with adaptive
# 2X/3X at the shallow depth starting in 2X (ADAPTIVE_INI beside the layer
# DLL): the application is light, then heavy enough for 3X. The synthetic
# ring's second slot must be made only then, on its own thread, and be in
# before the session switches: the flight log must show it wanted, then
# ready, then the switch to 3X - never 3X first, never a failure. The call
# chain itself checks that both synthetic slots existed when the application
# was first handed 3X's period, that 3X showed the second one, and that real
# frames were shown at the time the application was told.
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
        "Call chain 'dcs-adaptive' (lazy second synthetic slot) failed (${call_chain_result}):\n"
        "${call_chain_output}\n${call_chain_error}")
endif()
message(STATUS "${call_chain_output}")

file(GLOB flight_logs "${WORK_DIR}/ofxr-bridge-flight-*.log")
list(LENGTH flight_logs flight_log_count)
if(NOT flight_log_count EQUAL 1)
    message(FATAL_ERROR "Expected one OFXR flight log, found ${flight_log_count}")
endif()
list(GET flight_logs 0 flight_log)
file(READ "${flight_log}" contents)

# The session's shape at creation: 2X, the shallow depth.
string(FIND "${contents}" "op=presenter_transition result=700 dur_us=0 a=2 b=0 c=0" created)
if(created EQUAL -1)
    message(FATAL_ERROR "The session did not start in 2X at the shallow depth")
endif()
# Wanted for a switch to 3X (b=1), or by a scene change that looked heavy (b=3).
string(REGEX MATCH "op=synthetic_slot result=1 dur_us=0 a=[0-9]+ b=[13] c=0" wanted "${contents}")
if(wanted STREQUAL "")
    message(FATAL_ERROR "The second synthetic slot was never asked for")
endif()
string(FIND "${contents}" "${wanted}" wanted_at)
string(REGEX MATCH "op=synthetic_slot result=2 dur_us=0 a=[0-9]+ b=[0-9]+ c=[1-9][0-9]*" ready "${contents}")
if(ready STREQUAL "")
    message(FATAL_ERROR "The second synthetic slot was never taken into the ring")
endif()
string(FIND "${contents}" "${ready}" ready_at)
string(FIND "${contents}" "op=synthetic_slot result=3 " failed)
if(NOT failed EQUAL -1)
    message(FATAL_ERROR "The second synthetic slot failed")
endif()
# The live switch to 3X (c=2), the shallow depth.
string(FIND "${contents}" "op=presenter_transition result=700 dur_us=0 a=3 b=0 c=2" triple_at)
if(triple_at EQUAL -1)
    message(FATAL_ERROR "No live switch to 3X")
endif()
if(NOT (created LESS wanted_at AND wanted_at LESS ready_at AND ready_at LESS triple_at))
    message(FATAL_ERROR
        "Out of order: created ${created}, wanted ${wanted_at}, ready ${ready_at}, 3X ${triple_at}")
endif()
string(REGEX MATCH "op=adaptive_switch result=[23] dur_us=0 a=2 b=3 c=[0-9]+" upshift "${contents}")
if(upshift STREQUAL "")
    message(FATAL_ERROR "No 2X -> 3X adaptive switch for a slow or late application")
endif()
# DCS Control (0078): this is the shallow depth in 2X's shape with an
# application that turns slow, on a runtime whose xrEndFrame returns at once
# (the fake's): first synthetics go down unwritten, as designed, and the
# lead for a runtime that waits for them must never arm (410) nor step (411).
foreach(forbidden IN ITEMS
        "op=presenter_transition result=410 "
        "op=presenter_transition result=411 ")
    string(FIND "${contents}" "${forbidden}" forbidden_at)
    if(NOT forbidden_at EQUAL -1)
        message(FATAL_ERROR
            "The leader lead acted on a runtime that does not wait: ${forbidden}")
    endif()
endforeach()
message(STATUS "Lazy second synthetic slot: ${wanted} / ${ready}")
