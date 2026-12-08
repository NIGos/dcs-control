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

# DCS Control (0213): RESIDENT_FAIL=<n> (with EXPECT_VRAM_LEVERS): the layer's
# next n make-residents fail (XRFG_TEST_LAZY_RESIDENT_FAIL, tests only).
if(DEFINED RESIDENT_FAIL)
    set(ENV{XRFG_TEST_LAZY_RESIDENT_FAIL} "${RESIDENT_FAIL}")
else()
    unset(ENV{XRFG_TEST_LAZY_RESIDENT_FAIL})
endif()
# DCS Control (0213): IMPLICIT_DESTROY=ON: the call chain leaves the named
# swapchain to xrDestroySession (XRFG_TEST_IMPLICIT_SWAPCHAIN_DESTROY).
if(IMPLICIT_DESTROY)
    set(ENV{XRFG_TEST_IMPLICIT_SWAPCHAIN_DESTROY} "1")
else()
    unset(ENV{XRFG_TEST_IMPLICIT_SWAPCHAIN_DESTROY})
endif()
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
# never-named one. DCS VR Control (0008): with lazy runtime swapchains (the
# default) the application is given the layer's own handles instead; the
# d3d11_bridge result=8 record maps each (a) to the runtime swapchain made to
# learn its shape (c).
set(named_handle 771)
set(unused_handle 782)
set(lazy OFF)
string(REGEX MATCH "op=d3d11_bridge result=8 dur_us=0 a=([0-9]+) b=[0-9]+ c=771" named_lazy "${contents}")
if(named_lazy)
    set(lazy ON)
    set(named_handle ${CMAKE_MATCH_1})
    string(REGEX MATCH "op=d3d11_bridge result=8 dur_us=0 a=([0-9]+) b=[0-9]+ c=782" unused_lazy "${contents}")
    if(NOT unused_lazy)
        message(FATAL_ERROR "The named swapchain is lazy and the never-named one is not")
    endif()
    set(unused_handle ${CMAKE_MATCH_1})
endif()
if(DEFINED EXPECT_LAZY AND NOT EXPECT_LAZY STREQUAL lazy)
    message(FATAL_ERROR "Lazy runtime swapchains: expected ${EXPECT_LAZY}, found ${lazy}")
