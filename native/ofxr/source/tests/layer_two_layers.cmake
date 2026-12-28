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
# ROLES=1 (DCS Control 0089): the application's first frame has a focus layer
# with an unfilled, wide field of view (XRFG_TEST_TWO_LAYER_UNFILLED_FOCUS).
# Judged on the flight log's " op=foveated_mode result=3 " records: one per
# swapchain, the periphery role (b bit 0) on the 4x4 swapchain and not on the
# 8x8 focus swapchain, and the frame seen (b bit 8 on one of them at least).
# OPAQUE=1 (DCS Control 0094, with ROLES): the focus layer is opaque and cut to
# a rectangle (XRFG_TEST_TWO_LAYER_OPAQUE_FOCUS), as Quad Views' opaque focus
# submits it; the same judgement, and every role record says the layer order
# decided (b bit 9).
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
if(TWO AND NOT DEFINED FLAT) # DCS Control (0277): FLAT=1, two layers without the foveated key
    string(APPEND added "foveated_layers=1\n")
    # DCS Control (0099): COMPOSED=1, the foveated single layer
    # (`foveated_single_layer=1`, XRFG_TEST_TWO_LAYER_COMPOSED: the fake
    # runtime checks the one composed layer); otherwise the two layers as
    # before (the key's default is on, so the cases set it off).
    if(DEFINED COMPOSED)
        string(APPEND added "foveated_single_layer=1\n")
    else()
        string(APPEND added "foveated_single_layer=0\n")
    endif()
endif()
if(DEFINED EXTRA_KEYS)
    string(REPLACE "," ";" EXTRA_KEYS "${EXTRA_KEYS}") # or separated by commas (0258)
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
if(DEFINED ROLES)
    set(ENV{XRFG_TEST_TWO_LAYER_UNFILLED_FOCUS} "1")
endif()
if(DEFINED OPAQUE)
    set(ENV{XRFG_TEST_TWO_LAYER_OPAQUE_FOCUS} "1")
endif()
if(DEFINED COMPOSED)
    set(ENV{XRFG_TEST_TWO_LAYER_COMPOSED} "1")
endif()
# DCS Control (0101): REFUSALS=<n>, the layer refuses compositions 10 to
# 10 + n - 1 as a timed-out slot wait (XRFG_TEST_FOVEATED_COMPOSE_REFUSALS).
if(DEFINED REFUSALS)
    set(ENV{XRFG_TEST_FOVEATED_COMPOSE_REFUSALS} "${REFUSALS}")
endif()
# DCS Control (0279): WAIT_TIMEOUTS=<n>, the runtime does not give the composed
# image at waits 10 to 10 + n - 1 (XRFG_TEST_COMPOSED_WAIT_TIMEOUTS).
if(DEFINED WAIT_TIMEOUTS)
    set(ENV{XRFG_TEST_COMPOSED_WAIT_TIMEOUTS} "${WAIT_TIMEOUTS}")
endif()
# LARGEST=<px>, the runtime recommends 16x16 and refuses a composed swapchain
# wider than this (XRFG_TEST_COMPOSED_LARGEST): the larger one asked for by
# foveated_single_layer_scale is refused once, the recommended size is made.
if(DEFINED LARGEST)
    set(ENV{XRFG_TEST_COMPOSED_LARGEST} "${LARGEST}")
endif()
# DCS Control (0286): LATE_IMAGES=<n>, n composed images are each given one wait
# late (XRFG_TEST_COMPOSED_LATE_IMAGES).
if(DEFINED LATE_IMAGES)
    set(ENV{XRFG_TEST_COMPOSED_LATE_IMAGES} "${LATE_IMAGES}")
endif()
# DCS Control (0258): TINT=1, every frame's focus image has a colour of its
# own and every image shown is judged by it. TEXTURES=1, with
# `private_ring_textures=1` in EXTRA_KEYS: the rings are the layer's textures
# (judged on the foveated_mode results 7-10 below). FALLBACK_IDLE_MS: how soon
# an unused runtime swapchain beside a texture goes back.
if(DEFINED TINT)
    set(ENV{XRFG_TEST_TWO_LAYER_TINT} "1")
