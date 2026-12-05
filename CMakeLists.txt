cmake_minimum_required(VERSION 3.24)
project(CNovelEngine VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Bin")
set(CNE_LOCKED_PROJECT "" CACHE PATH "Optional external compatibility project with the Locked C++ runtime")
option(CNE_STUDIO "Build the macOS Studio app" ON)
set(CNE_ENTRY "" CACHE FILEPATH "C++ entry source for a C-Novels game")

include(CTest)
find_package(SDL3 CONFIG REQUIRED)
find_package(SDL3_ttf CONFIG REQUIRED)
find_package(LibXml2 REQUIRED)

add_library(cne_core STATIC Src/Core/Project.cpp Src/Core/Interface.cpp)
target_link_libraries(cne_core PUBLIC LibXml2::LibXml2)
target_include_directories(cne_core PUBLIC Src Third-Party)

add_library(cne_runtime STATIC Src/Player/Runtime.cpp)
target_link_libraries(cne_runtime PUBLIC cne_core SDL3::SDL3 SDL3_ttf::SDL3_ttf LibXml2::LibXml2)
add_library(CNovels::Runtime ALIAS cne_runtime)
if(NOT CNE_ENTRY)
  set(CNE_ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/Src/Player/Main.cpp")
endif()
add_executable(cnovels_player "${CNE_ENTRY}")
get_filename_component(cne_entry_dir "${CNE_ENTRY}" DIRECTORY)
if(EXISTS "${cne_entry_dir}/game_start.cpp" AND NOT CNE_ENTRY MATCHES "game_start\\.cpp$")
  target_sources(cnovels_player PRIVATE "${cne_entry_dir}/game_start.cpp")
endif()
target_link_libraries(cnovels_player PRIVATE CNovels::Runtime)

if(APPLE AND CNE_STUDIO)
  enable_language(OBJCXX)
  add_executable(cnovels_studio MACOSX_BUNDLE Src/Studio/Studio.mm Src/Studio/MapView.mm)
  set_target_properties(cnovels_studio PROPERTIES OUTPUT_NAME "C-Novel Engine"
    MACOSX_BUNDLE_BUNDLE_NAME "C-Novel Engine"
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.cnovels.studio"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    OBJCXX_STANDARD 20)
  target_compile_options(cnovels_studio PRIVATE -fobjc-arc)
  target_link_libraries(cnovels_studio PRIVATE cne_core "-framework AppKit")
  add_dependencies(cnovels_studio cnovels_player)
  add_custom_command(TARGET cnovels_studio POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_DIR:cnovels_studio>/Contents/Resources"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" "$<TARGET_BUNDLE_DIR:cnovels_studio>/Contents/Resources/Starter"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts" "$<TARGET_BUNDLE_DIR:cnovels_studio>/Contents/Resources/Starter/Assets/Fonts"
    VERBATIM)
endif()

if(CNE_LOCKED_PROJECT)
  if(NOT EXISTS "${CNE_LOCKED_PROJECT}/project.cnproj" OR NOT EXISTS "${CNE_LOCKED_PROJECT}/CMakeLists.txt")
    message(FATAL_ERROR "CNE_LOCKED_PROJECT must point at an external compatibility project")
  endif()
  set(VZ_SOURCE_ASSET_FALLBACK OFF CACHE BOOL "Use packaged assets for the compatibility game")
  set(VZ_BUILD_TESTS ${BUILD_TESTING} CACHE BOOL "Build compatibility tests")
  add_subdirectory("${CNE_LOCKED_PROJECT}" Locked)
  target_link_libraries(locked PRIVATE cne_core)
  target_compile_definitions(locked PRIVATE CNOVELS_PROJECT_HOST=1)
endif()

if(APPLE)
  foreach(target cnovels_player cnovels_studio locked locked_tile_editor)
    if(TARGET ${target})
      target_link_options(${target} PRIVATE "LINKER:-headerpad_max_install_names")
    endif()
  endforeach()
endif()

if(BUILD_TESTING)
  add_executable(cne_tests Tests/ProjectTests.cpp)
  target_link_libraries(cne_tests PRIVATE cne_core)
  add_test(NAME cne_project COMMAND cne_tests "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" "${CMAKE_CURRENT_BINARY_DIR}/TestProject")
  add_test(NAME cne_player_start COMMAND cnovels_player --project "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" --font "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf" --frames 2)
  add_test(NAME cne_player_new_game COMMAND cnovels_player --project "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" --font "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf" --activate new-game --frames 2 --expect-scene mansion)
  set_tests_properties(cne_player_start cne_player_new_game PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software" TIMEOUT 20)
endif()
