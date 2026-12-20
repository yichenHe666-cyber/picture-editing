cmake_minimum_required(VERSION 3.24)
# Windows-only C++20 / Qt6 build. The only C sources are the vendored zlib files
# under third_party/, which is why the C language is enabled at all.
project(picture-editing VERSION 0.13.5 LANGUAGES C CXX)
if(NOT WIN32)
  message(FATAL_ERROR "picture-editing targets Windows only.")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Svg Concurrent Network Test Multimedia MultimediaWidgets)
qt_standard_project_setup()
add_subdirectory(features/ai-text)
set(CORE app/settings.cpp app/model.cpp app/videoproject.cpp app/imageset.cpp app/detector.cpp app/table_detector.cpp app/layout.cpp app/fonts.cpp)
set(UI app/agentserver.cpp app/ui.cpp app/i18n.cpp app/canvas.cpp app/editor.cpp app/inlinenoteedit.cpp app/overlay.cpp app/controller.cpp app/explosion.cpp app/settingsdialog.cpp app/projectfiles.cpp app/guide.cpp app/autostart.cpp app/ocr.cpp app/capturesession.cpp app/capturetoolbar.cpp app/pinwindow.cpp app/ocrdialog.cpp app/scrollstitch.cpp app/scrollpng.cpp app/scrollcapture.cpp)
set(PLATFORM app/platform_win.cpp app/windowscapture.cpp app/ocr_win.cpp)
add_library(h2d_core STATIC ${CORE})
target_include_directories(h2d_core PUBLIC app features/ai-text/include)
target_compile_definitions(h2d_core PUBLIC EDITHERE_VERSION="${PROJECT_VERSION}")
target_link_libraries(h2d_core PUBLIC Qt6::Gui)
add_library(h2d_agent STATIC app/agentprotocol.cpp app/agentconnection.cpp app/agentlaunch.cpp app/localauth.cpp)
target_include_directories(h2d_agent PUBLIC app)
target_link_libraries(h2d_agent PUBLIC Qt6::Core Qt6::Network)
target_link_libraries(h2d_agent PRIVATE advapi32)
add_library(h2d_diagnostics STATIC app/diagnostics.cpp)
target_include_directories(h2d_diagnostics PUBLIC app)
target_link_libraries(h2d_diagnostics PUBLIC Qt6::Core)
add_library(edithere_zlib STATIC third_party/zlib/adler32.c third_party/zlib/crc32.c
  third_party/zlib/deflate.c third_party/zlib/trees.c third_party/zlib/zutil.c)