endif()
# DCS Control (0277): SHARED=1, with FLAT=1 and `composed_ring_textures=1`: one
# runtime swapchain per application swapchain shows all its slots.
if(DEFINED SHARED)
    set(ENV{XRFG_TEST_TWO_LAYER_SHARED} "1")
endif()
# SHARED_LATE=<n>, with SHARED=1: n images of the shared swapchains are each
# given one wait late (XRFG_TEST_SHARED_LATE_IMAGES).
if(DEFINED SHARED_LATE)
    set(ENV{XRFG_TEST_SHARED_LATE_IMAGES} "${SHARED_LATE}")
endif()
if(DEFINED FLAT OR DEFINED IN_PLACE)
    set(ENV{XRFG_TEST_OWN_BINDING_QUEUE} "1") # as DCS's session has it
endif()
if(DEFINED TEXTURES)
    set(ENV{XRFG_TEST_TWO_LAYER_TEXTURES} "1")
endif()
if(DEFINED MODES)
    set(ENV{XRFG_TEST_TWO_LAYER_MODES} "1") # Native, 2X, 3X, 2X, Native, 2X by the key
endif()
if(DEFINED FALLBACK_IDLE_MS)
    set(ENV{XRFG_TEST_PRIVATE_FALLBACK_IDLE_MS} "${FALLBACK_IDLE_MS}")
endif()
# DCS Control (0280): REMAKE_REFUSE_MS=<ms>, the runtime refuses a private
# swapchain made again for that long (XRFG_TEST_TWO_LAYER_REMAKE_REFUSE_MS).
if(DEFINED REMAKE_REFUSE_MS)
    set(ENV{XRFG_TEST_TWO_LAYER_REMAKE_REFUSE_MS} "${REMAKE_REFUSE_MS}")
endif()
# DCS Control (0258): REFUSE_US=<us>, every 60th application frame is a prime
# the GPU is that late for, and cold_busy_wait_us (0256) takes every frame.
if(DEFINED REFUSE_US)
    set(ENV{XRFG_TEST_TWO_LAYER_REFUSE} "1")
    set(ENV{XRFG_TEST_PRIME_BUSY} "${REFUSE_US}")
    set(ENV{XRFG_TEST_BUSY_COLD} "1")
endif()
# REFUSE_PAIRS=1: every 60th application frame's pair is refused as busy. The
# frame is still composed, as a prime (generation_prepare result=23), and never
# passes through as the application's own two layers (result=19).
if(DEFINED REFUSE_PAIRS)
    set(ENV{XRFG_TEST_TWO_LAYER_REFUSE} "1")
    set(ENV{XRFG_TEST_PAIR_BUSY} "1")
endif()
# DCS Control (0264): SOURCE=prime|pair (with REFUSE_US): the late work is the
# last read of the history slot each swapchain's prime reads from, or the
# second swapchain's pair; judged below by EXPECT.
if(DEFINED SOURCE)
    if(SOURCE STREQUAL "pair")
        set(ENV{XRFG_TEST_SOURCE_BUSY} "2")
    else()
        set(ENV{XRFG_TEST_SOURCE_BUSY} "1")
    endif()
endif()
# DCS Control (0270): SECOND_TEXTURE_FAILS=<n>: the first n textures of a second
# synthetic slot made while the session runs fail; judged below.
if(DEFINED SECOND_TEXTURE_FAILS)
    set(ENV{XRFG_TEST_SECOND_TEXTURE_FAILS} "${SECOND_TEXTURE_FAILS}")
endif()
# DCS Control (0281): SECOND_SLOT_SHORT=<n>: the first n second synthetic slots
# have two images instead of three; with SECOND_TEXTURE_FAILS (0: only its short
# pause between tries), judged below.
if(DEFINED SECOND_SLOT_SHORT)
    set(ENV{XRFG_TEST_SECOND_SLOT_SHORT} "${SECOND_SLOT_SHORT}")
