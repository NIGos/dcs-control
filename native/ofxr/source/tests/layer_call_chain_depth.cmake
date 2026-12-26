# Runs one call-chain scenario at the pipeline depth PIPELINE_INI sets. The
# layer reads `deep_pipeline` from the ofxr_bridge.ini beside its DLL, and the
# shipped ini turns it on, so the other depth runs from a scratch directory
# with an ini of its own.
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN PIPELINE_INI WORK_DIR MODE)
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

# With QUEUE_LAYER_DLL, the bridge's Vulkan queue layer is put in the test
# process's layer chain through the loader's explicit-layer path, and the
# call chain checks that it loaded.
if(DEFINED QUEUE_LAYER_DLL)
    file(COPY "${QUEUE_LAYER_DLL}" DESTINATION "${WORK_DIR}")
    get_filename_component(queue_layer_name "${QUEUE_LAYER_DLL}" NAME)
    file(TO_NATIVE_PATH "${WORK_DIR}/${queue_layer_name}" queue_layer_native)
    string(REPLACE "\\" "\\\\" queue_layer_json "${queue_layer_native}")
    file(WRITE "${WORK_DIR}/VK_LAYER_OFXR_queue_serialize.json"
"{
  \"file_format_version\": \"1.2.0\",
  \"layer\": {
    \"name\": \"VK_LAYER_OFXR_queue_serialize\",
    \"type\": \"GLOBAL\",
    \"library_path\": \"${queue_layer_json}\",
    \"api_version\": \"1.3.296\",
    \"implementation_version\": \"1\",
    \"description\": \"OFXR queue layer under test\",
    \"functions\": {
      \"vkNegotiateLoaderLayerInterfaceVersion\": \"OFXR_vkNegotiateLoaderLayerInterfaceVersion\",
      \"vkGetInstanceProcAddr\": \"OFXR_vkGetInstanceProcAddr\",
      \"vkGetDeviceProcAddr\": \"OFXR_vkGetDeviceProcAddr\"
    }
  }
}
")
    file(TO_NATIVE_PATH "${WORK_DIR}" work_dir_native)
    set(ENV{VK_LAYER_PATH} "${work_dir_native}")
    set(ENV{VK_INSTANCE_LAYERS} "VK_LAYER_OFXR_queue_serialize")
    set(ENV{OFXR_TEST_EXPECT_QUEUE_LAYER} "1")
endif()

get_filename_component(layer_name "${LAYER_DLL}" NAME)
set(mode_arguments "${MODE}")
if(MODE STREQUAL "default")
    set(mode_arguments "")
endif()
execute_process(
    COMMAND "${CALL_CHAIN}"
        "${WORK_DIR}/${layer_name}"
        "${WORK_DIR}/fake-runtime.log"
        ${mode_arguments}
    RESULT_VARIABLE call_chain_result
    OUTPUT_VARIABLE call_chain_output
    ERROR_VARIABLE call_chain_error)
if(NOT call_chain_result EQUAL 0)
    message(FATAL_ERROR
        "Call chain '${MODE}' at the other pipeline depth failed (${call_chain_result}):\n"
        "${call_chain_output}\n${call_chain_error}")
endif()

# DCS Control (0029): with EXPECT_FLIGHT, the flight log (logging_enabled=1 in
# PIPELINE_INI) must hold that text EXPECT_FLIGHT_COUNT times (at least once
# without a count).
if(DEFINED EXPECT_FLIGHT)
    file(GLOB flight_logs "${WORK_DIR}/ofxr-bridge-flight-*.log")
    list(LENGTH flight_logs flight_log_count)
    if(NOT flight_log_count EQUAL 1)
        message(FATAL_ERROR "Expected one OFXR flight log, found ${flight_log_count}")
    endif()
    list(GET flight_logs 0 flight_log)
    file(STRINGS "${flight_log}" expected_lines REGEX "${EXPECT_FLIGHT}")
    list(LENGTH expected_lines expected_count)
    if(DEFINED EXPECT_FLIGHT_COUNT)
        if(NOT expected_count EQUAL EXPECT_FLIGHT_COUNT)
            message(FATAL_ERROR
                "Flight log: '${EXPECT_FLIGHT}' ${expected_count} times, expected ${EXPECT_FLIGHT_COUNT}:\n"
                "${expected_lines}")
        endif()
    elseif(expected_count EQUAL 0)
        message(FATAL_ERROR "Flight log: no '${EXPECT_FLIGHT}'")
    endif()
    message(STATUS "Flight log: '${EXPECT_FLIGHT}' ${expected_count} times")
    message(STATUS "${call_chain_output}")
endif()
