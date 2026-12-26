# DCS Control (0156): the copy GPU timers (`[diagnostics] copy_timers`). Runs a
# call-chain scenario with TIMERS_INI beside the layer DLL and checks the
# flight log: with COPY_TIMERS=1, op=copy_gpu records with sane fields (a
# known kind, at least one copy, bytes, frame numbers that never go back,
# every kind in REQUIRED_KINDS (comma-separated) present); with COPY_TIMERS=0, none.
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN TIMERS_INI WORK_DIR MODE COPY_TIMERS)
    if(NOT DEFINED ${required_variable})
        message(FATAL_ERROR "${required_variable} was not provided")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(COPY "${LAYER_DLL}" DESTINATION "${WORK_DIR}")
file(COPY "${TIMERS_INI}" DESTINATION "${WORK_DIR}")
get_filename_component(timers_ini_name "${TIMERS_INI}" NAME)
file(RENAME "${WORK_DIR}/${timers_ini_name}" "${WORK_DIR}/ofxr_bridge.ini")

get_filename_component(layer_name "${LAYER_DLL}" NAME)
execute_process(
    COMMAND "${CALL_CHAIN}"
        "${WORK_DIR}/${layer_name}"
        "${WORK_DIR}/fake-runtime.log"
        ${MODE}
    RESULT_VARIABLE call_chain_result
    OUTPUT_VARIABLE call_chain_output
    ERROR_VARIABLE call_chain_error)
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

file(STRINGS "${flight_log}" copy_lines REGEX " op=copy_gpu result=")
list(LENGTH copy_lines copy_count)

if(NOT COPY_TIMERS)
    if(NOT copy_count EQUAL 0)
        message(FATAL_ERROR "copy_timers off, yet the log has ${copy_count} copy_gpu records")
    endif()
    message(STATUS "OFXR copy timers off: none written")
    return()
endif()

if(copy_count LESS 5)
    message(FATAL_ERROR "Expected copy_gpu records, found ${copy_count}")
endif()

set(field_pattern "result=([0-9]+) dur_us=([0-9]+) a=([0-9]+) b=([0-9]+) c=([0-9]+)")
# 2^40: c holds the frame number below it, the untimed copies above.
set(frame_span 1099511627776)
set(previous_frame 0)
set(kinds_seen "")
foreach(line IN LISTS copy_lines)
    if(NOT line MATCHES "${field_pattern}")
        message(FATAL_ERROR "Malformed copy_gpu record: ${line}")
    endif()
    set(kind ${CMAKE_MATCH_1})
    set(duration_us ${CMAKE_MATCH_2})
    set(copies ${CMAKE_MATCH_3})
    set(bytes ${CMAKE_MATCH_4})
    set(packed ${CMAKE_MATCH_5})
    if(kind GREATER 6)
        message(FATAL_ERROR "Unknown copy kind: ${line}")
    endif()
    # A record is written for timed copies or for untimed ones.
    math(EXPR missed "${packed} / ${frame_span}")
    math(EXPR frame "${packed} % ${frame_span}")
    if(copies EQUAL 0 AND missed EQUAL 0)
        message(FATAL_ERROR "copy_gpu record without copies: ${line}")
    endif()
    if(copies GREATER 0 AND bytes EQUAL 0)
        message(FATAL_ERROR "copy_gpu record without bytes: ${line}")
    endif()
    if(duration_us GREATER 1000000)
        message(FATAL_ERROR "copy_gpu time out of reason: ${line}")
    endif()
    if(frame LESS 1 OR frame LESS previous_frame)
        message(FATAL_ERROR "copy_gpu frame number went back: ${line}")
    endif()
    set(previous_frame ${frame})
    list(APPEND kinds_seen ${kind})
endforeach()
list(REMOVE_DUPLICATES kinds_seen)
# Comma-separated: a ';' would split the add_test argument.
string(REPLACE "," ";" required_kinds "${REQUIRED_KINDS}")
foreach(kind IN LISTS required_kinds)
    if(NOT kind IN_LIST kinds_seen)
        message(FATAL_ERROR "No copy_gpu record of kind ${kind} (seen: ${kinds_seen})")
    endif()
endforeach()
message(STATUS "OFXR copy timers: ${copy_count} copy_gpu records, kinds ${kinds_seen}")
