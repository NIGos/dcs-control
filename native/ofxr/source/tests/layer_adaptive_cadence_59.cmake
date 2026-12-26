# DCS Control (0059): runs one of the call chain's adaptive cadence scenarios
# under `[ofxr] pipelined_deep_hold` (CADENCE_INI beside the layer DLL; MODE
# dcs-cadence-exit, dcs-cadence-jitter or dcs-cadence-stall) and checks its
# flight log. The call chain checks what was shown and when.
#   exit    1X entered and left on missed slots (result=9), the slots its held
#           primes left re-presented at their deadline (407).
#   jitter  no slot missed at 1X (adaptive_throughput result=6's bits 48-63)
#           from its entry until the first record after it is left, and not
#           left on missed slots: every hand-over there came 1.5-3 ms after its
#           slot's wait, which the 2 ms line before 0059 counted missed.
#   stall   the held prime's slots re-presented at their deadline (407), and
#           the held submission timed (slow_step result=7).
#   idle    (DCS Control 0060) the application idle at 1X: the deadline stood
#           down (408); the call chain checks no submission went out from two
#           periods after its last xrEndFrame.
#   (DCS Control 0061: the idle limit is max(two periods, 150 ms); every 408
#   checked, see the end of this file.)
#   reidle  one 408 per idle stretch, the second after 1X was entered again.
#   pause   a 95 ms stall outside xrEndFrame re-presented (407), no 408 for
#           it, and 1X not left on missed slots.
#   close   the session ended at 1X: the teardown's 408 (c=2) within 150 ms.
#   slots   a refresh predicted twice, one skipped, at 2 and at 1X: judged by
#           the call chain alone.
#   kept    a slot past its deadline as the optical flow setting changes: the
#           last real frame (412), no empty submission.
foreach(required_variable IN ITEMS LAYER_DLL CALL_CHAIN CADENCE_INI WORK_DIR MODE)
    if(NOT DEFINED ${required_variable})
        message(FATAL_ERROR "${required_variable} was not provided")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(COPY "${LAYER_DLL}" DESTINATION "${WORK_DIR}")
file(COPY "${CADENCE_INI}" DESTINATION "${WORK_DIR}")
get_filename_component(cadence_ini_name "${CADENCE_INI}" NAME)
file(RENAME "${WORK_DIR}/${cadence_ini_name}" "${WORK_DIR}/ofxr_bridge.ini")

get_filename_component(layer_name "${LAYER_DLL}" NAME)
# DCS Control (0138): the kill switch's test (steady_2x_deadline=0 in its
# ini): the call chain expects the presenter's gap through the held pair.
if(DEFINED EXPECT_TWO_GAP)
    set(ENV{XRFG_TEST_EXPECT_TWO_GAP} 1)
endif()
execute_process(
    COMMAND "${CALL_CHAIN}"
        "${WORK_DIR}/${layer_name}"
        "${WORK_DIR}/fake-runtime.log"
        "${MODE}"
    RESULT_VARIABLE call_chain_result
    OUTPUT_VARIABLE call_chain_output
    ERROR_VARIABLE call_chain_error)
message(STATUS "${call_chain_output}")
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
file(READ "${flight_log}" contents)

set(expected "op=adaptive_switch result=8 dur_us=0 a=2 b=1 c=")
if(MODE STREQUAL "dcs-cadence-exit")
    # DCS Control (0073): left on missed slots (result=9) or on the work
    # (result=10), whichever the controller reaches first. The first held
    # prime gives one 60 ms frame and three or four 16 ms ones behind it (the
    # slots re-presented, 407): where the test application's own frames are
    # already close to the 10 ms period - WARP's queue wait is 5.8-6.5 ms of
    # it on this machine since 2026-11-08 - those are the five samples that
    # put the half-second p90 over 95% of the period (seen: 9922 us, 90 ms
    # after the first prime) before the second prime, 150 ms on, makes the
    # second episode. Both are 0032's exits from 1X, unchanged; what this
    # scenario checks is the exit itself - the told times through it, in the
    # call chain, and the slots re-presented meanwhile.
    # DCS Control (0134): the call chain now gives adaptive cadence the idle
    # machine's work (XRFG_TEST_CADENCE_WORK_US), so the exit is the held
    # primes' missed slots (9) whatever the machine's load; 10 is still taken.
    list(APPEND expected
        "op=presenter_transition result=407 ")
    if(NOT contents MATCHES "op=adaptive_switch result=(9|10) dur_us=0 a=1 b=2 c=")
        message(FATAL_ERROR
            "The flight log is missing: op=adaptive_switch result=9 or 10 dur_us=0 a=1 b=2 c=")
    endif()
