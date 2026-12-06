cmake_minimum_required(VERSION 3.24)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" CNE_STUDIO_VERSION LIMIT_COUNT 1)
project(CNovelStudio VERSION "${CNE_STUDIO_VERSION}" LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Bin")
set(CNE_LOCKED_PROJECT "" CACHE PATH "Optional external compatibility project with the Locked C++ runtime")
option(CNE_STUDIO "Build the macOS Studio app" ON)
option(CNE_QT_STUDIO "Build the Qt Widgets Studio preview" OFF)
set(CNE_ENTRY "" CACHE FILEPATH "C++ entry source for a C-Novels game")

include(CTest)
find_package(SDL3 CONFIG REQUIRED)
find_package(SDL3_ttf CONFIG REQUIRED)
find_package(LibXml2 REQUIRED)
find_package(harfbuzz CONFIG QUIET)
if(TARGET harfbuzz::harfbuzz)
  set(cne_harfbuzz harfbuzz::harfbuzz)
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(CNE_HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
  set(cne_harfbuzz PkgConfig::CNE_HARFBUZZ)
endif()

include(FetchContent)
FetchContent_Declare(lua
  URL https://www.lua.org/ftp/lua-5.4.9.tar.gz
  URL_HASH SHA256=2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(lua)
file(GLOB cne_lua_sources CONFIGURE_DEPENDS "${lua_SOURCE_DIR}/src/*.c")
list(FILTER cne_lua_sources EXCLUDE REGEX "/(lua|luac|onelua)\\.c$")
add_library(cne_lua STATIC ${cne_lua_sources})
target_include_directories(cne_lua PUBLIC "${lua_SOURCE_DIR}/src")
FetchContent_Declare(rmlui
  URL https://codeload.github.com/mikke89/RmlUi/tar.gz/refs/tags/6.3
  URL_HASH SHA256=d977298bb6147610e5984d5db85ddf284020d655a8713913f6982074f1dbdede
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
function(cne_fetch_rmlui)
  set(BUILD_SHARED_LIBS OFF)
  FetchContent_MakeAvailable(rmlui)
  set(CNE_RMLUI_SOURCE "${rmlui_SOURCE_DIR}" PARENT_SCOPE)
endfunction()
cne_fetch_rmlui()
configure_file("${CNE_RMLUI_SOURCE}/LICENSE.txt" "${CMAKE_CURRENT_BINARY_DIR}/RmlUi-LICENSE.txt" COPYONLY)

add_library(cne_core STATIC Src/Core/Combat.cpp Src/Core/Inventory.cpp Src/Core/Project.cpp Src/Core/ObjectMetadata.cpp Src/Core/Gameplay.cpp Src/Core/Interface.cpp Src/Core/ProjectDirectory.cpp Src/Core/ProjectCatalog.cpp)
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

add_library(cne_images STATIC Src/World/Png.cpp)
target_include_directories(cne_images PUBLIC Third-Party)

add_library(cne_world STATIC Src/World/Map2D.cpp Src/World/Lighting.cpp)
target_link_libraries(cne_world PRIVATE cne_images)
target_link_libraries(cne_world PUBLIC cne_core SDL3::SDL3)

# RmlUi 6.3 ships its HarfBuzz engine as a sample. Build the shaping implementation
# from the same pinned source as Core, without the sample window or debugger.
find_package(Freetype REQUIRED)
set(cne_shaping "${CNE_RMLUI_SOURCE}/Samples/basic/harfbuzz/src")
# Use size-local OpenType advances for the font handles in the pinned 6.3
# sample. Its FT callbacks share a mutable FT_Face between font sizes.
file(READ "${cne_shaping}/FontFaceHandleHarfBuzz.cpp" cne_shaping_source)
string(REPLACE "#include <hb-ft.h>" "#include <hb-ft.h>
#include <hb-ot.h>"
  cne_shaping_source "${cne_shaping_source}")
string(REPLACE "hb_ft_font_set_funcs(hb_font);"
  "hb_font_set_scale(hb_font, font_size * 64, font_size * 64);
	hb_ot_font_set_funcs(hb_font);"
  cne_shaping_source "${cne_shaping_source}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/FontFaceHandleHarfBuzz.cpp" CONTENT "${cne_shaping_source}" @ONLY)
add_library(cne_ui_shaping STATIC
  "${cne_shaping}/FontEngineInterfaceHarfBuzz.cpp" "${cne_shaping}/FontFace.cpp"
  "${CMAKE_CURRENT_BINARY_DIR}/FontFaceHandleHarfBuzz.cpp" "${cne_shaping}/FontFaceLayer.cpp"
  "${cne_shaping}/FontFamily.cpp" "${cne_shaping}/FontProvider.cpp"
  "${cne_shaping}/FreeTypeInterface.cpp" "${cne_shaping}/TextureLayout.cpp"
  "${cne_shaping}/TextureLayoutRectangle.cpp" "${cne_shaping}/TextureLayoutRow.cpp"
  "${cne_shaping}/TextureLayoutTexture.cpp")
target_include_directories(cne_ui_shaping PUBLIC "${cne_shaping}" PRIVATE "${CNE_RMLUI_SOURCE}/Source/Core")
target_link_libraries(cne_ui_shaping PUBLIC RmlUi::Core PRIVATE Freetype::Freetype ${cne_harfbuzz})
add_library(cne_ui STATIC Src/UI/ResponsiveUi.cpp)
target_link_libraries(cne_ui PUBLIC cne_core SDL3::SDL3 PRIVATE cne_ui_shaping cne_images)

add_library(cne_runtime STATIC Src/Player/Runtime.cpp Src/Player/Audio.cpp Src/Player/PreviewHost.cpp Src/AI/LuaBehavior.cpp Src/Player/CombatWorld.cpp Src/World/Navigation.cpp)
target_link_libraries(cne_runtime PUBLIC cne_world cne_ui SDL3_ttf::SDL3_ttf PRIVATE cne_lua)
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
set(cne_ui_fonts "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/UI")
file(GLOB cne_ui_font_files CONFIGURE_DEPENDS "${cne_ui_fonts}/*")
set_property(TARGET cnovels_player APPEND PROPERTY LINK_DEPENDS ${cne_ui_font_files})
add_custom_command(TARGET cnovels_player POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${cne_ui_fonts}" "$<TARGET_FILE_DIR:cnovels_player>/Resources/Fonts/UI"
  VERBATIM)

if(BUILD_TESTING OR (APPLE AND CNE_STUDIO) OR CNE_QT_STUDIO)
  add_library(cne_studio_core STATIC Src/Studio/AssetStore.cpp Src/Studio/HierarchyEditing.cpp Src/Studio/InspectorEditing.cpp Src/Studio/MapPlacement.cpp Src/Studio/SceneEditing.cpp)
  target_link_libraries(cne_studio_core PUBLIC cne_world)
endif()

if(APPLE AND CNE_STUDIO)
  add_executable(cnovels_studio MACOSX_BUNDLE Src/Studio/Studio.mm Src/Studio/Appearance.mm Src/Studio/ContentView.mm Src/Studio/MapView.mm Src/Studio/TilePalette.mm Src/Studio/DockView.mm Src/Studio/DockLayout.cpp)
  set(studio_icons Assets/Studio/AppIcon.icns Assets/Studio/Assets.car)
  set_source_files_properties(${studio_icons} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  target_sources(cnovels_studio PRIVATE ${studio_icons})
  set_target_properties(cnovels_studio PROPERTIES OUTPUT_NAME "C-Novel-Studio"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Studio/Info.plist.in"
    MACOSX_BUNDLE_BUNDLE_NAME "C-Novel-Studio"
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.cnovels.studio"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    OBJCXX_STANDARD 20)
  target_compile_options(cnovels_studio PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
  target_link_libraries(cnovels_studio PRIVATE cne_studio_core "-framework AppKit" "-framework QuartzCore")
  add_dependencies(cnovels_studio cnovels_player)
  add_custom_command(TARGET cnovels_studio POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_DIR:cnovels_studio>/Contents/Resources"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" "$<TARGET_BUNDLE_DIR:cnovels_studio>/Contents/Resources/Starter"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_DIR:cnovels_studio>/Contents/Resources/Starter/Assets/Fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf"
      "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-OFL.txt"
      "$<TARGET_BUNDLE_DIR:cnovels_studio>/Contents/Resources/Starter/Assets/Fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${cne_ui_fonts}" "$<TARGET_BUNDLE_DIR:cnovels_studio>/Contents/Resources/Fonts/UI"
    VERBATIM)
endif()

if(CNE_QT_STUDIO)
  add_subdirectory(Src/Studio/Qt)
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
  add_executable(cne_world_tests Tests/WorldTests.cpp)
  target_link_libraries(cne_world_tests PRIVATE cne_studio_core)
  add_test(NAME cne_world_lighting COMMAND cne_world_tests "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" "${CMAKE_CURRENT_BINARY_DIR}/TestWorldAssets")
  add_executable(cne_responsive_ui_tests Tests/ResponsiveUiTests.cpp)
  target_link_libraries(cne_responsive_ui_tests PRIVATE cne_ui)
  add_test(NAME cne_responsive_ui COMMAND cne_responsive_ui_tests
    "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" "${cne_ui_fonts}")
  add_executable(cne_tests Tests/ProjectTests.cpp)
  target_link_libraries(cne_tests PRIVATE cne_core)
  add_executable(cne_combat_tests Tests/CombatTests.cpp)
  target_link_libraries(cne_combat_tests PRIVATE cne_runtime)
  add_test(NAME cne_lua_combat COMMAND cne_combat_tests "${CMAKE_CURRENT_BINARY_DIR}/TestCombat")
  add_executable(cne_audio_tests Tests/AudioTests.cpp)
  target_link_libraries(cne_audio_tests PRIVATE cne_runtime)
  add_test(NAME cne_audio_source COMMAND cne_audio_tests "${CMAKE_CURRENT_BINARY_DIR}/audio-test.wav")
  set_tests_properties(cne_audio_source PROPERTIES ENVIRONMENT "SDL_AUDIODRIVER=dummy" TIMEOUT 10)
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
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME cne_scene_validation COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/SceneValidation.py"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tools/cnovels" "$<TARGET_FILE:cnovels_player>"
      "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter" "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
    set_tests_properties(cne_scene_validation PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy" TIMEOUT 20)
  endif()
endif()