endif()
# CURRENT_SLOT_SHORT=<n>: the same for the second image of a real frame.
if(DEFINED CURRENT_SLOT_SHORT)
    set(ENV{XRFG_TEST_CURRENT_SLOT_SHORT} "${CURRENT_SLOT_SHORT}")
endif()
if(DEFINED HOLD_WAKE_LATE)
    set(ENV{XRFG_TEST_HOLD_WAKE_LATE} "${HOLD_WAKE_LATE}") # triple_depth_keep (0257)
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
if(DEFINED REFUSE_PAIRS)
    file(STRINGS "${flight_log}" refused_primed REGEX " op=generation_prepare result=23 ")
    file(STRINGS "${flight_log}" refused_passed REGEX " op=generation_prepare result=19 ")
    list(LENGTH refused_primed refused_primed_count)
    list(LENGTH refused_passed refused_passed_count)
    if(refused_primed_count LESS 3 OR NOT refused_passed_count EQUAL 0)
        message(FATAL_ERROR "refused pairs: ${refused_primed_count} composed as primes, ${refused_passed_count} "
            "passed through as two layers (3 or more, 0 expected)")
    endif()
endif()
file(STRINGS "${flight_log}" mode_lines REGEX " op=foveated_mode result=")
set(active 0)
set(not_applied 0)
set(single_on 0)
set(single_off 0)
set(single_refused 0)
set(single_made 0)
set(single_passing 0)
set(single_waiting 0)
set(textures_made 0)
set(textures_again 0)
set(textures_refused 0)
set(textures_back 0)
set(shared_made 0)
set(in_place 0)
set(in_place_lost 0)
set(borrowed_slots 0)
foreach(line IN LISTS mode_lines)
    if(line MATCHES " op=foveated_mode result=1 ")
        math(EXPR active "${active} + 1")
    elseif(line MATCHES " op=foveated_mode result=3 ")
        # 0089: a swapchain's role, judged below with ROLES.
    elseif(line MATCHES " op=foveated_mode result=4 .* a=([0-9]+) ")
        # 0099: the single layer's state.
        # A frame the presenter took over before it ran (prepared with its
        # images released, so not composed: b=2) may precede the first
        # composition; any refusal after it counts.
        if(CMAKE_MATCH_1 EQUAL 1)
            math(EXPR single_on "${single_on} + 1")
        elseif(CMAKE_MATCH_1 EQUAL 0)
            math(EXPR single_off "${single_off} + 1")
        elseif(line MATCHES " b=5 ")
            # 0101: a refusal that passes (the frame went as two layers).
            math(EXPR single_passing "${single_passing} + 1")
        elseif(line MATCHES " b=6 ")
            # 0279: the composed image not given yet (the frame went as two layers).
            math(EXPR single_waiting "${single_waiting} + 1")
        elseif(single_on GREATER 0 OR NOT line MATCHES " b=2 ")
            math(EXPR single_refused "${single_refused} + 1")
        endif()
    elseif(line MATCHES " op=foveated_mode result=5 .* a=([0-9]+) ")
        if(NOT CMAKE_MATCH_1 EQUAL 0)
            math(EXPR single_made "${single_made} + 1")
        else()
            math(EXPR single_refused "${single_refused} + 1")
        endif()
    elseif(line MATCHES " op=foveated_mode result=7 ")
        math(EXPR textures_made "${textures_made} + 1") # 0258
        if(line MATCHES " b=0 ") # 0278: no texture of its own
            math(EXPR borrowed_slots "${borrowed_slots} + 1")
        endif()
    elseif(line MATCHES " op=foveated_mode result=8 .* b=([01]) ")
        math(EXPR textures_again "${textures_again} + ${CMAKE_MATCH_1}")
    elseif(line MATCHES " op=foveated_mode result=9 ")
        math(EXPR textures_refused "${textures_refused} + 1")
    elseif(line MATCHES " op=foveated_mode result=10 ")
        math(EXPR textures_back "${textures_back} + 1")
    elseif(line MATCHES " op=foveated_mode result=11 ")
        math(EXPR shared_made "${shared_made} + 1") # 0277
    elseif(line MATCHES " op=foveated_mode result=12 .* a=1 ")
        math(EXPR in_place "${in_place} + 1") # 0278
    elseif(line MATCHES " op=foveated_mode result=12 ")
        math(EXPR in_place_lost "${in_place_lost} + 1")
    elseif(line MATCHES " op=foveated_mode result=6 ")
        # 0099: the composition's GPU time.
    else()
        math(EXPR not_applied "${not_applied} + 1")
    endif()