elseif(MODE STREQUAL "dcs-cadence-stall")
    list(APPEND expected
        "op=presenter_transition result=407 "
        "op=slow_step result=7 ")
elseif(MODE STREQUAL "dcs-cadence-stall_two")
    # DCS Control (0138): a steady 2X (cadence held at 2, or none): no 1X;
    # the slots of the held pair re-presented at their deadline (412).
    set(expected "op=presenter_transition result=412 ")
    if(DEFINED EXPECT_TWO_GAP)
        set(expected "")
        if(contents MATCHES "op=presenter_transition result=412 ")
            message(FATAL_ERROR "steady_2x_deadline=0 and a slot re-presented at the 2X deadline")
        endif()
    endif()
    if(contents MATCHES "op=adaptive_switch result=8 ")
        message(FATAL_ERROR "The steady 2X scenario entered 1X")
    endif()
elseif(MODE STREQUAL "dcs-cadence-kept_two")
    set(expected "op=presenter_transition result=412 ")
elseif(MODE STREQUAL "dcs-cadence-slots_two")
    set(expected "")
elseif(MODE STREQUAL "dcs-cadence-steady_two")
    # DCS Control (0138): the same without the held pair: no slot
    # re-presented at a deadline, 2X's or 1X's.
    set(expected "")
    foreach(forbidden IN ITEMS "op=presenter_transition result=412 "
            "op=presenter_transition result=407 " "op=adaptive_switch result=8 ")
        string(FIND "${contents}" "${forbidden}" forbidden_at)
        if(NOT forbidden_at EQUAL -1)
            message(FATAL_ERROR "The steady 2X scenario without a stall has: ${forbidden}")
        endif()
    endforeach()
elseif(MODE STREQUAL "dcs-cadence-stall_left")
    # DCS Control (0135): 1X entered and left on the work (result=10), the
    # prime of the frame that decided it held and timed; the call chain
    # checks the presenter's submissions through the hold.
    list(APPEND expected
        "op=adaptive_switch result=10 dur_us=0 a=1 b=2 c="
        "op=slow_step result=7 ")
elseif(MODE STREQUAL "dcs-cadence-idle" OR MODE STREQUAL "dcs-cadence-reidle" OR
       MODE STREQUAL "dcs-cadence-close")
    # DCS Control (0060): the 1X deadline stood down for the idle application.
    list(APPEND expected
        "op=presenter_transition result=408 ")
elseif(MODE STREQUAL "dcs-cadence-pause")
    # DCS Control (0061): R113's 95 ms stall re-presented at the deadline.
    list(APPEND expected
        "op=presenter_transition result=407 ")
