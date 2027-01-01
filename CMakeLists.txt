cmake_minimum_required(VERSION 3.22)
project(Downword VERSION 0.1.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Test Svg Network DBus PrintSupport)
find_package(ZLIB REQUIRED)

add_library(downword_core STATIC
    src/MainWindow.cpp
    src/WorkspaceCommands.cpp
    src/MainWindow.h
    src/DisplayPath.cpp
    src/DisplayPath.h
    src/Timing.h
    src/AppPreferences.cpp
    src/AppPreferences.h
    src/DocumentMetadata.cpp
    src/DocumentMetadata.h
    src/DocumentImages.cpp
    src/DocumentImages.h
    src/ImageEditing.cpp
    src/FileManager.cpp
    src/FileOperations.cpp
    src/FileOperations.h
    src/MediaFiles.cpp
    src/MediaFiles.h
    src/DocumentTab.cpp
    src/DocumentTab.h
    src/Editing.cpp
    src/Editing.h
    src/Export.cpp
    src/Export.h
    src/WorkspaceIndex.cpp
    src/WorkspaceIndex.h
    src/RecentsStore.cpp
    src/RecentsStore.h
    src/SpellChecker.cpp
    src/SpellChecker.h
    src/SettingsMirror.cpp
    src/SettingsMirror.h
    src/SingleInstance.cpp
    src/SingleInstance.h
    src/ai/Provider.cpp
    src/ai/Provider.h
    src/ai/SecretStore.cpp
    src/ai/SecretStore.h
    src/ai/Agent.cpp
    src/ai/Agent.h
    src/ai/AttachmentImport.cpp
    src/ai/AttachmentImport.h
    src/ai/ChatClient.cpp
    src/ai/ChatClient.h
    src/ai/ContextBudget.cpp
    src/ai/ContextBudget.h
    src/ai/Diff.cpp
    src/ai/Diff.h
    src/ai/DocumentTools.cpp
    src/ai/DocumentTools.h
    src/ai/ModelCatalog.cpp
    src/ai/ModelCatalog.h
    src/ai/Session.cpp
    src/ai/Session.h
    src/ai/Settings.cpp
    src/ai/Settings.h
    src/ai/Workspace.cpp
    src/ai/Workspace.h
    src/storage/Storage.cpp
    src/storage/Storage.h
    src/studio/StudioTheme.cpp
    src/studio/StudioTheme.h
    src/studio/StudioIcons.cpp
    src/studio/StudioIcons.h
    src/studio/StudioRail.cpp
    src/studio/StudioRail.h
    src/studio/StudioHeader.cpp
    src/studio/StudioHeader.h
    src/studio/StudioRibbon.cpp
    src/studio/StudioRibbon.h
    src/studio/StudioStatusBar.cpp
    src/studio/StudioStatusBar.h
    src/studio/Banner.cpp
    src/studio/Banner.h
    src/studio/EditorSurface.cpp
    src/studio/EditorSurface.h
    src/studio/StudioPaneComponents.cpp
    src/studio/StudioPaneComponents.h
    src/studio/DocumentsPane.cpp
    src/studio/DocumentsPane.h
    src/studio/QuickOpen.cpp
    src/studio/WorkspacePane.cpp
    src/studio/WorkspaceTree.cpp
    src/studio/DocumentPane.cpp
    src/studio/IdentityHeader.cpp
    src/studio/RenamePopover.cpp
    src/studio/WorkspacePane.h
    src/studio/WorkspaceTree.h
    src/studio/ContentsPane.cpp
    src/studio/ContentsPane.h
    src/studio/SearchPane.cpp
    src/studio/SearchPane.h
    src/studio/AssistantPane.cpp
    src/studio/AssistantPane.h
    src/studio/AssistantControls.cpp
    src/studio/AssistantControls.h
    src/studio/MessageView.cpp
    src/studio/MessageView.h
    src/studio/ChatComposer.cpp
    src/studio/ChatComposer.h
    src/studio/ChatList.cpp
    src/studio/ChatList.h
    src/studio/CheckpointsDialog.cpp
    src/studio/CheckpointsDialog.h
    src/studio/PreferencesControls.cpp
    src/studio/PreferencesControls.h
    src/studio/PreferencesSession.cpp
    src/studio/PreferencesSession.h
    src/studio/PreferencesView.cpp
    src/studio/PreferencesView.h
    src/studio/ProviderSettings.cpp
    src/studio/ProviderSettings.h
    src/studio/ModelPicker.cpp
    src/studio/ModelPicker.h
    src/markdown/Model.h
    src/markdown/Properties.h
    src/markdown/Navigation.cpp
    src/markdown/Navigation.h
    src/markdown/DocumentRenderer.cpp
    src/markdown/DocumentRenderer.h
    src/markdown/DocumentLayout.cpp
    src/markdown/DocumentLayout.h
    src/markdown/ImageCard.cpp
    src/markdown/ImageCard.h
    src/markdown/ImageSource.h
    src/markdown/Surfaces.cpp
    src/markdown/Surfaces.h
    src/markdown/Parser.cpp
    src/markdown/Parser.h
    src/markdown/Serializer.cpp
    src/markdown/Serializer.h
)
target_include_directories(downword_core PUBLIC src)
target_link_libraries(downword_core PUBLIC Qt6::Widgets Qt6::Svg Qt6::Network Qt6::DBus Qt6::PrintSupport ZLIB::ZLIB)

