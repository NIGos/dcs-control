# Measurement builds (DCSQV_STAMP_COMMIT=ON): writes OUT = a header with the source tree's git commit, so the payload
# can log which build flew (levers audit 2026-12-06 C5). Rewritten only when the text changes.
execute_process(COMMAND git -C "${SRC}" rev-parse --short=10 HEAD OUTPUT_VARIABLE H OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET RESULT_VARIABLE R1)
execute_process(COMMAND git -C "${SRC}" status --porcelain -- . OUTPUT_VARIABLE D OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET)
if(NOT R1 EQUAL 0 OR H STREQUAL "")
  set(H "unknown")
endif()
if(NOT D STREQUAL "")
  set(H "${H}-dirty")
endif()
set(T "#pragma once\n#define DCSQV_COMMIT \"${H}\"\n")
if(EXISTS "${OUT}")
  file(READ "${OUT}" OLD)
else()
  set(OLD "")
endif()
if(NOT OLD STREQUAL T)
  file(WRITE "${OUT}" "${T}")
endif()
