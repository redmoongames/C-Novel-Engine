if(NOT DEFINED player OR NOT DEFINED project OR NOT DEFINED font OR NOT DEFINED scratch)
  message(FATAL_ERROR "Missing starter test parameters")
endif()

function(player_x output)
  execute_process(
    COMMAND "${player}" --project "${project}" --font "${font}" --expect-scene startup
            --frames 2 --state "${scratch}" --move 32,0 ${ARGN}
    COMMAND_ERROR_IS_FATAL ANY)
  file(READ "${scratch}" state)
  string(JSON x GET "${state}" player 0)
  set("${output}" "${x}" PARENT_SCOPE)
endfunction()

player_x(before_start)
player_x(after_start --activate start-playing)
if(NOT before_start EQUAL 240 OR NOT after_start EQUAL 272)
  message(FATAL_ERROR "The start button must unlock movement in the same scene. Before: ${before_start}, after: ${after_start}")
endif()