# Resources must be compiled into each executable, not the static library,
# so the linker includes them.
set(STUDIO_QRC src/studio/icons.qrc src/ai/models.qrc src/appicon.qrc)

add_executable(downword src/main.cpp ${STUDIO_QRC})
target_link_libraries(downword PRIVATE downword_core)
target_compile_definitions(downword PRIVATE APP_VERSION="${PROJECT_VERSION}")

include(GNUInstallDirs)
install(TARGETS downword RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/io.github.rb81.downword.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/io.github.rb81.downword.metainfo.xml
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
foreach(size 64 128 256 512)
    install(FILES packaging/icons/${size}.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps
            RENAME io.github.rb81.downword.png)
endforeach()
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/${PROJECT_NAME})

# Tests and developer tools; packaged builds pass -DBUILD_TESTING=OFF.
option(BUILD_TESTING "Build tests and developer tools" ON)
if(NOT BUILD_TESTING)
    return()
endif()

enable_testing()
add_executable(shell_test tests/ShellTest.cpp ${STUDIO_QRC})
target_link_libraries(shell_test PRIVATE downword_core Qt6::Test)
add_test(NAME shell COMMAND shell_test)
set_tests_properties(shell PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(markdown_test tests/MarkdownTest.cpp)
target_link_libraries(markdown_test PRIVATE downword_core Qt6::Test)
add_test(NAME markdown COMMAND markdown_test)
set_tests_properties(markdown PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Offscreen visual check: renders every block/inline type to PNG and dumps
# layout metrics for auditing the renderer.
# Run: QT_QPA_PLATFORM=offscreen ./build/visual_check <output-dir>
add_executable(visual_check tools/VisualCheck.cpp)
target_link_libraries(visual_check PRIVATE downword_core)

add_executable(table_test tests/TableTest.cpp)
target_link_libraries(table_test PRIVATE downword_core Qt6::Test)
add_test(NAME table COMMAND table_test)
set_tests_properties(table PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(editing_test tests/EditingTest.cpp ${STUDIO_QRC})
target_link_libraries(editing_test PRIVATE downword_core Qt6::Test)
add_test(NAME editing COMMAND editing_test)
set_tests_properties(editing PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Table editing gate: cell navigation, row/column commands, sort, delete
# (ports of the macOS TableEditingTests / TableNavigationTests).
add_executable(table_editing_test tests/TableEditingTest.cpp ${STUDIO_QRC})
target_link_libraries(table_editing_test PRIVATE downword_core Qt6::Test)
add_test(NAME tableedit COMMAND table_editing_test)
set_tests_properties(tableedit PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

# Storage gate: sessions, recovery drafts, per-document settings, cleanup
# (ports of the StorageMaintenanceTests).
add_executable(storage_test tests/StorageTest.cpp)
target_link_libraries(storage_test PRIVATE downword_core Qt6::Test)
add_test(NAME storage COMMAND storage_test)
set_tests_properties(storage PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Agent gate: the document tools, their structure checks, and the tool loop
# against a scripted model (ports of the AICoreTests).
add_executable(agent_test tests/AgentTest.cpp)
target_link_libraries(agent_test PRIVATE downword_core Qt6::Test)
add_test(NAME agent COMMAND agent_test)
set_tests_properties(agent PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# AI settings gate: provider profiles, keys, model lists and limits.
add_executable(ai_settings_test tests/AISettingsTest.cpp ${STUDIO_QRC})
target_link_libraries(ai_settings_test PRIVATE downword_core Qt6::Test)
add_test(NAME aisettings COMMAND ai_settings_test)
set_tests_properties(aisettings PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Navigation gate: outline extraction, literal search, recents store
# (ports of DocumentNavigationTests / RecentDocumentsTests).
add_executable(navigation_test tests/NavigationTest.cpp)
target_link_libraries(navigation_test PRIVATE downword_core Qt6::Test)
add_test(NAME navigation COMMAND navigation_test)
set_tests_properties(navigation PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Pane gate: sidebar pane interactions (documents, contents, search,
# workspace) driven through the real MainWindow offscreen.
add_executable(pane_test tests/PaneTest.cpp ${STUDIO_QRC})
target_link_libraries(pane_test PRIVATE downword_core Qt6::Test)
add_test(NAME panes COMMAND pane_test)
set_tests_properties(panes PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

# Assistant pane gate: conversations, changes, checkpoints, files.
add_executable(assistant_pane_test tests/AssistantPaneTest.cpp ${STUDIO_QRC})
target_link_libraries(assistant_pane_test PRIVATE downword_core Qt6::Test)
add_test(NAME assistantpane COMMAND assistant_pane_test)
set_tests_properties(assistantpane PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Renders the assistant in its various states to PNGs.
add_executable(assistant_shot tools/AssistantShot.cpp ${STUDIO_QRC})
target_include_directories(assistant_shot PRIVATE tests)
target_link_libraries(assistant_shot PRIVATE downword_core Qt6::Test)

# Clipboard gate: copy-as-Markdown, cut normalization, paste-as-Markdown.
add_executable(clipboard_test tests/ClipboardTest.cpp ${STUDIO_QRC})
target_link_libraries(clipboard_test PRIVATE downword_core Qt6::Test)
add_test(NAME clipboard COMMAND clipboard_test)
set_tests_properties(clipboard PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

# Surface gate: quote bands / accent bars and code surfaces vs the macOS
# drawing model (geometry from computeSurfaces + a paint smoke test).
add_executable(surfaces_test tests/SurfacesTest.cpp ${STUDIO_QRC})
target_link_libraries(surfaces_test PRIVATE downword_core Qt6::Test)
add_test(NAME surfaces COMMAND surfaces_test)
set_tests_properties(surfaces PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Performance gate: large-document budgets from .local/plan.md section 2b.
add_executable(perf_check tools/PerfCheck.cpp)
target_link_libraries(perf_check PRIVATE downword_core)
add_test(NAME perf COMMAND perf_check 300000)
set_tests_properties(perf PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

# Spacing gate: measures the painted gap between every ordered pair of objects.
add_executable(spacing_check tools/SpacingCheck.cpp)
target_link_libraries(spacing_check PRIVATE downword_core Qt6::Test)
add_test(NAME spacing COMMAND spacing_check)
set_tests_properties(spacing PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

# Layout after edits: the live document must match a fresh render.
add_executable(layout_test tests/LayoutTest.cpp ${STUDIO_QRC})
target_link_libraries(layout_test PRIVATE downword_core Qt6::Test)
add_test(NAME layout COMMAND layout_test)
set_tests_properties(layout PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

# Source mode gate (F1): canonical source on entry, write-as-typed save,
# re-render on leave, dirty tracking, plain-editor key behavior, chrome wiring.
add_executable(source_mode_test tests/SourceModeTest.cpp ${STUDIO_QRC})
target_link_libraries(source_mode_test PRIVATE downword_core Qt6::Test)
add_test(NAME sourcemode COMMAND source_mode_test)
set_tests_properties(sourcemode PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

# Assistant gate (F2, pane + providers + chat scope): catalog vs macOS
# defaults, wire shapes, response parsing, secret store, chat client
# end-to-end against a loopback mock server, and the pane chat flow.
add_executable(assistant_test tests/AssistantTest.cpp ${STUDIO_QRC})
target_link_libraries(assistant_test PRIVATE downword_core Qt6::Test)
add_test(NAME assistant COMMAND assistant_test)
set_tests_properties(assistant PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

# Studio screenshot tool: renders the full app chrome to a PNG.
add_executable(studio_shot tools/StudioShot.cpp ${STUDIO_QRC})
target_link_libraries(studio_shot PRIVATE downword_core)

# Live edits: what the assistant writes into an open document, its undo step,
# its rollback, and the lock that keeps other edits out meanwhile.
add_executable(live_edit_test tests/LiveEditTest.cpp ${STUDIO_QRC})
target_link_libraries(live_edit_test PRIVATE downword_core Qt6::Test)
add_test(NAME liveedit COMMAND live_edit_test)
set_tests_properties(liveedit PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

# Workspace gate: attachments, and turns run against a real document with a
# scripted model: live edits, versions, retry, chats and what is saved.
add_executable(workspace_test tests/WorkspaceTest.cpp ${STUDIO_QRC})
target_link_libraries(workspace_test PRIVATE downword_core Qt6::Test)
add_test(NAME workspace COMMAND workspace_test)
set_tests_properties(workspace PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

# Preferences gate: stored defaults, the Settings page's staged edits, and
# restyling and mirroring open documents.
add_executable(preferences_test tests/PreferencesTest.cpp ${STUDIO_QRC})
target_link_libraries(preferences_test PRIVATE downword_core Qt6::Test)
add_test(NAME preferences COMMAND preferences_test)
set_tests_properties(preferences PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(settings_view_test tests/SettingsViewTest.cpp ${STUDIO_QRC})
target_link_libraries(settings_view_test PRIVATE downword_core Qt6::Test)
add_test(NAME settingsview COMMAND settings_view_test)
set_tests_properties(settingsview PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Session gate: recovery, what is remembered for each document, and what
# comes back at launch.
add_executable(session_test tests/SessionTest.cpp ${STUDIO_QRC})
target_link_libraries(session_test PRIVATE downword_core Qt6::Test)
add_test(NAME session COMMAND session_test)
set_tests_properties(session PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

# Workspace index gate: listing, ranking and searching a folder's documents,
# and what links point to.
add_executable(workspace_index_test tests/WorkspaceIndexTest.cpp)
target_link_libraries(workspace_index_test PRIVATE downword_core Qt6::Test)
add_test(NAME workspaceindex COMMAND workspace_index_test)
set_tests_properties(workspaceindex PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Files gate: renaming, moving and copying documents with their media, and what
# follows them.
add_executable(files_test tests/FilesTest.cpp ${STUDIO_QRC})
target_link_libraries(files_test PRIVATE downword_core Qt6::Test)
add_test(NAME files COMMAND files_test)
set_tests_properties(files PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Images gate: local and web images, what stands in for the rest, exports.
add_executable(images_test tests/ImagesTest.cpp ${STUDIO_QRC})
target_link_libraries(images_test PRIVATE downword_core Qt6::Test)
add_test(NAME images COMMAND images_test)
set_tests_properties(images PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

# Spelling gate: what is checked and marked, with a stand-in for Hunspell.
add_library(fake_hunspell MODULE tests/FakeHunspell.cpp)
add_executable(spelling_test tests/SpellingTest.cpp ${STUDIO_QRC})
target_link_libraries(spelling_test PRIVATE downword_core Qt6::Test)
target_compile_definitions(spelling_test PRIVATE FAKE_HUNSPELL="$<TARGET_FILE:fake_hunspell>")
add_dependencies(spelling_test fake_hunspell)
add_test(NAME spelling COMMAND spelling_test)
set_tests_properties(spelling PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Each test keeps its settings and data in the build folder, away from the
# user's own.
get_property(all_tests DIRECTORY PROPERTY TESTS)
foreach(name IN LISTS all_tests)
    set_property(TEST ${name} APPEND PROPERTY ENVIRONMENT
        "XDG_DATA_HOME=${CMAKE_BINARY_DIR}/test-data/${name}/data"
        "XDG_CONFIG_HOME=${CMAKE_BINARY_DIR}/test-data/${name}/config")
endforeach()
