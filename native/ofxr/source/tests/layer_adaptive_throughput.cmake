# DCS VR Control (0004): runs dcs-throughput-down or dcs-throughput-gpu with
# `adaptive_frame_gen=1` (ADAPTIVE_INI beside the layer DLL) and checks, from
# the flight log, that adaptive control judged the application's throughput:
#   down  CPU 5 ms and GPU 6 ms per frame at the fake's 10 ms period (with
#         the test's and the layer's overhead, ~10-13 and ~11-15 ms judged),
#         under 85% of two periods: 3X -> 2X on headroom.
#   gpu   CPU 5 ms and GPU 23 ms per frame, GPU over two periods: no downshift.
# Both: the CPU and GPU components are logged (adaptive_throughput), the GPU
# one from the D3D12 queue bracket; synthesis GPU time carries its total in
# dur_us; and 3X off SteamVR steers its release delay on slack (802).
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN ADAPTIVE_INI WORK_DIR CASE)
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
        "dcs-throughput-${CASE}"
    RESULT_VARIABLE call_chain_result
    OUTPUT_VARIABLE call_chain_output
    ERROR_VARIABLE call_chain_error)
if(NOT call_chain_result EQUAL 0)
    message(FATAL_ERROR
        "Call chain 'dcs-throughput-${CASE}' failed (${call_chain_result}):\n"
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

# Both components, with the GPU measured on the application's D3D12 queue
# (source 2 in the tens of c).
string(REGEX MATCH "op=adaptive_throughput result=1 dur_us=0 a=[1-9][0-9]* b=[1-9][0-9]* c=2[12]" components "${contents}")
if(components STREQUAL "")
    message(FATAL_ERROR "No adaptive_throughput record with CPU and GPU measured on the D3D12 queue")
endif()
string(REGEX MATCH "op=adaptive_throughput result=2 dur_us=0 a=[1-9][0-9]* b=[0-9]+ c=[1-9][0-9]*" parts "${contents}")
if(parts STREQUAL "")
    message(FATAL_ERROR "No adaptive_throughput record with the GPU parts and the pipeline latency")
endif()
# Synthesis GPU time in dur_us as well as in b.
string(REGEX MATCH "op=nvidia_gpu_total result=0 dur_us=([0-9]+) a=[0-9]+ b=([0-9]+) " gpu_total "${contents}")
if(gpu_total STREQUAL "" OR NOT CMAKE_MATCH_1 STREQUAL CMAKE_MATCH_2)
    message(FATAL_ERROR "nvidia_gpu_total does not carry the synthesis total in dur_us: '${gpu_total}'")
endif()
# The release delay judged on slack while in 3X.
string(FIND "${contents}" "op=presenter_transition result=802 " slack_found)
if(slack_found EQUAL -1)
    message(FATAL_ERROR "No 3X release delay slack window (802)")
endif()

string(FIND "${contents}" "op=adaptive_switch result=1 dur_us=0 a=3 b=2 " downshift_found)
if(CASE STREQUAL "down")
    if(downshift_found EQUAL -1)
        message(FATAL_ERROR "No 3X -> 2X downshift for an application with throughput headroom")
    endif()
    # What the first version judged: the pipeline latency in 3X. Reported, so
    # a run shows how far it was from the throughput that decided.
    string(REGEX MATCHALL "op=latency_status result=13 [^\n]*\n[^\n]*op=adaptive_throughput result=1 [^\n]*\n[^\n]*op=adaptive_throughput result=2 dur_us=0 a=[0-9]+ b=[0-9]+ c=[0-9]+" triple_status "${contents}")
    message(STATUS "3X status before the switch: ${triple_status}")
else()
    if(NOT downshift_found EQUAL -1)
        message(FATAL_ERROR "Downshifted to 2X with a GPU that cannot hold two periods")
    endif()
endif()
