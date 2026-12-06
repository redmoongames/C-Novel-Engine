if(NOT DEFINED player OR NOT DEFINED project OR NOT DEFINED font OR NOT DEFINED scratch)
  message(FATAL_ERROR "Missing interaction test parameters")
endif()

function(capture_state output)
  execute_process(
    COMMAND "${player}" --project "${project}" --font "${font}" --scene interactions
            --frames 2 --state "${scratch}" ${ARGN}
    RESULT_VARIABLE result ERROR_VARIABLE stderr)
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "Interaction test failed: ${stderr}")
  endif()
  file(READ "${scratch}" data)
  set("${output}" "${data}" PARENT_SCOPE)
endfunction()

capture_state(closed)
string(JSON was_open GET "${closed}" doors medical-door)
if(was_open)
  message(FATAL_ERROR "The medical door started open")
endif()

capture_state(opened --interact radio)
string(JSON is_open GET "${opened}" doors medical-door)
string(JSON global_flag GET "${opened}" gameVariables medical_door_open)
string(JSON local_flag GET "${opened}" sceneVariables radio_used)
string(JSON dialogue GET "${opened}" novel)
if(NOT is_open OR NOT global_flag OR NOT local_flag OR NOT dialogue STREQUAL "radio-response")
  message(FATAL_ERROR "Radio actions failed: ${opened}")
endif()

capture_state(direct --novel radio-response)
string(JSON direct_novel GET "${direct}" novel)
string(JSON direct_door GET "${direct}" doors medical-door)
if(NOT direct_novel STREQUAL "radio-response" OR direct_door)
  message(FATAL_ERROR "Direct preview should open the novel without replaying the radio interaction: ${direct}")
endif()
