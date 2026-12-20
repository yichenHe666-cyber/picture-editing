cmake_minimum_required(VERSION 3.24)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(EditHereAiText VERSION 0.13.5 LANGUAGES CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_AUTOMOC ON)
  find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Svg Network Test)
  qt_standard_project_setup()
endif()

# On Chinese MSVC installations the compiler emits UTF-8, while CMake can record
# its include prefix as GBK-decoded text, causing Ninja to miss header edits.
if(MSVC AND CMAKE_CXX_CL_SHOWINCLUDES_PREFIX MATCHES "^娉ㄦ剰")
  set(CMAKE_CL_SHOWINCLUDES_PREFIX "注意: 包含文件:  ")
endif()

get_filename_component(EDITHERE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

# OBJECT keeps the application's existing static link graph intact.
add_library(h2d_ai_text OBJECT
  src/aiconfig.cpp src/aifeedback.cpp src/aifeedbackformat.cpp src/aistyle.cpp
  src/aicredentials.cpp src/aiprovidericons.cpp
  src/aiinstructionsdialog.cpp src/aisettingspage.cpp src/aipromptdialog.cpp
  include/aifeedback.h include/aicredentials.h
  include/aiinstructionsdialog.h include/aisettingspage.h include/aipromptdialog.h)
target_include_directories(h2d_ai_text PUBLIC include PRIVATE "${EDITHERE_ROOT}/app")
target_compile_definitions(h2d_ai_text PRIVATE EDITHERE_VERSION="${PROJECT_VERSION}")
target_link_libraries(h2d_ai_text PUBLIC Qt6::Widgets Qt6::Svg Qt6::Network PRIVATE advapi32 crypt32)
qt_add_resources(h2d_ai_text ai_provider_icons PREFIX "/ai/providers" BASE resources/providers
  FILES resources/providers/openai.svg resources/providers/claude.svg
    resources/providers/deepseek.svg resources/providers/glm.svg resources/providers/kimi.svg)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  add_library(ai_text_test_host STATIC
    "${EDITHERE_ROOT}/app/ui.cpp" "${EDITHERE_ROOT}/app/fonts.cpp" "${EDITHERE_ROOT}/app/i18n.cpp")
  target_include_directories(ai_text_test_host PUBLIC "${EDITHERE_ROOT}/app" include)
  target_link_libraries(ai_text_test_host PUBLIC Qt6::Widgets Qt6::Svg)
  file(GLOB AI_TEXT_UI_ICONS CONFIGURE_DEPENDS "${EDITHERE_ROOT}/assets/ui-icons/icons/*.svg")
  qt_add_resources(ai_text_test_host ui_icons PREFIX "/ui-icons"
    BASE "${EDITHERE_ROOT}/assets/ui-icons"
    FILES "${EDITHERE_ROOT}/assets/ui-icons/manifest.json" ${AI_TEXT_UI_ICONS})
  qt_add_resources(ai_text_test_host brand_symbol PREFIX "/brand"
    BASE "${EDITHERE_ROOT}/assets/icons"
    FILES "${EDITHERE_ROOT}/assets/icons/picture-editing.svg")

  enable_testing()
  qt_add_executable(ai_feedback_tests tests/aifeedback_test.cpp)
  target_link_libraries(ai_feedback_tests PRIVATE h2d_ai_text ai_text_test_host Qt6::Test)
  set_target_properties(ai_feedback_tests PROPERTIES WIN32_EXECUTABLE FALSE)
  add_test(NAME ai-feedback COMMAND ai_feedback_tests)
  if(WIN32)
    include("${EDITHERE_ROOT}/cmake/WindowsTestRuntime.cmake")
    edithere_prepare_windows_qt_tests(ai_feedback_tests ai-feedback)
  endif()
endif()
