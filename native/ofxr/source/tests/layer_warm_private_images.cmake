# Start-up stall (round 5): `[ofxr] warm_private_images`. Runs the call-chain
# scenario MODE (dcs-async-arm with async_arm=0: generation armed on the frame
# path while the fake runtime takes 80 ms per private swapchain, so frames
# pass through and prime on the application's thread before the presenter
# starts) with WARM_INI beside the layer DLL. The scenario checks what reached
# the fake runtime itself (every frame accepted, its own counts); this the
# flight log.
#   EXPECT=1 (warm_private_images=1): at least one slow_step 9 record, each
#   with layers added (b) and images released (c), b <= 8.
#   EXPECT=0 (key off or missing): no slow_step 9 record.
# Both (logging on): the synthesizer's initialisation steps are recorded
# (slow_step 12, steps 1..7 for each synthesizer).
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN WARM_INI WORK_DIR MODE EXPECT)
    if(NOT DEFINED ${required_variable})
        message(FATAL_ERROR "${required_variable} was not provided")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(COPY "${LAYER_DLL}" DESTINATION "${WORK_DIR}")
file(COPY "${WARM_INI}" DESTINATION "${WORK_DIR}")
get_filename_component(warm_ini_name "${WARM_INI}" NAME)
file(RENAME "${WORK_DIR}/${warm_ini_name}" "${WORK_DIR}/ofxr_bridge.ini")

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
message(STATUS "${call_chain_output}")

file(GLOB flight_logs "${WORK_DIR}/ofxr-bridge-flight-*.log")
list(LENGTH flight_logs flight_log_count)
if(NOT flight_log_count EQUAL 1)
    message(FATAL_ERROR "Expected one OFXR flight log, found ${flight_log_count}")
endif()
list(GET flight_logs 0 flight_log)

set(field_pattern "result=(-?[0-9]+) dur_us=([0-9]+) a=([0-9]+) b=([0-9]+) c=([0-9]+)")
file(STRINGS "${flight_log}" step_lines REGEX " op=slow_step result=")
set(warm_records 0)
set(warm_layers 0)
set(warm_images 0)
set(init_steps 0)
set(slow_calls 0)
foreach(line IN LISTS step_lines)
    if(NOT line MATCHES "${field_pattern}")
        message(FATAL_ERROR "Malformed slow_step record: ${line}")
    endif()
    set(step_result "${CMAKE_MATCH_1}")
    set(step_b "${CMAKE_MATCH_4}")
    set(step_c "${CMAKE_MATCH_5}")
    if(step_result EQUAL 9)
        math(EXPR warm_records "${warm_records} + 1")
        math(EXPR warm_layers "${warm_layers} + ${step_b}")
        math(EXPR warm_images "${warm_images} + ${step_c}")
        if(step_b LESS 1 OR step_b GREATER 8 OR step_c LESS 1)
            message(FATAL_ERROR "slow_step 9 with ${step_b} layers and ${step_c} images: ${line}")
        endif()
    elseif(step_result EQUAL 10)
        math(EXPR slow_calls "${slow_calls} + 1")
    elseif(step_result EQUAL 12)
        math(EXPR init_steps "${init_steps} + 1")
        if(step_b LESS 1 OR step_b GREATER 7)
            message(FATAL_ERROR "slow_step 12 names step ${step_b}: ${line}")
        endif()
    endif()
endforeach()

if(EXPECT)
    if(warm_records LESS 1)
        message(FATAL_ERROR "warm_private_images=1: no slow_step 9 record (no frame took private images with it)")
    endif()
else()
    if(NOT warm_records EQUAL 0)
        message(FATAL_ERROR "warm_private_images off: ${warm_records} slow_step 9 records")
    endif()
endif()
if(init_steps LESS 7)
    message(FATAL_ERROR "Only ${init_steps} slow_step 12 records (7 per synthesizer expected)")
endif()
message(STATUS
    "OFXR warm private images verified (warm_private_images=${EXPECT}): ${warm_records} frames took "
    "${warm_images} images in ${warm_layers} layers; ${init_steps} initialisation steps and "
    "${slow_calls} runtime xrEndFrame calls of 4 ms or more recorded")
