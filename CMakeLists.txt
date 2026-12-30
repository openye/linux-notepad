cmake_minimum_required(VERSION 3.16)
project(linux-notepad VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# 本机 Qt 5.15.2（也可用系统 Qt5）
if(NOT CMAKE_PREFIX_PATH AND EXISTS "$ENV{HOME}/Qt/5.15.2/gcc_64/lib/cmake/Qt5")
    set(CMAKE_PREFIX_PATH "$ENV{HOME}/Qt/5.15.2/gcc_64")
endif()

find_package(Qt5 REQUIRED COMPONENTS Core Gui Widgets)

add_executable(linux-notepad
    src/main.cpp
    src/editor/TextEditor.cpp
    src/editor/LogView.cpp
    src/search/FindDialog.cpp
    src/ui/MainWindow.cpp
)

target_include_directories(linux-notepad PRIVATE src)
target_link_libraries(linux-notepad PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets)
target_compile_definitions(linux-notepad PRIVATE APP_VERSION="${PROJECT_VERSION}")

# 离屏回归测试: ./build/tests/tst_jump <file>
add_executable(tst_jump
    tests/tst_jump.cpp
    src/editor/TextEditor.cpp
    src/editor/LogView.cpp
    src/search/FindDialog.cpp
    src/ui/MainWindow.cpp
)
target_include_directories(tst_jump PRIVATE src)
target_link_libraries(tst_jump PRIVATE Qt5::Core Qt5::Gui Qt5::Widgets)
target_compile_definitions(tst_jump PRIVATE APP_VERSION="${PROJECT_VERSION}-test")