endif()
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
# DCS VR Control (0008): the layer enabled the fake runtime's visibility mask
# and fetched a 16-triangle visible mesh for each view of the session.
foreach(expected IN ITEMS
        "op=visibility_mask result=1 dur_us=0 a=1 "
        "op=visibility_mask result=2 dur_us=0 a=0 b=16 "
        "op=visibility_mask result=2 dur_us=0 a=1 b=16 ")
    string(FIND "${contents}" "${expected}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "The flight log is missing: ${expected}")
    endif()
endforeach()
# DCS Control (0180-0182): with EXPECT_VRAM_LEVERS (the vram-levers ini:
# lazy_runtime_evict_ms=100, residency_priority=1, [diagnostics]
# vram_registry=1 every second) the named swapchain's runtime swapchain is
# Evicted when unused instead of given back, and made resident again when the
# fall-back names it (the call chain's pixel checks prove the copies into it
# landed), the registry counted every runtime swapchain by category and wrote
# its summaries; without it (every other run of this script) none of those
# records exists: the keys are off by default.
if(EXPECT_VRAM_LEVERS)
    if(NOT lazy)
        message(FATAL_ERROR "The vram-levers run needs lazy runtime swapchains")
    endif()
    string(REGEX MATCHALL "op=d3d11_bridge result=9 dur_us=0 a=${named_handle} " made "${contents}")
    list(LENGTH made made_count)
    string(REGEX MATCHALL "op=d3d11_bridge result=10 dur_us=0 a=${named_handle} " reclaimed "${contents}")
    list(LENGTH reclaimed reclaimed_count)
    string(REGEX MATCHALL "op=d3d11_bridge result=16 dur_us=0 a=${named_handle} b=[0-9]+ " evicted "${contents}")
    list(LENGTH evicted evicted_count)
    string(REGEX MATCHALL "op=d3d11_bridge result=17 dur_us=[0-9]+ a=${named_handle} b=[0-9]+ " resident "${contents}")
    list(LENGTH resident resident_count)
    # DCS Control (0213): every runtime swapchain the registry counted was
    # given back by the end, those the session still had at xrDestroySession
    # included (before, they stayed live in the registry).
    string(REGEX MATCHALL "op=vram_status result=20 " registry_made "${contents}")
    list(LENGTH registry_made registry_made_count)
    string(REGEX MATCHALL "op=vram_status result=21 " registry_gone "${contents}")
    list(LENGTH registry_gone registry_gone_count)
    if(NOT registry_made_count EQUAL registry_gone_count)
        message(FATAL_ERROR "The registry counted ${registry_made_count} swapchains made and ${registry_gone_count} given back: some stayed live after xrDestroySession")
    endif()
    if(DEFINED RESIDENT_FAIL)
        # DCS Control (0213): the make-resident fails (every attempt the
        # test lets fail): logged once, never tried again on that runtime
        # swapchain (before: every frame, each with a 2 s wait); it is given
        # back and the next frame naming it makes a new one.
        string(REGEX MATCHALL "op=d3d11_bridge result=18 dur_us=0 a=${named_handle} " failed "${contents}")
        list(LENGTH failed failed_count)
        if(NOT failed_count EQUAL 1)
            message(FATAL_ERROR "Expected one failed make-resident (record 18), found ${failed_count}")
        endif()
        string(FIND "${contents}" "op=d3d11_bridge result=18 dur_us=0 a=${named_handle} " failed_at)
        string(SUBSTRING "${contents}" ${failed_at} -1 after_failure)
        string(FIND "${after_failure}" "op=d3d11_bridge result=10 dur_us=0 a=${named_handle} " given_back)
        string(FIND "${after_failure}" "op=d3d11_bridge result=9 dur_us=0 a=${named_handle} " made_again)
        if(given_back EQUAL -1 OR made_again EQUAL -1 OR made_again LESS given_back)
            message(FATAL_ERROR "After the failed make-resident the runtime swapchain was not given back and made again (given back at ${given_back}, made at ${made_again})")
        endif()
        message(STATUS "Failed make-resident verified: one record 18, given back, made again; registry ${registry_made_count} made, ${registry_gone_count} given back")
        return()
    endif()
    if(NOT made_count EQUAL 1 OR NOT reclaimed_count EQUAL 0)
        message(FATAL_ERROR "With eviction the runtime swapchain is made once and never given back: made ${made_count}, given back ${reclaimed_count}")
    endif()
    if(evicted_count LESS 1 OR resident_count LESS 1)
        message(FATAL_ERROR "Expected an eviction and a make-resident: ${evicted_count} evicted, ${resident_count} made resident")
    endif()
    foreach(unexpected IN ITEMS "op=d3d11_bridge result=18 " "op=d3d11_bridge result=11 " "op=d3d11_bridge result=12 ")
        string(FIND "${contents}" "${unexpected}" found)
        if(NOT found EQUAL -1)
            message(FATAL_ERROR "Unexpected record: ${unexpected}")
        endif()
    endforeach()
    # Registry: a= category | role << 8 | images << 16; the lazy runtime
    # swapchain (4) and both rings (2 current, 3 synthetic) with their bytes.
    foreach(category IN ITEMS 2 3 4)
        set(category_found OFF)
        string(REGEX MATCHALL "op=vram_status result=20 dur_us=[0-9]+ a=([0-9]+) b=([0-9]+) " creations "${contents}")
        foreach(creation IN LISTS creations)
            string(REGEX MATCH "a=([0-9]+) b=([0-9]+)" fields "${creation}")
            math(EXPR creation_category "${CMAKE_MATCH_1} & 255")
            math(EXPR creation_images "(${CMAKE_MATCH_1} >> 16) & 65535")
            if(creation_category EQUAL category AND creation_images GREATER 0 AND CMAKE_MATCH_2 GREATER 0)
                set(category_found ON)
            endif()
        endforeach()
        if(NOT category_found)
            message(FATAL_ERROR "The registry has no runtime swapchain of category ${category} with images and bytes")
        endif()
    endforeach()
    foreach(expected IN ITEMS "op=vram_status result=21 " "op=vram_status result=22 " "op=vram_status result=23 "
            "op=vram_status result=24 " "op=vram_status result=25 ")
        string(FIND "${contents}" "${expected}" found)
        if(found EQUAL -1)
            message(FATAL_ERROR "The flight log is missing: ${expected}")
        endif()
    endforeach()
    message(STATUS "VRAM levers verified: ${evicted_count} evicted, ${resident_count} made resident, registry records present")
    return()
endif()
foreach(unexpected IN ITEMS "op=d3d11_bridge result=16 " "op=d3d11_bridge result=17 " "op=d3d11_bridge result=18 "
        "op=vram_status result=20 " "op=vram_status result=22 " "op=vram_status result=23 " "op=vram_status result=25 ")
    string(FIND "${contents}" "${unexpected}" found)
    if(NOT found EQUAL -1)
        message(FATAL_ERROR "A record of a key that is off: ${unexpected}")
    endif()
endforeach()
if(lazy)
    # DCS VR Control (0008): the named swapchain got a runtime swapchain for
    # the frames that went down as the application's own (the arming frame,
    # the fall-back), gave it back once generation ran with none of them
    # (reclaim after 200 ms in this ini), made it again when needed, and
    # never needed one made at a submission rather than at the application's
    # xrEndFrame; the never-named one never got any.
    string(REGEX MATCHALL "op=d3d11_bridge result=9 dur_us=0 a=${named_handle} " made "${contents}")
    list(LENGTH made made_count)
    string(REGEX MATCHALL "op=d3d11_bridge result=10 dur_us=0 a=${named_handle} " reclaimed "${contents}")
    list(LENGTH reclaimed reclaimed_count)
    # Made for the arming frame, given back while generation ran (a 300 ms
    # stretch before the fall-back), made again for the fall-back, given
    # back again after it.
    if(made_count LESS 2)
        message(FATAL_ERROR "The runtime swapchain was made ${made_count} times, expected again for the fall-back")
    endif()
    if(reclaimed_count LESS 2)
        message(FATAL_ERROR "The runtime swapchain was given back ${reclaimed_count} times, expected twice")
    endif()
    string(FIND "${contents}" "op=d3d11_bridge result=9 dur_us=0 a=${unused_handle} " unused_made)
    if(NOT unused_made EQUAL -1)
        message(FATAL_ERROR "The never-named swapchain got a runtime swapchain")
    endif()
    foreach(unexpected IN ITEMS "op=d3d11_bridge result=11 " "op=d3d11_bridge result=12 " "op=d3d11_bridge result=14 " "op=d3d11_bridge result=7 ")
        string(FIND "${contents}" "${unexpected}" found)
        if(NOT found EQUAL -1)
            message(FATAL_ERROR "Unexpected record: ${unexpected}")
        endif()
    endforeach()
    # DCS VR Control (0008): and its history read the shared textures in place.
    string(FIND "${contents}" "op=d3d11_bridge result=13 dur_us=0 a=${named_handle} " in_place)
    if(in_place EQUAL -1)
        message(FATAL_ERROR "The lazy swapchain's history did not read the shared textures in place")
    endif()
    message(STATUS "Lazy history and lazy runtime swapchains verified: ${made_count} made, ${reclaimed_count} given back")
    return()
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
