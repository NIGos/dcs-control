# DCS Control (0284): the stall note through the real layer (GitHub #86). The
# call chain's "dcs-release-offset" (fixed 2X, the presenter on its thread)
# with two frames of 60 ms among 12 ms ones: the log holds a stall_note
# result=1 for them, waiting (the simulated render sleeps), a sample that
# shows the thread asleep with the presenter's state beside it, and the totals.
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN BASE_INI WORK_DIR)
    if(NOT DEFINED ${required_variable})
        message(FATAL_ERROR "${required_variable} was not provided")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(COPY "${LAYER_DLL}" DESTINATION "${WORK_DIR}")
file(READ "${BASE_INI}" ini_text)
string(REPLACE "logging_enabled=0" "logging_enabled=1" ini_text "${ini_text}")
file(WRITE "${WORK_DIR}/ofxr_bridge.ini" "${ini_text}")
set(ENV{XRFG_TEST_RELEASE_OFFSET_SHAPE} "12000:120/60000:2/12000:120")
get_filename_component(layer_name "${LAYER_DLL}" NAME)
execute_process(
    COMMAND "${CALL_CHAIN}" "${WORK_DIR}/${layer_name}" "${WORK_DIR}/fake-runtime.log"
        dcs-release-offset
    RESULT_VARIABLE call_chain_result
    OUTPUT_VARIABLE call_chain_output
    ERROR_VARIABLE call_chain_error)
if(NOT call_chain_result EQUAL 0)
    message(FATAL_ERROR "Call chain failed (${call_chain_result}):\n${call_chain_output}\n${call_chain_error}")
endif()
file(GLOB flight_logs "${WORK_DIR}/ofxr-bridge-flight-*.log")
file(STRINGS ${flight_logs} notes REGEX " op=stall_note ")
set(long_frames 0)
set(asleep 0)
set(totals 0)
foreach(line IN LISTS notes)
    if(NOT line MATCHES "result=([1289]) dur_us=([0-9]+) a=([0-9]+) b=([0-9]+) c=([0-9]+)")
        message(FATAL_ERROR "Malformed stall_note record: ${line}")
    endif()
    set(kind ${CMAKE_MATCH_1})
    set(duration ${CMAKE_MATCH_2})
    set(a ${CMAKE_MATCH_3})
    if(kind EQUAL 1 AND duration GREATER 58000)
        math(EXPR ran "${a} & 0xFFFFFFFF")
        math(EXPR most "${duration} / 2")
        if(ran LESS most)
            math(EXPR long_frames "${long_frames} + 1")
        endif()
    elseif(kind EQUAL 2)
        math(EXPR state "${a} & 0xFF")
        math(EXPR presenter "(${a} >> 32) & 0xFF")
        if(state EQUAL 5 AND presenter GREATER 0)
            math(EXPR asleep "${asleep} + 1")
        endif()
    elseif(kind EQUAL 9)
        math(EXPR totals "${totals} + (${a} & 0xFFFFFFFF)")
    endif()
endforeach()
if(long_frames LESS 2 OR asleep LESS 2 OR totals LESS 240)
    message(FATAL_ERROR "Long frames ${long_frames} of 2, samples asleep ${asleep}, frames counted ${totals} of 242 or more:\n${notes}")
endif()
# DCS Control (0285): the watcher ends with the session, and with an instance
# destroyed while its session lives: the layer leaves the process both times.
set(ENV{XRFG_TEST_RELEASE_OFFSET_SHAPE} "12000:60")
set(ENV{XRFG_TEST_LAYER_UNLOADS} "1")
foreach(ends IN ITEMS session instance)
    if(ends STREQUAL "instance")
        set(ENV{XRFG_TEST_INSTANCE_ENDS_SESSION} "1")
    endif()
    execute_process(
        COMMAND "${CALL_CHAIN}" "${WORK_DIR}/${layer_name}" "${WORK_DIR}/fake-runtime-${ends}.log"
            dcs-release-offset
        RESULT_VARIABLE call_chain_result
        OUTPUT_VARIABLE call_chain_output
        ERROR_VARIABLE call_chain_error)
    if(NOT call_chain_result EQUAL 0)
        message(FATAL_ERROR
            "Ended by its ${ends} (${call_chain_result}):\n${call_chain_output}\n${call_chain_error}")
    endif()
endforeach()
message(STATUS "OFXR stall note: ${long_frames} long frames, ${asleep} samples asleep, ${totals} frames")