set_target_properties(edithere_zlib PROPERTIES AUTOMOC OFF POSITION_INDEPENDENT_CODE ON)
target_include_directories(edithere_zlib PUBLIC third_party/zlib)
target_compile_definitions(edithere_zlib PUBLIC Z_SOLO)
add_library(h2d_ui STATIC ${UI} ${PLATFORM} app/platform.h app/tesseract.cpp app/videoplayback.cpp)
target_sources(h2d_ui PRIVATE app/diagnosticspage.cpp)
target_sources(h2d_ui PRIVATE app/aifeedbacksnapshot.cpp)
target_link_libraries(h2d_ui PUBLIC h2d_ai_text)
target_include_directories(h2d_ui PUBLIC app)
target_link_libraries(h2d_ui PUBLIC h2d_agent h2d_core Qt6::Widgets Qt6::Svg Qt6::Concurrent Qt6::Network Qt6::Multimedia Qt6::MultimediaWidgets)
target_link_libraries(h2d_ui PRIVATE edithere_zlib)
target_link_libraries(h2d_ui PUBLIC h2d_diagnostics)
# Desktop and Web consume these same semantic SVGs. They are embedded, so an
# installed editor has no dependency on the source tree or a running web service.
file(GLOB UI_ICON_SVGS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/ui-icons/icons/*.svg")
qt_add_resources(h2d_ui ui_icons
  PREFIX "/ui-icons"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/ui-icons"
  FILES assets/ui-icons/manifest.json ${UI_ICON_SVGS})
# The menu bar icon is drawn from the brand vector rather than from the raster app
# icon set: AppKit tints status images and keeps only the alpha channel, so the
# symbol has to be rendered at the device scale instead of scaled up from a PNG.
qt_add_resources(h2d_ui brand_symbol
  PREFIX "/brand"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons"
  FILES
    assets/icons/picture-editing.svg
    assets/icons/picture-editing.png
    assets/icons/picture-editing-256.png
    assets/icons/picture-editing-128.png
    assets/icons/picture-editing-64.png
    assets/icons/picture-editing-32.png
    assets/icons/picture-editing-24.png
    assets/icons/picture-editing-16.png
    assets/icons/ai-badge.png)
# Windows.Media.Ocr is driven in-process through combase.dll's WinRT ABI.
target_link_libraries(h2d_ui PRIVATE user32 gdi32 dwmapi d3d11 dxgi ole32 oleaut32 uuid advapi32 wintrust crypt32 bcrypt)
qt_add_executable(picture-editing WIN32 app/main.cpp)
target_link_libraries(picture-editing PRIVATE h2d_ui)
# The agent CLI also hosts the stdio MCP server and the image-set manifest tool,
# which used to be separate Node.js scripts.
set(CLI_COMMANDS app/cli_mcp.cpp app/cli_imageset.cpp)
qt_add_executable(picture-editing-cli app/cli.cpp ${CLI_COMMANDS})
set_target_properties(picture-editing-cli PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(picture-editing-cli PRIVATE h2d_core h2d_agent h2d_diagnostics)
target_compile_definitions(picture-editing-cli PRIVATE EDITHERE_VERSION="${PROJECT_VERSION}")
# Interface translations. Simplified Chinese is the source language written in the
# code, so only English and Traditional Chinese need a .ts. The Linguist tools compile
# them when they are installed; the minimal Qt used by CI has no Linguist, which is why
# the compiled .qm files are committed under app/translations/built and used as the
# fallback.
find_package(Qt6 QUIET COMPONENTS LinguistTools)
if(Qt6LinguistTools_FOUND)
  qt_add_translations(picture-editing TS_FILES
    app/translations/edithere_en.ts
    app/translations/edithere_zh_TW.ts)
else()
  message(STATUS "Qt Linguist tools not found; embedding the prebuilt translations.")
  qt_add_resources(picture-editing app_translations
    PREFIX "/i18n"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/app/translations/built"
    FILES
      app/translations/built/edithere_en.qm
      app/translations/built/edithere_zh_TW.qm)
endif()
enable_language(RC)
configure_file(packaging/edithere.rc.in "${CMAKE_CURRENT_BINARY_DIR}/edithere.rc" @ONLY)
target_sources(picture-editing PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/edithere.rc")
target_compile_definitions(h2d_ui PUBLIC EDITHERE_VERSION="${PROJECT_VERSION}")
# Package the version of the successfully linked executable, not just the latest configuration.
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/version-configured.txt" CONTENT "${PROJECT_VERSION}\n")
add_custom_command(TARGET picture-editing POST_BUILD
  BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/version.txt"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${CMAKE_CURRENT_BINARY_DIR}/version-configured.txt" "${CMAKE_CURRENT_BINARY_DIR}/version.txt"
  VERBATIM)
enable_testing()
qt_add_executable(imageset_tests tests/imageset_test.cpp)
target_link_libraries(imageset_tests PRIVATE h2d_ui Qt6::Test)
set_target_properties(imageset_tests PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME image-set COMMAND imageset_tests -platform offscreen)

qt_add_executable(ai_feedback_tests features/ai-text/tests/aifeedback_test.cpp)
target_link_libraries(ai_feedback_tests PRIVATE h2d_ui Qt6::Test)
set_target_properties(ai_feedback_tests PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME ai-feedback COMMAND ai_feedback_tests)
qt_add_executable(ai_instructions_tests features/ai-text/tests/aiinstructionsdialog_test.cpp)
target_link_libraries(ai_instructions_tests PRIVATE h2d_ui Qt6::Test)
set_target_properties(ai_instructions_tests PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME ai-instructions COMMAND ai_instructions_tests -platform offscreen)

qt_add_executable(video_project_tests tests/video_project_test.cpp)
target_link_libraries(video_project_tests PRIVATE h2d_core Qt6::Test)
add_dependencies(video_project_tests picture-editing-cli)
set_target_properties(video_project_tests PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME video-project COMMAND video_project_tests)
qt_add_executable(video_ui_tests tests/video_ui_test.cpp)
target_link_libraries(video_ui_tests PRIVATE h2d_ui Qt6::Test)
set_target_properties(video_ui_tests PROPERTIES WIN32_EXECUTABLE FALSE)
qt_add_resources(video_ui_tests video_ui_test_translations
  PREFIX "/i18n"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/app/translations/built"
  FILES app/translations/built/edithere_en.qm)
add_test(NAME video-ui COMMAND video_ui_tests -platform offscreen)
set_tests_properties(video-ui PROPERTIES TIMEOUT 120)
# The C++ MCP server and image-set tool, exercised through the real CLI binary.
qt_add_executable(cli_tools_tests tests/cli_tools_test.cpp)
target_link_libraries(cli_tools_tests PRIVATE h2d_core Qt6::Test)
set_target_properties(cli_tools_tests PROPERTIES WIN32_EXECUTABLE FALSE)
target_compile_definitions(cli_tools_tests PRIVATE CLI_PATH="$<TARGET_FILE:picture-editing-cli>")
add_dependencies(cli_tools_tests picture-editing-cli)
add_test(NAME cli-tools COMMAND cli_tools_tests)
set_tests_properties(cli-tools PROPERTIES TIMEOUT 60)
qt_add_executable(agent_cli_tests tests/agent_cli_test.cpp)
target_link_libraries(agent_cli_tests PRIVATE h2d_ui Qt6::Test)
set_target_properties(agent_cli_tests PROPERTIES WIN32_EXECUTABLE FALSE)
# Run the production CLI implementation under Qt's standard-paths test mode,
# so online tests cannot send requests to a user's installed EditHere instance.
qt_add_executable(edithere-cli-test tests/fixtures/cli_testmode.cpp ${CLI_COMMANDS})
set_target_properties(edithere-cli-test PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(edithere-cli-test PRIVATE h2d_core h2d_agent h2d_diagnostics)
target_compile_definitions(edithere-cli-test PRIVATE EDITHERE_VERSION="${PROJECT_VERSION}")
add_dependencies(agent_cli_tests picture-editing-cli edithere-cli-test)
if(WIN32)
  # Windows GUI tests may not have an attached console on hosted runners.
  # Keep a readable log even if a modal interaction stalls the process.
  add_test(NAME agent-cli COMMAND agent_cli_tests -platform offscreen
    -o "${CMAKE_CURRENT_BINARY_DIR}/agent-cli-test.log,txt")
else()
  add_test(NAME agent-cli COMMAND agent_cli_tests -platform offscreen)
endif()
if(WIN32)
  qt_add_executable(agent_launch_tests tests/agent_launch_test.cpp)
  target_link_libraries(agent_launch_tests PRIVATE h2d_agent Qt6::Test)
  set_target_properties(agent_launch_tests PROPERTIES WIN32_EXECUTABLE FALSE)
  add_test(NAME agent-launch COMMAND agent_launch_tests)
  set_tests_properties(agent-launch PROPERTIES TIMEOUT 45)
  qt_add_executable(windows_ipc_tests tests/windows_ipc_test.cpp)
  target_link_libraries(windows_ipc_tests PRIVATE h2d_agent Qt6::Test)
  set_target_properties(windows_ipc_tests PROPERTIES WIN32_EXECUTABLE FALSE)
  add_test(NAME windows-ipc-validation COMMAND windows_ipc_tests)
endif()
qt_add_executable(detector_tests tests/detector_test.cpp)
target_link_libraries(detector_tests PRIVATE h2d_core Qt6::Test)
add_test(NAME detector COMMAND detector_tests)
qt_add_executable(core_tests tests/core_test.cpp)
target_link_libraries(core_tests PRIVATE h2d_core Qt6::Test)
qt_add_resources(core_tests core_contract_fixtures
  PREFIX "/fixtures"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  FILES tests/fixtures/child-feedback-contract.json tests/fixtures/desktop-review.json)
add_test(NAME core COMMAND core_tests)
qt_add_executable(layout_tests tests/layout_test.cpp)
target_link_libraries(layout_tests PRIVATE h2d_core Qt6::Test)
add_test(NAME layout COMMAND layout_tests)
qt_add_executable(ui_tests tests/ui_test.cpp)
target_link_libraries(ui_tests PRIVATE h2d_ui Qt6::Test)
add_test(NAME ui COMMAND ui_tests -platform offscreen)
qt_add_executable(inline_note_tests tests/inlinenoteedit_test.cpp)
target_link_libraries(inline_note_tests PRIVATE h2d_ui Qt6::Test)
add_test(NAME inline-note COMMAND inline_note_tests -platform offscreen)
qt_add_executable(canvas_feedback_tests tests/canvas_feedback_test.cpp)
target_link_libraries(canvas_feedback_tests PRIVATE h2d_ui Qt6::Test)
add_test(NAME canvas-feedback COMMAND canvas_feedback_tests -platform offscreen)
foreach(density IN ITEMS 1 1.25 1.5 2)
  add_test(NAME canvas-scaling-${density} COMMAND canvas_feedback_tests -platform offscreen
    scaledViewsPreserveFineDetail nativePixelViewDoesNotStretchRoundedEdges
    magnifierRetainsOriginalPixelsWhileViewIsReduced
    -o "${CMAKE_CURRENT_BINARY_DIR}/canvas-scaling-${density}.log,txt" -o -,txt)
  add_test(NAME editor-scaling-${density} COMMAND ui_tests -platform offscreen
    nativePixelZoomMatchesDisplayDensity
    -o "${CMAKE_CURRENT_BINARY_DIR}/editor-scaling-${density}.log,txt" -o -,txt)
  set_tests_properties(canvas-scaling-${density} editor-scaling-${density}
    PROPERTIES ENVIRONMENT "QT_SCALE_FACTOR=${density}" TIMEOUT 30)
endforeach()
qt_add_executable(settings_tests tests/settings_test.cpp)
target_link_libraries(settings_tests PRIVATE h2d_ui Qt6::Test)
qt_add_resources(settings_tests settings_test_translations
  PREFIX "/i18n"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/app/translations/built"
  FILES
    app/translations/built/edithere_en.qm
    app/translations/built/edithere_zh_TW.qm)
add_test(NAME settings COMMAND settings_tests -platform offscreen)
qt_add_executable(diagnostics_tests tests/diagnostics_test.cpp)
target_link_libraries(diagnostics_tests PRIVATE h2d_diagnostics Qt6::Test)
set_target_properties(diagnostics_tests PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME diagnostics COMMAND diagnostics_tests)
qt_add_executable(i18n_tests tests/i18n_test.cpp)
target_link_libraries(i18n_tests PRIVATE h2d_ui Qt6::Test)
# installLanguage() resolves ":/i18n/edithere_<locale>.qm", which the application embeds.
# The test embeds the same committed files so it exercises that lookup instead of a path.
qt_add_resources(i18n_tests i18n_test_translations
  PREFIX "/i18n"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/app/translations/built"
  FILES
    app/translations/built/edithere_en.qm
    app/translations/built/edithere_zh_TW.qm)
add_test(NAME i18n COMMAND i18n_tests -platform offscreen)
qt_add_executable(guide_tests tests/guide_test.cpp)
target_link_libraries(guide_tests PRIVATE h2d_ui Qt6::Test)
add_test(NAME guide COMMAND guide_tests -platform offscreen)
qt_add_executable(autostart_tests tests/autostart_test.cpp)
target_link_libraries(autostart_tests PRIVATE h2d_ui Qt6::Test)
add_test(NAME autostart COMMAND autostart_tests)
qt_add_executable(startup_flow_tests tests/startup_flow_test.cpp)
target_link_libraries(startup_flow_tests PRIVATE h2d_ui Qt6::Test)
add_test(NAME startup-flow COMMAND startup_flow_tests -platform offscreen)
qt_add_executable(ocr_tests tests/ocr_test.cpp)
target_link_libraries(ocr_tests PRIVATE h2d_ui Qt6::Test)
qt_add_resources(ocr_tests small_ocr_fixture
  PREFIX "/ocr-tests"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
  FILES tests/fixtures/ocr-small-url.png)
add_test(NAME ocr COMMAND ocr_tests -platform offscreen)
qt_add_executable(capture_tests tests/capture_test.cpp)
target_link_libraries(capture_tests PRIVATE h2d_ui Qt6::Test)
add_test(NAME capture COMMAND capture_tests -platform offscreen)
qt_add_executable(scrollstitch_tests tests/scrollstitch_test.cpp)
target_link_libraries(scrollstitch_tests PRIVATE h2d_ui Qt6::Test)
add_test(NAME scrollstitch COMMAND scrollstitch_tests -platform offscreen)
qt_add_executable(scroll_controller_tests tests/scroll_controller_test.cpp)
target_link_libraries(scroll_controller_tests PRIVATE h2d_ui Qt6::Test)
set_target_properties(scrollstitch_tests scroll_controller_tests PROPERTIES
  WIN32_EXECUTABLE FALSE)
add_test(NAME scroll-controller COMMAND scroll_controller_tests -platform offscreen)
set_tests_properties(scrollstitch scroll-controller PROPERTIES TIMEOUT 60)
qt_add_executable(icon_gallery tests/icon_gallery.cpp)
target_link_libraries(icon_gallery PRIVATE h2d_ui)
set_target_properties(icon_gallery PROPERTIES WIN32_EXECUTABLE FALSE)
qt_add_executable(shared_icon_tests tests/shared_icons_test.cpp)
target_link_libraries(shared_icon_tests PRIVATE h2d_ui Qt6::Test)
set_target_properties(shared_icon_tests PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME shared-icons COMMAND shared_icon_tests -platform offscreen)
if(WIN32)
  set_target_properties(settings_tests PROPERTIES WIN32_EXECUTABLE FALSE)
  set_target_properties(i18n_tests PROPERTIES WIN32_EXECUTABLE FALSE)
  qt_add_executable(platform_tests tests/platform_test.cpp)
  target_link_libraries(platform_tests PRIVATE h2d_ui Qt6::Test)
  set_target_properties(core_tests ui_tests layout_tests platform_tests PROPERTIES WIN32_EXECUTABLE FALSE)
  add_dependencies(platform_tests picture-editing)
  add_test(NAME windows-platform COMMAND platform_tests -platform windows
    -o "${CMAKE_CURRENT_BINARY_DIR}/windows-platform-test.log,txt")
  qt_add_executable(scroll_platform_tests tests/scroll_platform_test.cpp)
  target_link_libraries(scroll_platform_tests PRIVATE h2d_ui Qt6::Test)
  add_dependencies(scroll_controller_tests scroll_platform_tests)
  set_target_properties(scroll_platform_tests PROPERTIES WIN32_EXECUTABLE FALSE)
  add_test(NAME scroll-platform COMMAND scroll_platform_tests -platform windows
    -o "${CMAKE_CURRENT_BINARY_DIR}/scroll-platform-test.log,txt")
  set_tests_properties(scroll-platform PROPERTIES TIMEOUT 45)
  qt_add_executable(windows_capture_tests tests/windows_capture_test.cpp)
  target_link_libraries(windows_capture_tests PRIVATE h2d_ui Qt6::Test)
  set_target_properties(windows_capture_tests PROPERTIES WIN32_EXECUTABLE FALSE)
  add_test(NAME windows-capture-colors COMMAND windows_capture_tests -platform windows
    -o "${CMAKE_CURRENT_BINARY_DIR}/windows-capture-colors-test.log,txt")
  set_tests_properties(windows-capture-colors PROPERTIES TIMEOUT 30)

  # Compile the production backend with deterministic capture failures. The
  # replacement calls live only in this target, outside the application.
  qt_add_executable(windows_capture_fallback_tests
    tests/windows_capture_fallback_test.cpp app/windowscapture.cpp app/platform.h)
  target_link_libraries(windows_capture_fallback_tests PRIVATE h2d_core h2d_diagnostics
    Qt6::Widgets Qt6::Test user32 gdi32 dwmapi d3d11 dxgi ole32 oleaut32 uuid advapi32)
  set_target_properties(windows_capture_fallback_tests PROPERTIES WIN32_EXECUTABLE FALSE)
  add_test(NAME windows-capture-fallback COMMAND windows_capture_fallback_tests -platform windows
    -o "${CMAKE_CURRENT_BINARY_DIR}/windows-capture-fallback-test.log,txt")
  set_tests_properties(windows-capture-fallback PROPERTIES TIMEOUT 30)

  include(cmake/WindowsTestRuntime.cmake)
  get_property(native_tests DIRECTORY PROPERTY TESTS)
  edithere_prepare_windows_qt_tests(picture-editing ${native_tests})
endif()
install(TARGETS picture-editing picture-editing-cli RUNTIME DESTINATION .)
