find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Concurrent Xml)

add_library(cne_qt_studio_ui STATIC
  AssetEditor.cpp AssetFileHistory.cpp AssetStorePanel.cpp AssetTree.cpp BuildPanel.cpp HierarchyPanel.cpp InspectorControls.cpp InspectorPanel.cpp InteractionEditor.cpp MapCanvas.cpp NovelTextEditor.cpp ProjectCreationPage.cpp ProjectLauncher.cpp
  FrameProfiler.cpp GameView.cpp RoomPanel.cpp SmartTileEditor.cpp StudioAgent.cpp StudioComponentFiles.cpp StudioMapEditor.cpp StudioStartup.cpp StudioTheme.cpp StudioTilePalette.cpp StudioTranslator.cpp StudioWindow.cpp TileAtlasModel.cpp UiEditor.cpp Workspace.cpp)
target_link_libraries(cne_qt_studio_ui PUBLIC cne_studio_core cne_ui SDL3_ttf::SDL3_ttf Qt6::Widgets Qt6::Concurrent Qt6::Xml PRIVATE cne_project_preparation cne_scripting)
if(APPLE)
  target_sources(cne_qt_studio_ui PRIVATE AssetStoreWebView.mm)
  set_target_properties(cne_qt_studio_ui PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
  target_compile_options(cne_qt_studio_ui PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
  target_link_libraries(cne_qt_studio_ui PRIVATE "-framework WebKit" "-framework AppKit")
endif()
file(GLOB default_room_kit CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/Assets/Studio/Room-Kits/Default/*")
qt_add_resources(cne_qt_studio_ui "studio_launcher"
  PREFIX "/studio"
  BASE "${PROJECT_SOURCE_DIR}/Assets/Studio"
  FILES
    "${PROJECT_SOURCE_DIR}/Assets/Studio/AppIcon.png"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Flags/gb.png"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Flags/ru.png"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Flags/es.png"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Flags/fr.png"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Flags/de.png"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Onboarding/Redmoon/en.png"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Onboarding/Redmoon/ru.png"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Onboarding/Redmoon/es.png"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Onboarding/Redmoon/fr.png"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Onboarding/Redmoon/de.png"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Translations/en.json"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Translations/es.json"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Translations/fr.json"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Translations/de.json"
    ${default_room_kit})

set(launcher_sprite_dir "${PROJECT_SOURCE_DIR}/Assets/Asset-Store/Redmoon-Games/Locked-Sprites/1.0.0/Content/Dialogues/redmoon/poses")
qt_add_resources(cne_qt_studio_ui "studio_launcher_mascot"
  PREFIX "/studio/launcher"
  BASE "${launcher_sprite_dir}"
  FILES "${launcher_sprite_dir}/thigh-up-a01-wave.png")

qt_add_executable(cnovels_studio WIN32 MACOSX_BUNDLE Main.cpp)
target_link_libraries(cnovels_studio PRIVATE cne_qt_studio_ui)
target_compile_definitions(cnovels_studio PRIVATE CNE_STUDIO_VERSION="${PROJECT_VERSION}")
set_target_properties(cnovels_studio PROPERTIES
  OUTPUT_NAME C-Novel-Studio
  MACOSX_BUNDLE_GUI_IDENTIFIER com.cnovels.studio.qt
  MACOSX_BUNDLE_BUNDLE_NAME "C-Novel Studio"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
  MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}")
add_dependencies(cnovels_studio cnovels_player)

if(APPLE)
  add_dependencies(cnovels_studio cnovels_prepare)
  set(studio_icons
    "${PROJECT_SOURCE_DIR}/Assets/Studio/AppIcon.icns"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Assets.car")
  set_source_files_properties(${studio_icons} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  target_sources(cnovels_studio PRIVATE ${studio_icons})
  set_target_properties(cnovels_studio PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/Assets/Studio/Info.plist.in")
  target_link_options(cnovels_studio PRIVATE "LINKER:-headerpad_max_install_names")
  set_property(TARGET cnovels_studio APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:cnovels_player>")
  add_custom_command(TARGET cnovels_studio POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "$<TARGET_FILE:cnovels_player>" "$<TARGET_FILE_DIR:cnovels_studio>/"
    VERBATIM)
  set(studio_resources "$<TARGET_BUNDLE_DIR:cnovels_studio>/Contents/Resources")
else()
  set(studio_resources "$<TARGET_FILE_DIR:cnovels_studio>/Resources")
endif()
set(asset_store "${PROJECT_SOURCE_DIR}/Assets/Asset-Store")
file(GLOB_RECURSE asset_packages CONFIGURE_DEPENDS LIST_DIRECTORIES false "${asset_store}/*")
set(tutorials "${PROJECT_SOURCE_DIR}/Templates/Tutorials")
file(GLOB_RECURSE tutorial_files CONFIGURE_DEPENDS LIST_DIRECTORIES false "${tutorials}/*")
set(studio_ui_templates "${PROJECT_SOURCE_DIR}/Assets/Studio/Ui-Templates")
set(ui_templates
  "${cne_starter_project}/Assets/UI/start-menu.ui"
  "${studio_ui_templates}/hud.ui"
  "${studio_ui_templates}/dialogue.ui"
  "${studio_ui_templates}/radio.ui"
  "${studio_ui_templates}/game-ui.rcss")
set(studio_notices "${PROJECT_SOURCE_DIR}/UNLICENSE" "${PROJECT_SOURCE_DIR}/NOTICE.md")
set_property(TARGET cnovels_studio APPEND PROPERTY LINK_DEPENDS
  ${asset_packages} ${cne_ui_font_files} ${cne_starter_files} ${tutorial_files} ${ui_templates} ${studio_notices})
add_custom_command(TARGET cnovels_studio POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -rf "${studio_resources}/Asset-Store"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${asset_store}" "${studio_resources}/Asset-Store"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/Assets/Fonts" "${studio_resources}/Fonts"
  COMMAND ${CMAKE_COMMAND} -E rm -rf "${studio_resources}/Starter"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${cne_starter_project}" "${studio_resources}/Starter"
  COMMAND ${CMAKE_COMMAND} -E rm -rf "${studio_resources}/Tutorials"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${tutorials}" "${studio_resources}/Tutorials"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${studio_resources}/Ui-Templates"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ui_templates} "${studio_resources}/Ui-Templates"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${studio_notices} "${studio_resources}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${studio_resources}/Starter/Assets/Fonts"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${PROJECT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf"
    "${PROJECT_SOURCE_DIR}/Assets/Fonts/Montserrat-OFL.txt"
    "${studio_resources}/Starter/Assets/Fonts"
  VERBATIM)

if(BUILD_TESTING)
  find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
  add_executable(cne_qt_studio_tests "${PROJECT_SOURCE_DIR}/Tests/QtStudioTests.cpp")
  target_link_libraries(cne_qt_studio_tests PRIVATE cne_qt_studio_ui Qt6::Test)
  add_dependencies(cne_qt_studio_tests cnovels_player)
  set_property(TARGET cne_qt_studio_tests APPEND PROPERTY LINK_DEPENDS ${tutorial_files} ${asset_packages})
  add_custom_command(TARGET cne_qt_studio_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_FILE_DIR:cne_qt_studio_tests>/Resources/Tutorials"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${tutorials}" "$<TARGET_FILE_DIR:cne_qt_studio_tests>/Resources/Tutorials"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${asset_store}" "$<TARGET_FILE_DIR:cne_qt_studio_tests>/Resources/Asset-Store"
    VERBATIM)
  add_test(NAME cne_qt_studio_workflow COMMAND cne_qt_studio_tests
    "${cne_interaction_demo}" "${PROJECT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf" "${asset_store}")
  add_test(NAME cne_qt_novel_draft COMMAND cne_qt_studio_tests
    "${cne_interaction_demo}" "${PROJECT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf" "${asset_store}" --novel-draft-only)
  add_test(NAME cne_qt_first_launch COMMAND cne_qt_studio_tests --first-launch-only)
  add_test(NAME cne_qt_canvas_creation COMMAND cne_qt_studio_tests --canvas-creation-only)
  add_test(NAME cne_qt_tutorial_project COMMAND cne_qt_studio_tests
    --tutorial-only "${PROJECT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
  add_test(NAME cne_qt_top_down_rpg_tutorial COMMAND cne_qt_studio_tests --top-down-rpg-only)
  add_test(NAME cne_qt_gameplay_tutorial COMMAND cne_qt_studio_tests
    --gameplay-only "${PROJECT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
  add_test(NAME cne_qt_map_props_tutorial COMMAND cne_qt_studio_tests
    --map-props-only "${PROJECT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
  add_test(NAME cne_qt_project_audio COMMAND cne_qt_studio_tests --project-audio-only "${cne_interaction_demo}")
  add_test(NAME cne_qt_build_profiles COMMAND cne_qt_studio_tests --build-profiles-only "${PROJECT_SOURCE_DIR}/Templates/Tutorials/TurnBasedBattle")
  add_test(NAME cne_qt_frame_profiler COMMAND cne_qt_studio_tests --frame-profiler-only
    "${cne_interaction_demo}" "${PROJECT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf")
  set_tests_properties(cne_qt_studio_workflow cne_qt_novel_draft cne_qt_first_launch cne_qt_canvas_creation cne_qt_tutorial_project cne_qt_top_down_rpg_tutorial cne_qt_gameplay_tutorial cne_qt_map_props_tutorial cne_qt_project_audio cne_qt_build_profiles PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy"
    TIMEOUT 20)
  set_tests_properties(cne_qt_studio_workflow PROPERTIES TIMEOUT 60)
  set_tests_properties(cne_qt_frame_profiler PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy"
    TIMEOUT 30)
  add_executable(cne_scene_save_tests "${PROJECT_SOURCE_DIR}/Tests/SceneSaveTests.cpp")
  target_link_libraries(cne_scene_save_tests PRIVATE cne_qt_studio_ui)
  add_test(NAME cne_linked_scene_recovery COMMAND cne_scene_save_tests "${cne_interaction_demo}")
  set_tests_properties(cne_linked_scene_recovery PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy"
    TIMEOUT 20)
  add_executable(cne_room_tests "${PROJECT_SOURCE_DIR}/Tests/RoomTests.cpp")
  target_link_libraries(cne_room_tests PRIVATE cne_qt_studio_ui Qt6::Test)
  add_test(NAME cne_rooms_workflow COMMAND cne_room_tests "${cne_starter_project}")
  set_tests_properties(cne_rooms_workflow PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy" TIMEOUT 30)
endif()
set(agent_command_spec_path "${PROJECT_SOURCE_DIR}/Tools/AgentCommands.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${agent_command_spec_path}")
file(READ "${agent_command_spec_path}" agent_command_spec)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/AgentCommands.hpp" CONTENT
  "inline constexpr auto agentCommandSpec=R\"cnagent(@agent_command_spec@)cnagent\";\n" @ONLY)
target_include_directories(cne_qt_studio_ui PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
