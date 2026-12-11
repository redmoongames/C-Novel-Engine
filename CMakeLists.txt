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
option(CNE_STUDIO "Build the Qt Widgets Studio editor" ON)
option(CNE_SDL_MIXER_PROTOTYPE "Use a single SDL3_mixer device for game audio" OFF)
set(CNE_ENTRY "" CACHE FILEPATH "C++ entry source for a C-Novels game")
set(CNE_STEAM_SDK "" CACHE PATH "Optional local Steamworks SDK directory")

include(CTest)
find_package(SDL3 CONFIG REQUIRED)
find_package(SDL3_ttf CONFIG REQUIRED)
find_package(LibXml2 REQUIRED)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # A distribution config found through /lib can resolve an incorrect include prefix.
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(CNE_HARFBUZZ QUIET IMPORTED_TARGET harfbuzz)
  endif()
endif()
if(NOT TARGET PkgConfig::CNE_HARFBUZZ AND NOT TARGET harfbuzz::harfbuzz)
  find_package(harfbuzz CONFIG QUIET)
endif()
if(TARGET PkgConfig::CNE_HARFBUZZ)
  set(cne_harfbuzz PkgConfig::CNE_HARFBUZZ)
elseif(TARGET harfbuzz::harfbuzz)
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
# RmlUi 6.3 creates data-for instances as siblings of the structural view.
# Update their structure first at equal depth, before bindings on removed instances.
set(cne_rml_views "${CNE_RMLUI_SOURCE}/Source/Core/DataViewDefault.cpp")
file(READ "${cne_rml_views}" cne_rml_views_source)
string(REPLACE "DataViewFor::DataViewFor(Element* element) : DataView(element, 0)"
  "DataViewFor::DataViewFor(Element* element) : DataView(element, -1)" cne_rml_views_source "${cne_rml_views_source}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/RmlDataViewDefault.cpp" CONTENT "${cne_rml_views_source}" @ONLY)
set_source_files_properties("${cne_rml_views}" TARGET_DIRECTORY rmlui_core PROPERTIES HEADER_FILE_ONLY TRUE)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/RmlDataViewDefault.cpp" TARGET_DIRECTORY rmlui_core
  PROPERTIES INCLUDE_DIRECTORIES "${CNE_RMLUI_SOURCE}/Source/Core")
