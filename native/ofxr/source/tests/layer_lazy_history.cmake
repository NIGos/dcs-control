# DCS VR Control (0006): runs the d3d11-bridge-fallback call-chain scenario
# (the bridged D3D11 session whose generation falls back to pass-through mid-run,
# with a colour swapchain it enumerates and never names) with logging on, and
# checks from the flight log that
#   - the never-named swapchain waited for a projection use and never took a
#     history ring (they used to be made at enumeration: ~132 MB for DCS's four
#     quad-view swapchains behind Quad Views),
#   - the named one took its history when it armed, once,
#   - its release copies were deferred while generation ran and made at release
#     again around the fall-back;
#   - (0007) the runtime, which is not SteamVR here, was handed a binding
#     queue of the layer's own (session_binding capability bit 16).
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN PIPELINE_INI WORK_DIR)
    if(NOT DEFINED ${required_variable})
        message(FATAL_ERROR "${required_variable} was not provided")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(COPY "${LAYER_DLL}" DESTINATION "${WORK_DIR}")
file(COPY "${PIPELINE_INI}" DESTINATION "${WORK_DIR}")
get_filename_component(pipeline_ini_name "${PIPELINE_INI}" NAME)
file(RENAME "${WORK_DIR}/${pipeline_ini_name}" "${WORK_DIR}/ofxr_bridge.ini")

get_filename_component(layer_name "${LAYER_DLL}" NAME)
execute_process(
    COMMAND "${CALL_CHAIN}"
        "${WORK_DIR}/${layer_name}"
        "${WORK_DIR}/fake-runtime.log"
        d3d11-bridge-fallback
    RESULT_VARIABLE call_chain_result
    OUTPUT_VARIABLE call_chain_output
    ERROR_VARIABLE call_chain_error)
if(NOT call_chain_result EQUAL 0)
    message(FATAL_ERROR
        "Call chain 'd3d11-bridge-fallback' failed (${call_chain_result}):\n"
        "${call_chain_output}\n${call_chain_error}")
endif()

file(GLOB flight_logs "${WORK_DIR}/ofxr-bridge-flight-*.log")
list(LENGTH flight_logs flight_log_count)
if(NOT flight_log_count EQUAL 1)
    message(FATAL_ERROR "Expected one OFXR flight log, found ${flight_log_count}")
endif()
list(GET flight_logs 0 flight_log)
file(READ "${flight_log}" contents)

# DCS VR Control (0007): session_binding a= the binding structure type in its
# low 32 bits and the capabilities above; 16 is the layer's own binding queue.
string(REGEX MATCH "op=session_binding result=2 dur_us=0 a=([0-9]+) " binding "${contents}")
if(binding STREQUAL "")
    message(FATAL_ERROR "No session_binding record")
endif()
math(EXPR own_binding_queue "(${CMAKE_MATCH_1} >> 36) & 1")
if(NOT own_binding_queue EQUAL 1)
    message(FATAL_ERROR "The bridged session did not hand the runtime a queue of the layer's own: ${binding}")
endif()

# The fake runtime's handles: 0x303 the named colour swapchain, 0x30e the
# never-named one.
set(named_handle 771)
set(unused_handle 782)
string(FIND "${contents}" "op=swapchain_eligibility result=17 dur_us=0 a=${unused_handle} " unused_awaiting)
if(unused_awaiting EQUAL -1)
    message(FATAL_ERROR "The never-named swapchain was not left awaiting a projection use")
endif()
string(FIND "${contents}" "op=swapchain_eligibility result=24 dur_us=0 a=${unused_handle} " unused_history)
if(NOT unused_history EQUAL -1)
    message(FATAL_ERROR "The never-named swapchain took a history ring")
endif()
string(REGEX MATCHALL "op=swapchain_eligibility result=24 dur_us=0 a=${named_handle} " named_histories "${contents}")
list(LENGTH named_histories named_history_count)
if(NOT named_history_count EQUAL 1)
    message(FATAL_ERROR "The named swapchain took ${named_history_count} history rings, not one")
endif()
foreach(expected IN ITEMS
        # Deferred once generation ran, copying again for the fall-back, and
        # deferred again once generation came back.
        "op=d3d11_bridge result=7 dur_us=0 a=${named_handle} b=0 c=1"
        "op=d3d11_bridge result=7 dur_us=0 a=${named_handle} b=0 c=0")
    string(FIND "${contents}" "${expected}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "The flight log is missing: ${expected}")
    endif()
endforeach()
string(REGEX MATCHALL "op=d3d11_bridge result=7 dur_us=0 a=${named_handle} b=0 c=1" deferrals "${contents}")
list(LENGTH deferrals deferral_count)
if(deferral_count LESS 2)
    message(FATAL_ERROR "Release copies were deferred ${deferral_count} times, expected again after the fall-back")
endif()
message(STATUS "Lazy history and deferred bridge copies verified")
