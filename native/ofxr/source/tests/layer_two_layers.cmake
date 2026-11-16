# Foveated frame generation: the two-layer shape through the call chain's
# scenarios (tests/layer_call_chain.cpp, "two:<scenario>"): the application
# submits a periphery layer and a focus layer per frame, each on one swapchain
# of two slices, the focus field of view moving every frame, as Quad Views'
# two-layer mode does. BASE_INI is the scenario's own ini; this script adds
# `foveated_layers=1` (TWO=1) and turns the flight log on, plus EXTRA_KEYS
# ("key=value;key=value") under [ofxr].
#   TWO=1: the scenario's own verdict, the fake runtime's two-layer checks
#   (every xrEndFrame: two projection layers in the application's order with
#   their flags, both layers of one kind and slot, the focus field of view the
#   frame's own, in "two:dcs" the focus synthetic's alpha), and in the flight
#   log " op=foveated_mode result=1 " (active) and never " result=2 ".
#   TWO=0: the composed twin: the same scenario, ini and keys, one layer, no
#   foveated key, for the scenarios the suite does not already run that way.
# SINGLE_SLOW_MS (bugfix round, review finding 3 on 0080): the runtime takes
# that long per private swapchain, and the application's first frame after
# the one that started the arming names its first swapchain alone
# (XRFG_TEST_TWO_LAYER_SINGLE); the call chain fails if a swapchain is armed
# twice.
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN BASE_INI WORK_DIR MODE TWO)
    if(NOT DEFINED ${required_variable})
        message(FATAL_ERROR "${required_variable} was not provided")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(COPY "${LAYER_DLL}" DESTINATION "${WORK_DIR}")
file(READ "${BASE_INI}" ini_text)
set(added "")
if(TWO)
    string(APPEND added "foveated_layers=1\n")
endif()
if(DEFINED EXTRA_KEYS)
    foreach(extra_key IN LISTS EXTRA_KEYS)
        string(APPEND added "${extra_key}\n")
    endforeach()
endif()
string(REPLACE "[ofxr]" "[ofxr]\n${added}" ini_text "${ini_text}")
string(REPLACE "logging_enabled=0" "logging_enabled=1" ini_text "${ini_text}")
file(WRITE "${WORK_DIR}/ofxr_bridge.ini" "${ini_text}")

if(TWO)
    set(scenario "two:${MODE}")
else()
    set(scenario "${MODE}")
endif()
if(DEFINED SINGLE_SLOW_MS)
    set(ENV{XRFG_TEST_TWO_LAYER_SINGLE} "1")
    set(ENV{XRFG_TEST_SLOW_PRIVATE_CREATE_MS} "${SINGLE_SLOW_MS}")
endif()
get_filename_component(layer_name "${LAYER_DLL}" NAME)
execute_process(
    COMMAND "${CALL_CHAIN}"
        "${WORK_DIR}/${layer_name}"
        "${WORK_DIR}/fake-runtime.log"
        ${scenario}
    RESULT_VARIABLE call_chain_result
    OUTPUT_VARIABLE call_chain_output
    ERROR_VARIABLE call_chain_error)
if(NOT call_chain_result EQUAL 0)
    message(FATAL_ERROR
        "Call chain '${scenario}' failed (${call_chain_result}):\n"
        "${call_chain_output}\n${call_chain_error}")
endif()
message(STATUS "${call_chain_output}")

file(GLOB flight_logs "${WORK_DIR}/ofxr-bridge-flight-*.log")
list(LENGTH flight_logs flight_log_count)
if(NOT flight_log_count EQUAL 1)
    message(FATAL_ERROR "Expected one OFXR flight log, found ${flight_log_count}")
endif()
list(GET flight_logs 0 flight_log)
file(STRINGS "${flight_log}" mode_lines REGEX " op=foveated_mode result=")
set(active 0)
set(not_applied 0)
foreach(line IN LISTS mode_lines)
    if(line MATCHES " op=foveated_mode result=1 ")
        math(EXPR active "${active} + 1")
    else()
        math(EXPR not_applied "${not_applied} + 1")
    endif()
endforeach()
if(TWO)
    if(active LESS 1 OR NOT not_applied EQUAL 0)
        message(FATAL_ERROR
            "foveated mode: ${active} 'active' and ${not_applied} 'not applied' records "
            "(one or more active, none not applied expected): ${mode_lines}")
    endif()
elseif(NOT active EQUAL 0 OR NOT not_applied EQUAL 0)
    message(FATAL_ERROR "foveated_mode records without the key: ${mode_lines}")
endif()
message(STATUS "Two layers '${scenario}': foveated mode active ${active}, not applied ${not_applied}")
