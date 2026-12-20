cmake_minimum_required(VERSION 3.16)
project(picture-editing LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CORE_SOURCES
    src/Annotation.cpp
    src/AnnotationDocument.cpp
    src/AnnotationStatistics.cpp
    src/AppState.cpp
    src/BlockDetector.cpp
    src/CliRunner.cpp
    src/Commands.cpp
    src/FeedbackValidator.cpp
    src/ImageResource.cpp
    src/Json.cpp
    src/Serialization.cpp
    src/TextUtil.cpp
)

set(UI_SOURCES
    src/CanvasView.cpp
    src/MainWindow.cpp
    src/ScreenCapture.cpp
    src/Win32Helper.cpp
    src/Window.cpp
)

add_executable(picture-editing WIN32
    src/main.cpp
    ${CORE_SOURCES}
    ${UI_SOURCES}
)

target_compile_definitions(picture-editing PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(picture-editing PRIVATE
    gdiplus
    gdi32
    user32
    comdlg32
    comctl32
    shell32
    ole32
)

if (MINGW)
    target_compile_options(picture-editing PRIVATE -Wall -Wextra)
    target_link_options(picture-editing PRIVATE -static-libgcc -static-libstdc++)
elseif (MSVC)
    target_compile_options(picture-editing PRIVATE /W4 /utf-8)
endif()

enable_testing()

add_executable(core_test
    tests/core_test.cpp
    ${CORE_SOURCES}
)
target_compile_definitions(core_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(core_test PRIVATE gdiplus gdi32 user32 shell32 ole32)
add_test(NAME core_test COMMAND core_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(gui_soak_test
    tests/gui_soak_test.cpp
    ${CORE_SOURCES}
    ${UI_SOURCES}
)
target_compile_definitions(gui_soak_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(gui_soak_test PRIVATE
    gdiplus
    gdi32
    user32
    comdlg32
    comctl32
    shell32
    ole32
)
add_test(NAME gui_soak_test COMMAND gui_soak_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
