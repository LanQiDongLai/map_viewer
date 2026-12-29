cmake_minimum_required(VERSION 3.16)

project(mcvc_map_viewer VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)

# 依赖本地 save_parser（默认 ../save_parser，可用 -DMCVC_SAVEPARSER_DIR=... 覆盖）。
include(FetchContent)
if(NOT DEFINED MCVC_SAVEPARSER_DIR)
    set(MCVC_SAVEPARSER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../save_parser)
endif()
FetchContent_Declare(save_parser SOURCE_DIR ${MCVC_SAVEPARSER_DIR})
FetchContent_MakeAvailable(save_parser)

find_package(Qt6 REQUIRED COMPONENTS Widgets)
qt_standard_project_setup()

qt_add_executable(mcvc_map_viewer
    src/main.cpp
    src/mapviewer/MapViewerWidget.cpp
)
target_include_directories(mcvc_map_viewer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mcvc_map_viewer PRIVATE Qt6::Widgets save_parser)
set_target_properties(mcvc_map_viewer PROPERTIES
    WIN32_EXECUTABLE ON
    MACOSX_BUNDLE ON
)

if(BUILD_TESTING)
    add_executable(surface_test tests/SurfaceTest.cpp)
    target_include_directories(surface_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(surface_test PRIVATE save_parser)
    add_test(NAME surface_test COMMAND surface_test)
endif()