endforeach()
# DCS Control (0277): two shared swapchains at least and three textures each, no
# copy refused, and what the first frames needed besides given back.
if(DEFINED FLAT)
    message(STATUS "Two layers '${scenario}': shared swapchains ${shared_made}, textures ${textures_made}, "
        "made for the first frames ${textures_again}, given back ${textures_back}, copies refused ${textures_refused}")
    if(DEFINED SHARED_LATE)
        if(NOT textures_refused EQUAL SHARED_LATE)
            message(FATAL_ERROR "composed ring textures: ${textures_refused} late images (${SHARED_LATE} expected): ${mode_lines}")
        endif()
        set(textures_refused 0)
        # One made whose first image came late is not logged as made (result=8), only as given back.
        if(textures_back GREATER textures_again)
            set(textures_back "${textures_again}")
        endif()
    endif()
    if(DEFINED SHARED)
        if(shared_made LESS 2 OR textures_made LESS 6 OR NOT textures_refused EQUAL 0 OR
           NOT textures_back EQUAL textures_again)
            message(FATAL_ERROR "composed ring textures: ${mode_lines}")
        endif()
    elseif(mode_lines)
        message(FATAL_ERROR "composed ring textures without the key: ${mode_lines}")
    endif()
    return()
endif()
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
# DCS Control (0099): composed, the swapchain made once and the state on
# without a refusal; otherwise never composed.
if(DEFINED REFUSALS)
    # 0101: the refusals logged once per run of them, composing again after.
    if(single_passing LESS 1 OR single_on LESS 2)
        message(FATAL_ERROR
            "foveated single layer: refusals that pass logged ${single_passing}, 'composing' records ${single_on} "
            "(1 or more, 2 or more expected): ${mode_lines}")
    endif()
elseif(single_passing GREATER 0)
    message(FATAL_ERROR "foveated single layer: a refusal that passes without REFUSALS: ${mode_lines}")
endif()
# 0279: the late waits logged once per run of them, composing again after.
if(DEFINED WAIT_TIMEOUTS)
    if(NOT single_waiting EQUAL 1 OR single_on LESS 2)
        message(FATAL_ERROR
            "foveated single layer: late waits logged ${single_waiting}, 'composing' records ${single_on} "
            "(1, 2 or more expected): ${mode_lines}")
    endif()
elseif(DEFINED LATE_IMAGES)
    # 0286: up to nine late images composing goes on; with the tenth the single
    # layer is off (refused, once) and the frames stay two layers.
    if(LATE_IMAGES LESS 10)
        set(late_expected "${LATE_IMAGES};0")
    else()
        set(late_expected "9;1")
    endif()
    if(NOT "${single_waiting};${single_refused}" STREQUAL "${late_expected}")
        message(FATAL_ERROR
            "foveated single layer: late images and refusals ${single_waiting};${single_refused} "
            "(${late_expected} expected): ${mode_lines}")
    endif()
    set(single_refused 0)
elseif(single_waiting GREATER 0)
    message(FATAL_ERROR "foveated single layer: a late wait without WAIT_TIMEOUTS: ${mode_lines}")
endif()
if(DEFINED LARGEST)
    if(NOT single_refused EQUAL 1)
        message(FATAL_ERROR "foveated single layer: ${single_refused} refusals of the larger picture (1 expected): ${mode_lines}")
    endif()
    set(single_refused 0)
