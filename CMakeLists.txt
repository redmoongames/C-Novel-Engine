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

add_library(cne_core STATIC Src/Core/Project.cpp Src/Core/ObjectMetadata.cpp Src/Core/Gameplay.cpp Src/Core/Interface.cpp Src/Core/ProjectDirectory.cpp Src/Core/ProjectCatalog.cpp)
target_link_libraries(cne_core PUBLIC LibXml2::LibXml2)
target_include_directories(cne_core PUBLIC Src Third-Party)
if(APPLE)
  enable_language(OBJCXX)
  target_sources(cne_core PRIVATE Src/Core/ProjectDirectoryMac.mm)
  set_target_properties(cne_core PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
  target_compile_options(cne_core PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
  target_link_libraries(cne_core PRIVATE "-framework Foundation")
elseif(WIN32)
  target_link_libraries(cne_core PRIVATE shell32 ole32 uuid)
endif()

add_library(cne_world STATIC Src/World/Map2D.cpp Src/World/Lighting.cpp Src/World/Png.cpp)
target_link_libraries(cne_world PUBLIC cne_core SDL3::SDL3)

add_library(cne_runtime STATIC Src/Player/Runtime.cpp)
target_link_libraries(cne_runtime PUBLIC cne_world SDL3_ttf::SDL3_ttf LibXml2::LibXml2)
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
  add_executable(cnovels_studio MACOSX_BUNDLE Src/Studio/Studio.mm Src/Studio/Appearance.mm Src/Studio/ContentView.mm Src/Studio/MapView.mm Src/Studio/MapPlacement.cpp Src/Studio/TilePalette.mm Src/Studio/DockView.mm Src/Studio/DockLayout.cpp)
  set(studio_icons Assets/Studio/AppIcon.icns Assets/Studio/Assets.car)
  set_source_files_properties(${studio_icons} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  target_sources(cnovels_studio PRIVATE ${studio_icons})
  set_target_properties(cnovels_studio PROPERTIES OUTPUT_NAME "C-Novel Engine"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Studio/Info.plist.in"
    MACOSX_BUNDLE_BUNDLE_NAME "C-Novel Engine"
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.cnovels.studio"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    OBJCXX_STANDARD 20)
  target_compile_options(cnovels_studio PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
  target_link_libraries(cnovels_studio PRIVATE cne_world "-framework AppKit" "-framework QuartzCore")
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
  add_executable(cne_dock_tests Tests/DockLayoutTests.cpp Src/Studio/DockLayout.cpp)
  target_link_libraries(cne_dock_tests PRIVATE cne_core)
  add_test(NAME cne_studio_dock_layout COMMAND cne_dock_tests)
  add_executable(cne_world_tests Tests/WorldTests.cpp Src/Studio/MapPlacement.cpp)
  target_link_libraries(cne_world_tests PRIVATE cne_world)
  add_test(NAME cne_world_lighting COMMAND cne_world_tests "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" "${CMAKE_CURRENT_BINARY_DIR}/TestWorldAssets")
  add_executable(cne_tests Tests/ProjectTests.cpp)
  target_link_libraries(cne_tests PRIVATE cne_core)
  add_test(NAME cne_project COMMAND cne_tests "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" "${CMAKE_CURRENT_BINARY_DIR}/TestProject")
  add_test(NAME cne_player_start COMMAND cnovels_player --project "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" --font "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf" --frames 2)
  add_test(NAME cne_player_new_game COMMAND cnovels_player --project "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" --font "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf" --activate new-game --frames 2 --expect-scene mansion)
  add_test(NAME cne_player_interactions COMMAND ${CMAKE_COMMAND}
    "-Dplayer=$<TARGET_FILE:cnovels_player>"
    "-Dproject=${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter"
    "-Dfont=${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf"
    "-Dscratch=${CMAKE_CURRENT_BINARY_DIR}/interaction-state.json"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Interactions.cmake")
  set_tests_properties(cne_player_start cne_player_new_game cne_player_interactions PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software" TIMEOUT 20)
endif()
