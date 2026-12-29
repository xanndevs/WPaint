cmake_minimum_required(VERSION 3.21)
project(WPaint VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Svg)
qt_standard_project_setup()

# So the install tree can be laid out the way a desktop expects rather than with
# paths typed out by hand. CMAKE_INSTALL_BINDIR is `bin`, which is what the
# target install below used unconditionally, so the default layout is unchanged.
include(GNUInstallDirs)

qt_add_executable(wpaint
    src/main.cpp
    resources.qrc
    src/Theme.cpp
    src/FluentCombo.cpp
    src/FluentToast.cpp
    src/FluentSlider.cpp
    src/FileDropDialog.cpp
    src/FluentSwitch.cpp
    src/ColorState.cpp
    src/ColorDialog.cpp
    src/PaletteEditor.cpp
    src/PalettePresetCombo.cpp
    src/PalettePresets.cpp
    src/LayersPanel.cpp
    src/Tool.cpp
    src/CanvasView.cpp
    src/SizeSliderPanel.cpp
    src/CopilotPanel.cpp
    src/ResizeDialog.cpp
    src/Settings.cpp
    src/SettingsDialog.cpp
    src/SettingsRow.cpp
    src/ShortcutEdit.cpp
    src/Shortcuts.cpp
    src/SettingsPage.cpp
    src/SettingsSwatchButton.cpp
    src/MainWindow.cpp
)

add_library(wpaint_core STATIC
    src/LayerStack.cpp
    src/DrawingUtils.cpp
    src/Commands.cpp
    src/SelectionShape.cpp
    src/ShapeKit.cpp
    src/RasterOps.cpp
    src/EditorDocument.cpp
    src/AgentApi.cpp
    src/Skill.cpp
    skills.qrc
)
target_include_directories(wpaint_core PUBLIC src)
target_link_libraries(wpaint_core PUBLIC Qt6::Core Qt6::Gui)
target_compile_definitions(wpaint_core PUBLIC
    WP_VERSION="${PROJECT_VERSION}"
    WP_APP_NAME="${PROJECT_NAME}"
)

qt_add_executable(wpaint_cli src/wpaint_cli.cpp)
set_target_properties(wpaint_cli PROPERTIES OUTPUT_NAME wpaint-cli)
target_link_libraries(wpaint_cli PRIVATE wpaint_core Qt6::Core Qt6::Gui)

qt_add_executable(wpaint_mcp src/wpaint_mcp.cpp)
set_target_properties(wpaint_mcp PROPERTIES OUTPUT_NAME wpaint-mcp)
target_link_libraries(wpaint_mcp PRIVATE wpaint_core Qt6::Core Qt6::Gui)

target_include_directories(wpaint PRIVATE src)

target_link_libraries(wpaint PRIVATE wpaint_core Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(wpaint PRIVATE -Wall -Wextra)
    target_compile_options(wpaint_core PRIVATE -Wall -Wextra)
    target_compile_options(wpaint_cli PRIVATE -Wall -Wextra)
    target_compile_options(wpaint_mcp PRIVATE -Wall -Wextra)
endif()

install(TARGETS wpaint wpaint_cli wpaint_mcp RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# What makes "Open with WPaint" exist. The desktop entry is the whole of it: a
# file manager offers an application because the desktop knows the application
# claims that file type, and it launches it by running `wpaint %F`. The icon has
# to be in the icon theme for the entry to be worth picking, and it is the same
# file the app loads at runtime, so the two cannot drift.
#
# For a build you are not installing, copy the entry to
# ~/.local/share/applications/io.github.xanndevs.WPaint.desktop and run
# update-desktop-database.
install(FILES packaging/io.github.xanndevs.WPaint.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES assets/wpaint.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
        RENAME io.github.xanndevs.WPaint.svg)
install(FILES packaging/io.github.xanndevs.WPaint.metainfo.xml
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)

# Bundles the Qt runtime next to the binary, which is what makes a relocatable
# tarball or AppImage possible. `cmake --install` alone only copies the
# executable, so without this the app links the system Qt and stops working on
# any machine that does not have the same one. Storage packages that supply Qt
# from a runtime (Snap, Flatpak) turn this off.
option(WPAINT_DEPLOY_QT "Bundle the Qt runtime with the installed application" ON)
if(WPAINT_DEPLOY_QT)
    qt_generate_deploy_app_script(
        TARGET wpaint
        OUTPUT_SCRIPT deploy_script
        NO_TRANSLATIONS
    )

    install(SCRIPT ${deploy_script})
endif()