endif()
if(DEFINED COMPOSED)
    if(NOT single_made EQUAL 1 OR single_on LESS 1 OR NOT single_refused EQUAL 0)
        message(FATAL_ERROR
            "foveated single layer: composed swapchain made ${single_made}, 'composing' records ${single_on}, "
            "refusals ${single_refused} (1, 1 or more, 0 expected): ${mode_lines}")
    endif()
elseif(NOT single_on EQUAL 0 OR NOT single_made EQUAL 0)
    message(FATAL_ERROR "foveated single layer composed with the key off: ${mode_lines}")
endif()
message(STATUS "Two layers '${scenario}': single layer on ${single_on}, off ${single_off}, made ${single_made}")

# DCS Control (0258): two swapchains of three slots at least, none refused;
# with FALLBACK_IDLE_MS every runtime swapchain beside them given back, and
# made again where a composition was refused after that (REFUSALS).
message(STATUS "Two layers '${scenario}': textures ${textures_made}, runtime swapchains given back "
    "${textures_back}, made again ${textures_again}, copies refused ${textures_refused}")
# DCS Control (0278): both swapchains' real frames from the history, two slots
# each without a texture, and none of them lost to the application.
message(STATUS "Two layers '${scenario}': in place ${in_place}, slots without a texture ${borrowed_slots}, "
    "waited for or lost ${in_place_lost}")
if(DEFINED IN_PLACE)
    math(EXPR in_place_slots "2 * ${in_place}")
    if(in_place LESS 2 OR NOT borrowed_slots EQUAL in_place_slots OR NOT in_place_lost EQUAL 0)
        message(FATAL_ERROR "current in place: ${mode_lines}")
    endif()
elseif(NOT in_place EQUAL 0 OR NOT borrowed_slots EQUAL 0 OR NOT in_place_lost EQUAL 0)
    message(FATAL_ERROR "current in place without the key: ${mode_lines}")
endif()
if(DEFINED TEXTURES)
    if(textures_made LESS 6 OR
       (NOT DEFINED REMAKE_REFUSE_MS AND NOT textures_refused EQUAL 0) OR
       (DEFINED REMAKE_REFUSE_MS AND (textures_refused LESS 1 OR textures_again LESS 1)) OR
       (DEFINED FALLBACK_IDLE_MS AND textures_back LESS textures_made) OR
       (DEFINED FALLBACK_IDLE_MS AND DEFINED REFUSALS AND textures_again LESS 1))
        message(FATAL_ERROR "private ring textures: ${mode_lines}")
    endif()
elseif(NOT textures_made EQUAL 0 OR NOT textures_back EQUAL 0)
    message(FATAL_ERROR "private ring textures without the key: ${mode_lines}")
endif()

# DCS Control (0270): each failure logged as one that is tried again (result=5),
# none for good (3), both swapchains' slots taken in after them, then frames of
# three (adaptive_throughput result=6, a= bits 32-47: those queued in a second).
if(DEFINED SECOND_TEXTURE_FAILS)
    file(STRINGS "${flight_log}" slot_lines REGEX " op=synthetic_slot result=[2356] | op=adaptive_throughput result=6 ")
    set(slot_again 0)
    set(slot_failed 0)
    set(slot_short 0) # 0281
    set(slot_ready 0)
    set(three_after 0)
    foreach(line IN LISTS slot_lines)
        if(line MATCHES " op=synthetic_slot result=5 ")
            math(EXPR slot_again "${slot_again} + 1")
        elseif(line MATCHES " op=synthetic_slot result=6 ")
            math(EXPR slot_short "${slot_short} + 1")
        elseif(line MATCHES " op=synthetic_slot result=3 ")
            math(EXPR slot_failed "${slot_failed} + 1")
        elseif(line MATCHES " op=synthetic_slot result=2 ")
            math(EXPR slot_ready "${slot_ready} + 1")
        elseif(slot_ready EQUAL 2 AND line MATCHES " result=6 dur_us=0 a=([0-9]+) ")
            math(EXPR three_after "${three_after} + ((${CMAKE_MATCH_1} >> 32) & 65535)")
        endif()
    endforeach()
    if(NOT slot_again EQUAL SECOND_TEXTURE_FAILS OR NOT slot_failed EQUAL 0 OR NOT slot_ready EQUAL 2 OR
       three_after LESS 1)
        message(FATAL_ERROR
            "second synthetic slot's texture: tried again ${slot_again}, failed for good ${slot_failed}, taken in "
            "${slot_ready}, frames of three after that ${three_after} (${SECOND_TEXTURE_FAILS}, 0, 2, 1 or more "
            "expected)")
    endif()
    if(NOT DEFINED SECOND_SLOT_SHORT)
        set(SECOND_SLOT_SHORT 0)
    endif()
    if(NOT slot_short EQUAL SECOND_SLOT_SHORT)
        message(FATAL_ERROR
            "second synthetic slot with another image count: tried again ${slot_short} (${SECOND_SLOT_SHORT} expected)")
    endif()
