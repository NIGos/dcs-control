# DCS Control (0146): a frame whose pair was refused as busy, after the lazy
# runtime swapchain was given back. The call chain's d3d11-bridge-busy mode,
# twice: with `[ofxr] reset_prime_private=0` the frame passes through as the
# application's own, which makes the runtime swapchain again on the frame's
# thread (d3d11_bridge result=9 a second time) and resets the continuity;
# with 1 it goes down as a prime on the private swapchains (generation_prepare
# result=23), no runtime swapchain is made again and no continuity reset
# follows. Both runs pass the call chain's own checks: every frame's real
# pixels reach what the runtime is given (a generated frame's current image,
# a pass-through's runtime image).
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN PIPELINE_INI WORK_DIR)
    if(NOT DEFINED ${required_variable})
        message(FATAL_ERROR "${required_variable} was not provided")
    endif()
endforeach()

file(READ "${PIPELINE_INI}" base_ini)
string(FIND "${base_ini}" "lazy_runtime_reclaim_ms=200" reclaim_at)
if(reclaim_at EQUAL -1)
    message(FATAL_ERROR "${PIPELINE_INI} has no lazy_runtime_reclaim_ms=200")
endif()
get_filename_component(layer_name "${LAYER_DLL}" NAME)

function(run_busy_arm arm prime_private out_contents)
    set(arm_dir "${WORK_DIR}/${arm}")
    file(REMOVE_RECURSE "${arm_dir}")
    file(MAKE_DIRECTORY "${arm_dir}")
    file(COPY "${LAYER_DLL}" DESTINATION "${arm_dir}")
    string(REPLACE "lazy_runtime_reclaim_ms=200"
        "lazy_runtime_reclaim_ms=200\nreset_prime_private=${prime_private}"
        arm_ini "${base_ini}")
    file(WRITE "${arm_dir}/ofxr_bridge.ini" "${arm_ini}")
    execute_process(
        COMMAND "${CALL_CHAIN}" "${arm_dir}/${layer_name}" "${arm_dir}/fake-runtime.log"
            d3d11-bridge-busy
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "busy prime (${arm}): call chain failed (${result}):\n${output}\n${error}")
    endif()
    file(GLOB flight_logs "${arm_dir}/ofxr-bridge-flight-*.log")
    list(LENGTH flight_logs flight_log_count)
    if(NOT flight_log_count EQUAL 1)
        message(FATAL_ERROR "busy prime (${arm}): expected one flight log, found ${flight_log_count}")
    endif()
    list(GET flight_logs 0 flight_log)
    file(READ "${flight_log}" contents)
    set(${out_contents} "${contents}" PARENT_SCOPE)
endfunction()

function(count_matches contents pattern out_count)
    string(REGEX MATCHALL "${pattern}" matches "${contents}")
    list(LENGTH matches count)
    set(${out_count} ${count} PARENT_SCOPE)
endfunction()

run_busy_arm(off 0 off_log)
run_busy_arm(on 1 on_log)

# Both: the runtime swapchain was given back before the refused pair. Off:
# the frame passed through for it (generation_prepare result=19, synthesis
# busy); on, it was primed instead (result=23, counted below).
foreach(arm IN ITEMS off on)
    string(FIND "${${arm}_log}" "op=d3d11_bridge result=10 " found)
    if(found EQUAL -1)
        message(FATAL_ERROR "busy prime (${arm}): the runtime swapchain was never given back")
    endif()
endforeach()
string(FIND "${off_log}" "op=generation_prepare result=19 " found)
if(found EQUAL -1)
    message(FATAL_ERROR "busy prime (off): no frame passed through as busy")
endif()

# From the give-back on (the first d3d11_bridge result=10).
foreach(arm IN ITEMS off on)
    string(FIND "${${arm}_log}" "op=d3d11_bridge result=10 " reclaimed_at)
    string(SUBSTRING "${${arm}_log}" ${reclaimed_at} -1 ${arm}_after)
endforeach()
count_matches("${off_after}" "op=d3d11_bridge result=9 " off_creations)
count_matches("${on_after}" "op=d3d11_bridge result=9 " on_creations)
count_matches("${off_after}" "op=continuity_reset result=0 " off_resets)
count_matches("${on_after}" "op=continuity_reset result=0 " on_resets)
count_matches("${on_log}" "op=generation_prepare result=23 " on_primed)
count_matches("${off_log}" "op=generation_prepare result=23 " off_primed)

# Off: the old path, which the on run must not take.
if(off_creations LESS 1)
    message(FATAL_ERROR "busy prime (off): the runtime swapchain was not made again after its give-back: the test no longer reaches the path")
endif()
if(off_resets LESS 1)
    message(FATAL_ERROR "busy prime (off): no continuity reset after the refused pair")
endif()
if(NOT off_primed EQUAL 0)
    message(FATAL_ERROR "busy prime (off): a frame was primed with reset_prime_private=0")
endif()
# On: primed, nothing made again, no reset.
if(NOT on_primed EQUAL 1)
    message(FATAL_ERROR "busy prime (on): ${on_primed} frames primed, expected 1")
endif()
if(NOT on_creations EQUAL 0)
    message(FATAL_ERROR "busy prime (on): the runtime swapchain was made again ${on_creations} times after its give-back")
endif()
if(NOT on_resets EQUAL 0)
    message(FATAL_ERROR "busy prime (on): ${on_resets} continuity resets after the give-back")
endif()

message(STATUS "busy frame primed on the private swapchains: after the give-back, off ${off_creations} creations / ${off_resets} resets, on ${on_creations} / ${on_resets}")
