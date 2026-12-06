find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Concurrent Xml)

add_library(cne_qt_studio_ui STATIC
  AssetEditor.cpp AssetStorePanel.cpp HierarchyPanel.cpp InspectorControls.cpp InspectorPanel.cpp InteractionEditor.cpp MapCanvas.cpp ProjectLauncher.cpp
  GameView.cpp StudioAgent.cpp StudioTheme.cpp StudioWindow.cpp TileAtlasModel.cpp UiEditor.cpp Workspace.cpp ../WorkspaceLayout.cpp)
target_link_libraries(cne_qt_studio_ui PUBLIC cne_studio_core cne_ui Qt6::Widgets Qt6::Concurrent Qt6::Xml)
qt_add_resources(cne_qt_studio_ui "studio_launcher"
  PREFIX "/studio"
  BASE "${PROJECT_SOURCE_DIR}/Assets/Studio"
  FILES "${PROJECT_SOURCE_DIR}/Assets/Studio/AppIcon.png")

qt_add_executable(cnovels_studio_qt WIN32 MACOSX_BUNDLE Main.cpp)
target_link_libraries(cnovels_studio_qt PRIVATE cne_qt_studio_ui)
target_compile_definitions(cnovels_studio_qt PRIVATE CNE_STUDIO_VERSION="${PROJECT_VERSION}")
set_target_properties(cnovels_studio_qt PROPERTIES
  OUTPUT_NAME C-Novel-Studio-Qt
  MACOSX_BUNDLE_GUI_IDENTIFIER com.cnovels.studio.qt
  MACOSX_BUNDLE_BUNDLE_NAME C-Novel-Studio-Qt
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
  MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}")
add_dependencies(cnovels_studio_qt cnovels_player)

if(APPLE)
  set(studio_icons
    "${PROJECT_SOURCE_DIR}/Assets/Studio/AppIcon.icns"
    "${PROJECT_SOURCE_DIR}/Assets/Studio/Assets.car")
  set_source_files_properties(${studio_icons} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  target_sources(cnovels_studio_qt PRIVATE ${studio_icons})
  set_target_properties(cnovels_studio_qt PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/Assets/Studio/Info.plist.in")
  target_link_options(cnovels_studio_qt PRIVATE "LINKER:-headerpad_max_install_names")
  set_property(TARGET cnovels_studio_qt APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:cnovels_player>")
  add_custom_command(TARGET cnovels_studio_qt POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "$<TARGET_FILE:cnovels_player>" "$<TARGET_FILE_DIR:cnovels_studio_qt>/"
    VERBATIM)
  set(studio_resources "$<TARGET_BUNDLE_DIR:cnovels_studio_qt>/Contents/Resources")
else()
  set(studio_resources "$<TARGET_FILE_DIR:cnovels_studio_qt>/Resources")
endif()
set(asset_store "${PROJECT_SOURCE_DIR}/Assets/Asset-Store")
file(GLOB_RECURSE asset_packages CONFIGURE_DEPENDS LIST_DIRECTORIES false "${asset_store}/*")
set_property(TARGET cnovels_studio_qt APPEND PROPERTY LINK_DEPENDS ${asset_packages} ${cne_ui_font_files})
add_custom_command(TARGET cnovels_studio_qt POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -rf "${studio_resources}/Asset-Store"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${asset_store}" "${studio_resources}/Asset-Store"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/Assets/Fonts" "${studio_resources}/Fonts"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/Templates/Starter" "${studio_resources}/Starter"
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
  add_test(NAME cne_qt_studio_workflow COMMAND cne_qt_studio_tests
    "${PROJECT_SOURCE_DIR}/Templates/Starter" "${PROJECT_SOURCE_DIR}/Assets/Fonts/Montserrat-Regular.ttf" "${asset_store}")
  set_tests_properties(cne_qt_studio_workflow PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;SDL_AUDIODRIVER=dummy"
    TIMEOUT 20)
endif()