endif()

# DCS Control (0258): the primes refused (synthesis_busy result=1, flag 8) or
# kept by the wait (2, flags 8 and 16), and by which check: 1 the destination, 4
# the work slots, the only one for a texture.
# DCS Control (0264): SOURCE, by check 5 (the slot's last read).
#   EXPECT=refused  no key: nothing asked (check 0, bound 0), nothing waited.
#   EXPECT=kept     result=2 after a wait; EXPECT=bound result=1 at the bound,
#                   long before the read ends.
if(DEFINED SOURCE)
    file(STRINGS "${flight_log}" busy_lines REGEX " op=synthesis_busy result=[12] ")
    set(source_refused 0)
    set(source_kept 0)
    set(source_bound 0)
    set(source_said 0)
    foreach(line IN LISTS busy_lines)
        if(line MATCHES " result=([12]) dur_us=([0-9]+) a=[0-9]+ b=([0-9]+)")
            set(busy_result ${CMAKE_MATCH_1})
            set(busy_us ${CMAKE_MATCH_2})
            math(EXPR busy_check "${CMAKE_MATCH_3} & 255")
            math(EXPR busy_prime "(${CMAKE_MATCH_3} >> 8) & 8")
            math(EXPR busy_bound "${CMAKE_MATCH_3} >> 32")
            if((SOURCE STREQUAL "pair" AND busy_prime) OR (SOURCE STREQUAL "prime" AND NOT busy_prime))
                continue()
            endif()
            if(busy_check EQUAL 5)
                math(EXPR source_said "${source_said} + 1")
            endif()
            if(busy_check EQUAL 0 AND busy_result EQUAL 1 AND busy_us EQUAL 0 AND busy_bound EQUAL 0)
                math(EXPR source_refused "${source_refused} + 1")
            elseif(busy_check EQUAL 5 AND busy_result EQUAL 2 AND busy_us GREATER 0)
                math(EXPR source_kept "${source_kept} + 1")
            elseif(busy_check EQUAL 5 AND busy_result EQUAL 1 AND busy_us GREATER 9899 AND busy_us LESS 40000)
                math(EXPR source_bound "${source_bound} + 1")
            endif()
        endif()
    endforeach()
    message(STATUS "Two layers '${scenario}': the source's last read late (${SOURCE}): refused unasked "
        "${source_refused}, kept by the wait ${source_kept}, given up at the bound ${source_bound}")
    if(source_${EXPECT} LESS 4 OR (EXPECT STREQUAL "refused" AND NOT source_said EQUAL 0))
        message(FATAL_ERROR "the source's last read (${EXPECT} expected): ${busy_lines}")
    endif()