endif()
foreach(item IN LISTS expected)
    string(FIND "${contents}" "${item}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "The flight log is missing: ${item}")
    endif()
endforeach()

if(MODE STREQUAL "dcs-cadence-jitter")
    file(STRINGS "${flight_log}" records
        REGEX "op=adaptive_switch result=(8|9|10) |op=adaptive_throughput result=6 ")
    set(in_one FALSE)
    set(left FALSE)
    set(judged 0)
    set(missed 0)
    foreach(record IN LISTS records)
        if(record MATCHES "op=adaptive_switch result=8 ")
            set(in_one TRUE)
        elseif(in_one AND record MATCHES "op=adaptive_switch result=9 ")
            message(FATAL_ERROR "1X was left on missed slots: ${record}")
        elseif(in_one AND record MATCHES "op=adaptive_switch result=10 ")
            set(left TRUE)
        elseif(in_one AND record MATCHES "op=adaptive_throughput result=6 .* c=([0-9]+)$")
            math(EXPR record_missed "${CMAKE_MATCH_1} >> 48")
            math(EXPR missed "${missed} + ${record_missed}")
            math(EXPR judged "${judged} + 1")
            if(left)
                break()
            endif()
        endif()
    endforeach()
    # DCS Control (0073): less the grid points the test application itself
    # skipped (the call chain reports them: its own frame ran over the 10 ms
    # period - WARP's queue wait is 5.8-6.5 ms of it on this machine since
    # 2026-11-08 - and it took the next point). Such a slot has no frame to
    # show and the layer counts it missed, rightly. What 0059 fixed, and
    # this checks, is a frame handed over 1.75-2.75 ms after its slot's wait
    # counted missed: every hand-over would be, a hundred and more a run.
    set(app_skipped 0)
    if(call_chain_output MATCHES "application skipped ([0-9]+)")
        set(app_skipped "${CMAKE_MATCH_1}")
    endif()
    if(judged EQUAL 0 OR missed GREATER app_skipped)
        message(FATAL_ERROR
            "Slots missed at 1X: ${missed} over ${judged} records (expected none beyond the ${app_skipped} the test application skipped)")
    endif()
    message(STATUS "1X: ${missed} slot(s) missed over ${judged} records, ${app_skipped} skipped by the test application")
endif()

# DCS Control (0061): the 408 records - a= us since the application's last
# xrEndFrame activity, c= 0 idle, 1 the session stopping, 2 the teardown.
if(MODE MATCHES "^dcs-cadence-(idle|reidle|pause|close)$")
    file(STRINGS "${flight_log}" stood_down
        REGEX "op=presenter_transition result=408 ")
    set(idle_count 0)
    set(teardown_count 0)
    set(summary "")
    foreach(record IN LISTS stood_down)
        if(NOT record MATCHES " a=([0-9]+) b=[0-9]+ c=([0-9]+)")
            message(FATAL_ERROR "Unreadable 408 record: ${record}")
        endif()
        set(since_us "${CMAKE_MATCH_1}")
        set(cause "${CMAKE_MATCH_2}")
        string(APPEND summary " a=${since_us} c=${cause}")
        if(cause EQUAL 2)
            math(EXPR teardown_count "${teardown_count} + 1")
            # The teardown's: the session closed within the idle limit.
            if(since_us GREATER 150000)
                message(FATAL_ERROR "408 for the teardown ${since_us} us after the last frame")
            endif()
        else()
            math(EXPR idle_count "${idle_count} + 1")
            # Idle: past 150 ms (no sooner: R113's 95 ms stall), within a
            # slot or two of it.
            if(since_us LESS 150000 OR since_us GREATER 180000)
                message(FATAL_ERROR "408 for an idle application ${since_us} us after its last frame (150-180 ms expected)")
            endif()
        endif()
    endforeach()
    # The call chain submits one more frame after the idle and ends the session
    # at once. Where the presenter's next slot begins before the teardown (about
    # 1 ms apart on WARP), the deadline arms again and the teardown records its
    # own 408 (c=2), as in dcs-cadence-close: allowed, as the last record.
    set(trailing_teardown FALSE)
    if(MODE STREQUAL "dcs-cadence-idle")
        set(expected_idle 1)
        set(expected_teardown 0)
        set(trailing_teardown TRUE)
    elseif(MODE STREQUAL "dcs-cadence-reidle")
        # One per idle: the second after 1X was entered again.
        set(expected_idle 2)
        set(expected_teardown 0)
        set(trailing_teardown TRUE)
    elseif(MODE STREQUAL "dcs-cadence-pause")
        # None for the stall; the teardown's at the end (1X kept).
        set(expected_idle 0)
        set(expected_teardown 1)
    else()
        set(expected_idle 0)
        set(expected_teardown 1)
    endif()
    set(teardown_ok FALSE)
    if(teardown_count EQUAL expected_teardown OR
       (trailing_teardown AND teardown_count EQUAL 1 AND summary MATCHES " c=2$"))
        set(teardown_ok TRUE)
    endif()
    if(NOT idle_count EQUAL expected_idle OR NOT teardown_ok)
        message(FATAL_ERROR
            "408 records: ${idle_count} idle (expected ${expected_idle}), ${teardown_count} "
            "teardown (expected ${expected_teardown}):${summary}")
    endif()
    message(STATUS "408 records:${summary}")
    if(MODE STREQUAL "dcs-cadence-pause")
        string(FIND "${contents}" "op=adaptive_switch result=9 " left_late)
        if(NOT left_late EQUAL -1)
            message(FATAL_ERROR "1X was left on missed slots over the 95 ms stall")
        endif()
    endif()
endif()