target_sources(rmlui_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/RmlDataViewDefault.cpp")
configure_file("${CNE_RMLUI_SOURCE}/LICENSE.txt" "${CMAKE_CURRENT_BINARY_DIR}/RmlUi-LICENSE.txt" COPYONLY)
configure_file("Third-Party/Unicode-LICENSE.txt" "Unicode-LICENSE.txt" COPYONLY)

add_library(cne_core STATIC Src/Core/AssetPackage.cpp Src/Core/Combat.cpp Src/Core/Inventory.cpp Src/Core/ItemContainers.cpp Src/Core/Crafting.cpp Src/Core/QuestBook.cpp Src/Core/GameClock.cpp Src/Core/Project.cpp Src/Core/SceneAsset.cpp Src/Core/GameScreen.cpp Src/Core/MapInstance.cpp Src/Core/ObjectMetadata.cpp Src/Core/Gameplay.cpp Src/Core/Interface.cpp Src/Core/NovelView.cpp Src/Core/Prefab.cpp Src/Core/ProjectDirectory.cpp Src/Core/ProjectCatalog.cpp Src/Core/Rooms.cpp Src/Core/SmartTile.cpp)
target_sources(cne_core PRIVATE Src/Core/Novel.cpp Src/Core/AudioSettings.cpp Src/Core/GameplayModules.cpp
  Src/Core/SpriteAnimation.cpp Src/Core/Weather.cpp Src/Core/TileChunks.cpp Src/Core/Production.cpp Src/Core/Construction.cpp)
set(cne_novel_view "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Studio/novel-view.ui")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${cne_novel_view}")
file(READ "${cne_novel_view}" cne_novel_view_source)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/NovelView.inc" CONTENT [=[
R"NovelView(@cne_novel_view_source@)NovelView"
]=] @ONLY)
target_include_directories(cne_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(cne_core PUBLIC LibXml2::LibXml2)
target_include_directories(cne_core PUBLIC Src Third-Party)
if(MINGW AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # Clang's cpuid.h macro conflicts with the MinGW intrinsics included by SDL.
  target_compile_definitions(cne_core PUBLIC NLOHMANN_JSON_NO_TARGET_ATTRIBUTE)
endif()
if(APPLE)
  enable_language(OBJCXX)
  target_sources(cne_core PRIVATE Src/Core/ProjectDirectoryMac.mm)
  set_target_properties(cne_core PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
  target_compile_options(cne_core PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
  target_link_libraries(cne_core PRIVATE "-framework Foundation")
elseif(WIN32)
  target_link_libraries(cne_core PRIVATE shell32 ole32 uuid)
endif()

add_library(cne_scripting STATIC Src/AI/LuaVm.cpp Src/AI/LuaBehavior.cpp Src/AI/LuaGameplayModule.cpp)
target_link_libraries(cne_scripting PUBLIC cne_core PRIVATE cne_lua)
add_library(cne_project_preparation STATIC Src/Core/ProjectPreparation.cpp)
target_link_libraries(cne_project_preparation PUBLIC cne_core PRIVATE cne_scripting)
add_executable(cnovels_prepare Src/Core/PrepareMain.cpp)
target_link_libraries(cnovels_prepare PRIVATE cne_project_preparation)

add_library(cne_images STATIC Src/World/Png.cpp)
target_include_directories(cne_images PUBLIC Third-Party)
target_link_libraries(cne_core PRIVATE cne_images)

add_library(cne_world STATIC Src/World/WorldItems.cpp Src/World/Map2D.cpp Src/World/Lighting.cpp Src/World/Rooms.cpp Src/World/RoomDecor.cpp Src/World/Navigation.cpp)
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
add_library(cne_ui STATIC Src/UI/ResponsiveUi.cpp Src/UI/NovelTextLayout.cpp Src/UI/ImageDecorator.cpp Src/UI/SdlUiLayers.cpp)
target_link_libraries(cne_ui PUBLIC cne_core SDL3::SDL3 PRIVATE cne_ui_shaping cne_images)

set(cne_logo "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Studio/AppIcon.icon/Assets/PixelMark.png")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${cne_logo}")
file(READ "${cne_logo}" cne_logo_hex HEX)
string(REGEX REPLACE "(..)" "0x\\1," cne_logo_bytes "${cne_logo_hex}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/EngineLogo.inc" CONTENT "@cne_logo_bytes@\n" @ONLY)
add_library(cne_runtime STATIC Src/Runtime/Runtime.cpp Src/Runtime/StartupSplash.cpp Src/Runtime/LuaGameplay.cpp Src/Runtime/MapPropEdit.cpp Src/Runtime/Construction.cpp Src/Runtime/Audio.cpp Src/Runtime/AudioCodecs.cpp Third-Party/Audio/stb_vorbis.c Src/Runtime/AudioSystem.cpp Src/Runtime/PreviewHost.cpp Src/Runtime/CombatWorld.cpp)
target_include_directories(cne_runtime PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(cne_runtime PRIVATE Src/Runtime/WorldEffects.cpp Src/Runtime/SteamAchievements.cpp)
target_link_libraries(cne_runtime PUBLIC cne_world cne_ui SDL3_ttf::SDL3_ttf PRIVATE cne_images cne_lua cne_scripting)
if(CNE_STEAM_SDK)
  include(CMake/Steamworks.cmake)
  target_compile_definitions(cne_runtime PRIVATE CNE_WITH_STEAMWORKS)
  target_link_libraries(cne_runtime PRIVATE cne_steamworks)
endif()
if(UNIX)
  find_package(Threads REQUIRED)
  target_link_libraries(cne_runtime PRIVATE Threads::Threads)
endif()
if(CNE_SDL_MIXER_PROTOTYPE)
  find_package(SDL3_mixer 3.2.6 CONFIG REQUIRED)
  target_compile_definitions(cne_runtime PRIVATE CNE_SDL_MIXER_PROTOTYPE)
  target_link_libraries(cne_runtime PRIVATE SDL3_mixer::SDL3_mixer)
endif()
add_library(CNovels::Runtime ALIAS cne_runtime)
if(NOT CNE_ENTRY)
  set(CNE_ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/Src/Runtime/Main.cpp")
endif()
add_executable(cnovels_player "${CNE_ENTRY}")
if(WIN32)
  enable_language(RC)
  # Reserve room for the version and icon resources written to a copy of the Player at export time.
  set(cne_windows_reserve "${CMAKE_CURRENT_BINARY_DIR}/PlayerResources.reserve")
  string(REPEAT "0" 393216 cne_windows_resource_padding)
  file(CONFIGURE OUTPUT "${cne_windows_reserve}"
    CONTENT "CNOVELS_WINDOWS_RESOURCES_v1@cne_windows_resource_padding@" @ONLY)
  set(cne_windows_player_rc "${CMAKE_CURRENT_BINARY_DIR}/PlayerResources.rc")
  file(CONFIGURE OUTPUT "${cne_windows_player_rc}"
    CONTENT [=[LANGUAGE 0, 0
18981 RCDATA "@cne_windows_reserve@"
]=] @ONLY)
  set_property(SOURCE "${cne_windows_player_rc}" APPEND PROPERTY OBJECT_DEPENDS "${cne_windows_reserve}")
  target_sources(cnovels_player PRIVATE "${cne_windows_player_rc}")
endif()
get_filename_component(cne_entry_dir "${CNE_ENTRY}" DIRECTORY)
if(EXISTS "${cne_entry_dir}/game_start.cpp" AND NOT CNE_ENTRY MATCHES "game_start\\.cpp$")
  target_sources(cnovels_player PRIVATE "${cne_entry_dir}/game_start.cpp")
endif()
target_link_libraries(cnovels_player PRIVATE CNovels::Runtime)
if(CNE_STEAM_SDK)
  add_custom_command(TARGET cnovels_player POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:cne_steamworks>" "$<TARGET_FILE_DIR:cnovels_player>"
    VERBATIM)
endif()
set(cne_ui_fonts "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/UI")
file(GLOB cne_ui_font_files CONFIGURE_DEPENDS "${cne_ui_fonts}/*")
set(cne_license "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set_property(TARGET cnovels_player APPEND PROPERTY LINK_DEPENDS ${cne_ui_font_files} "${cne_license}")
add_custom_command(TARGET cnovels_player POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${cne_ui_fonts}" "$<TARGET_FILE_DIR:cnovels_player>/Resources/Fonts/UI"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${cne_license}" "$<TARGET_FILE_DIR:cnovels_player>/Resources/C-Novel-LICENSE.txt"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_BINARY_DIR}/Unicode-LICENSE.txt" "$<TARGET_FILE_DIR:cnovels_player>/Resources/Unicode-LICENSE.txt"
  VERBATIM)

if(BUILD_TESTING OR CNE_STUDIO)
  add_library(cne_studio_core STATIC
    Src/Studio/AssetStore.cpp Src/Studio/HierarchyEditing.cpp Src/Studio/InspectorEditing.cpp
    Src/Studio/MapPlacement.cpp Src/Studio/NovelChapter.cpp Src/Studio/PlaytestSnapshot.cpp Src/Studio/ProjectEditSession.cpp Src/Studio/ProjectSaveJournal.cpp
    Src/Studio/SceneEditing.cpp Src/Studio/WorkspaceLayout.cpp)
  target_link_libraries(cne_studio_core PUBLIC cne_world)
endif()

if(BUILD_TESTING)
  add_executable(cne_engine_baseline EXCLUDE_FROM_ALL Tests/EngineBaseline.cpp)
  target_link_libraries(cne_engine_baseline PRIVATE cne_studio_core)
endif()

set(cne_starter_project "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter")
file(GLOB_RECURSE cne_starter_files CONFIGURE_DEPENDS LIST_DIRECTORIES false "${cne_starter_project}/*")
set(cne_interaction_demo "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/Interaction-Demo")

if(CNE_STUDIO)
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
  foreach(target cnovels_player locked locked_tile_editor)
    if(TARGET ${target})
      target_link_options(${target} PRIVATE "LINKER:-headerpad_max_install_names")
    endif()
  endforeach()
endif()

if(BUILD_TESTING)
  add_executable(cne_world_tests Tests/WorldTests.cpp)
  target_link_libraries(cne_world_tests PRIVATE cne_studio_core)
  add_test(NAME cne_world_lighting COMMAND cne_world_tests "${cne_interaction_demo}" "${CMAKE_CURRENT_BINARY_DIR}/TestWorldAssets")
  add_executable(cne_responsive_ui_tests Tests/ResponsiveUiTests.cpp)
  target_link_libraries(cne_responsive_ui_tests PRIVATE cne_ui)
  add_test(NAME cne_responsive_ui COMMAND cne_responsive_ui_tests
    "${cne_interaction_demo}" "${cne_ui_fonts}" "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Starter/Assets/UI/inventory-grid.ui")
  add_executable(cne_tests Tests/ProjectTests.cpp)
  target_link_libraries(cne_tests PRIVATE cne_core)
  add_executable(cne_combat_tests Tests/CombatTests.cpp)
  target_link_libraries(cne_combat_tests PRIVATE cne_runtime)
  add_test(NAME cne_lua_combat COMMAND cne_combat_tests "${CMAKE_CURRENT_BINARY_DIR}/TestCombat")
  add_executable(cne_audio_tests Tests/AudioTests.cpp)
  target_link_libraries(cne_audio_tests PRIVATE cne_runtime)
  add_executable(cne_splash_tests Tests/StartupSplashTests.cpp)
  target_link_libraries(cne_splash_tests PRIVATE cne_runtime)
  add_test(NAME cne_player_splash COMMAND cne_splash_tests "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
  add_test(NAME cne_audio_source COMMAND cne_audio_tests "${CMAKE_CURRENT_BINARY_DIR}/audio-test.wav"
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/Audio")
  set_tests_properties(cne_audio_source PROPERTIES ENVIRONMENT "SDL_AUDIODRIVER=dummy" TIMEOUT 10)
  add_test(NAME cne_project COMMAND cne_tests "${cne_interaction_demo}" "${CMAKE_CURRENT_BINARY_DIR}/TestProject" "${cne_starter_project}")
  add_test(NAME cne_player_start COMMAND cnovels_player --project "${cne_starter_project}" --font "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf" --frames 2 --expect-scene startup)
  add_test(NAME cne_player_new_game COMMAND ${CMAKE_COMMAND}
    "-Dplayer=$<TARGET_FILE:cnovels_player>"
    "-Dproject=${cne_starter_project}"
    "-Dfont=${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf"
    "-Dscratch=${CMAKE_CURRENT_BINARY_DIR}/starter-state.json"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Starter.cmake")
  add_test(NAME cne_player_interactions COMMAND ${CMAKE_COMMAND}
    "-Dplayer=$<TARGET_FILE:cnovels_player>"
    "-Dproject=${cne_interaction_demo}"
    "-Dfont=${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf"
    "-Dscratch=${CMAKE_CURRENT_BINARY_DIR}/interaction-state.json"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Interactions.cmake")
  set_tests_properties(cne_player_start cne_player_new_game cne_player_interactions PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software" TIMEOUT 20)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME cne_named_build_profiles COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/NamedBuildProfiles.py")
    add_test(NAME cne_build_profile_runtime COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/BuildProfileRuntime.py" "${CMAKE_CURRENT_SOURCE_DIR}/Tools/cnovels"
      "$<TARGET_FILE:cnovels_player>" "${cne_starter_project}")
    if(TARGET cnovels_studio)
      add_test(NAME cne_agent_workflow COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/Tests/AgentWorkflow.py" "${CMAKE_CURRENT_SOURCE_DIR}/Tools/cnovels"
        "$<TARGET_FILE:cnovels_studio>" "$<TARGET_FILE:cnovels_player>"
        "${cne_starter_project}" "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Tutorials" "${cne_interaction_demo}")
      set_tests_properties(cne_agent_workflow PROPERTIES
        ENVIRONMENT "CNOVELS_PREPARE=$<TARGET_FILE:cnovels_prepare>;QT_QPA_PLATFORM=offscreen;SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy"
        TIMEOUT 90)
    endif()
    add_test(NAME cne_runtime_transactions COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/RuntimeTransactions.py" "$<TARGET_FILE:cnovels_player>"
      "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Tutorials/CratesAndBarricades" "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
    set_tests_properties(cne_runtime_transactions PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy"
      RUN_SERIAL TRUE TIMEOUT 60)
    add_test(NAME cne_compatibility_baseline COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompatibilityBaseline.py" "$<TARGET_FILE:cnovels_player>")
    set_tests_properties(cne_compatibility_baseline PROPERTIES
      ENVIRONMENT "CNOVELS_PREPARE=$<TARGET_FILE:cnovels_prepare>" TIMEOUT 60)
    add_test(NAME cne_project_preparation COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ProjectPreparation.py" "$<TARGET_FILE:cnovels_prepare>"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tools/cnovels" "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Tutorials")
    set_tests_properties(cne_project_preparation PROPERTIES TIMEOUT 30)
    add_test(NAME cne_gameplay_modules COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/GameplayModules.py" "$<TARGET_FILE:cnovels_prepare>"
      "$<TARGET_FILE:cnovels_player>" "${cne_interaction_demo}" "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
    set_tests_properties(cne_gameplay_modules PROPERTIES TIMEOUT 25)
    add_test(NAME cne_grid_migration COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/GridMigration.py" "${CMAKE_CURRENT_SOURCE_DIR}/Tools/cnovels"
      "$<TARGET_FILE:cnovels_prepare>" "$<TARGET_FILE:cnovels_player>"
      "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf" "${cne_interaction_demo}")
    set_tests_properties(cne_grid_migration PROPERTIES TIMEOUT 25)
    add_test(NAME cne_unity_scene_import COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/UnitySceneImport.py" "${CMAKE_CURRENT_SOURCE_DIR}/Tools/cnovels"
      "$<TARGET_FILE:cnovels_prepare>" "$<TARGET_FILE:cnovels_player>"
      "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf" "${cne_interaction_demo}")
    set_tests_properties(cne_unity_scene_import PROPERTIES TIMEOUT 25)
    add_test(NAME cne_unity_sprite_import COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/UnitySpriteImport.py" "${CMAKE_CURRENT_SOURCE_DIR}/Tools/cnovels"
      "$<TARGET_FILE:cnovels_prepare>" "${cne_interaction_demo}")
    set_tests_properties(cne_unity_sprite_import PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 25)
    add_test(NAME cne_release_novel COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ReleaseNovel.py" verify "$<TARGET_FILE:cnovels_player>"
      --template "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Tutorials/VisualNovel"
      --font "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
    set_tests_properties(cne_release_novel PROPERTIES TIMEOUT 30)
    add_test(NAME cne_release_hybrid COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ReleaseHybrid.py" verify "$<TARGET_FILE:cnovels_player>")
    set_tests_properties(cne_release_hybrid PROPERTIES TIMEOUT 30)
    if(UNIX)
      add_test(NAME cne_preview_transport COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/Tests/PreviewTransport.py" "$<TARGET_FILE:cnovels_player>"
        "${cne_starter_project}" "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
      set_tests_properties(cne_preview_transport PROPERTIES TIMEOUT 25)
      add_test(NAME cne_top_down_work COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TopDownWork.py" "$<TARGET_FILE:cnovels_player>"
        "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Tutorials/TopDownRPG" "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
      set_tests_properties(cne_top_down_work PROPERTIES TIMEOUT 60)
    endif()
    add_test(NAME cne_export_preparation COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ExportPreparation.py"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tools/cnovels" "$<TARGET_FILE:cnovels_prepare>"
      "$<TARGET_FILE:cnovels_player>" "${cne_starter_project}")
    set_tests_properties(cne_export_preparation PROPERTIES TIMEOUT 40)
    add_test(NAME cne_cross_export COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/BuildExport.py" "${CMAKE_CURRENT_SOURCE_DIR}/Tools/cnovels"
      "$<TARGET_FILE:cnovels_prepare>" "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Tutorials/TurnBasedBattle")
    set_tests_properties(cne_cross_export PROPERTIES RUN_SERIAL TRUE TIMEOUT 150)
    add_test(NAME cne_steam_publishing COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/SteamPublishing.py" "${CMAKE_CURRENT_SOURCE_DIR}/Tools/cnovels"
      "$<TARGET_FILE:cnovels_prepare>" "$<TARGET_FILE:cnovels_player>"
      "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Tutorials/VisualNovel"
      "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
    set_tests_properties(cne_steam_publishing PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy" TIMEOUT 35)
    add_test(NAME cne_novel_workflow COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/NovelWorkflow.py" "$<TARGET_FILE:cnovels_player>"
      "${cne_interaction_demo}" "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
    set_tests_properties(cne_novel_workflow PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy" TIMEOUT 25)
    add_test(NAME cne_novel_save_slots COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/NovelSaveSlots.py" "$<TARGET_FILE:cnovels_player>"
      "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Tutorials/VisualNovel"
      "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
    set_tests_properties(cne_novel_save_slots PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy" TIMEOUT 40)
    add_test(NAME cne_novel_interactive COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/NovelInteractive.py"
      "$<TARGET_FILE:cnovels_player>" "$<TARGET_FILE:cnovels_prepare>"
      "${CMAKE_CURRENT_SOURCE_DIR}/Templates/Tutorials/VisualNovel"
      "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
    set_tests_properties(cne_novel_interactive PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy" TIMEOUT 45)
    add_test(NAME cne_scene_validation COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tests/SceneValidation.py"
      "${CMAKE_CURRENT_SOURCE_DIR}/Tools/cnovels" "$<TARGET_FILE:cnovels_player>"
      "${cne_interaction_demo}" "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
    set_tests_properties(cne_scene_validation PROPERTIES
      ENVIRONMENT "CNOVELS_PREPARE=$<TARGET_FILE:cnovels_prepare>;SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy" TIMEOUT 20)
    add_test(NAME cne_game_screen COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/Tests/GameScreen.py"
      "$<TARGET_FILE:cnovels_player>" "$<TARGET_FILE:cnovels_prepare>" "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
    set_tests_properties(cne_game_screen PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy" TIMEOUT 30)
  endif()
endif()