elseif(DEFINED REFUSE_US)
    file(STRINGS "${flight_log}" busy_lines REGEX " op=synthesis_busy result=[12] ")
    set(primes_refused 0)
    set(primes_kept 0)
    set(primes_by_destination 0)
    foreach(line IN LISTS busy_lines)
        if(line MATCHES " result=([12]) .* b=([0-9]+)")
            set(busy_result ${CMAKE_MATCH_1})
            math(EXPR busy_check "${CMAKE_MATCH_2} & 255")
            math(EXPR busy_prime "(${CMAKE_MATCH_2} >> 8) & 8")
            if(busy_prime)
                if(busy_result EQUAL 1)
                    math(EXPR primes_refused "${primes_refused} + 1")
                else()
                    math(EXPR primes_kept "${primes_kept} + 1")
                endif()
                if(busy_check EQUAL 1)
                    math(EXPR primes_by_destination "${primes_by_destination} + 1")
                endif()
            endif()
        endif()
    endforeach()
    message(STATUS "Two layers '${scenario}': primes refused ${primes_refused}, kept by the wait ${primes_kept}, "
        "by the destination ${primes_by_destination}")
    if((DEFINED EXPECT_KEPT AND primes_kept LESS 4) OR
       (NOT DEFINED EXPECT_KEPT AND (primes_refused LESS 4 OR
        (NOT primes_kept EQUAL 0 AND NOT "${EXTRA_KEYS}" MATCHES "cold_busy_wait_us"))) OR
       (DEFINED TEXTURES AND NOT primes_by_destination EQUAL 0))
        message(FATAL_ERROR "refused primes: ${busy_lines}")
    endif()
endif()

if(DEFINED ROLES)
    # c = width << 32 | height: the periphery swapchain is 4x4, the focus 8x8.
    set(periphery_size 17179869188)
    set(focus_size 34359738376)
    set(periphery_right 0)
    set(focus_right 0)
    set(wrong 0)
    set(disagreed 0)
    set(by_order 0)
    foreach(line IN LISTS mode_lines)
        if(line MATCHES " op=foveated_mode result=3 .* b=([0-9]+) c=([0-9]+)")
            set(role_bits "${CMAKE_MATCH_1}")
            set(role_size "${CMAKE_MATCH_2}")
            math(EXPR role "${role_bits} % 2")
            math(EXPR other_rule "(${role_bits} / 256) % 2")
            math(EXPR disagreed "${disagreed} + ${other_rule}")
            math(EXPR order_rule "(${role_bits} / 512) % 2")
            math(EXPR by_order "${by_order} + ${order_rule}")
            if(role_size STREQUAL periphery_size AND role EQUAL 1)
                math(EXPR periphery_right "${periphery_right} + 1")
            elseif(role_size STREQUAL focus_size AND role EQUAL 0)
                math(EXPR focus_right "${focus_right} + 1")
            else()
                math(EXPR wrong "${wrong} + 1")
            endif()
        endif()
    endforeach()
    if(NOT wrong EQUAL 0 OR periphery_right LESS 1 OR focus_right LESS 1 OR disagreed LESS 1)
        message(FATAL_ERROR
            "Two layers, roles: periphery role on the periphery swapchain ${periphery_right}, "
            "focus role on the focus swapchain ${focus_right}, wrong ${wrong}, records where the widest "
            "field of view named another layer ${disagreed} (expected: 1 or more, 1 or more, 0, 1 or more): "
            "${mode_lines}")
    endif()
    # 0094: with an opaque focus every role was named by the layer order.
    math(EXPR role_records "${periphery_right} + ${focus_right}")
    if(DEFINED OPAQUE AND NOT by_order EQUAL role_records)
        message(FATAL_ERROR "Two layers, opaque focus: ${by_order} of ${role_records} role records named by the layer order: ${mode_lines}")
    elseif(NOT DEFINED OPAQUE AND NOT by_order EQUAL 0)
        message(FATAL_ERROR "Two layers: ${by_order} role records named by the layer order with a blended focus: ${mode_lines}")
    endif()
    message(STATUS
        "Two layers, roles with an unfilled first focus field of view: periphery ${periphery_right}, "
        "focus ${focus_right}, wrong 0, the widest-field-of-view rule would have erred in ${disagreed}")
endif()
