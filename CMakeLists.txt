cmake_minimum_required(VERSION 3.22)
project(xotic-stereoz VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Multimedia Network Concurrent DBus)
find_package(PkgConfig REQUIRED)
pkg_check_modules(TAGLIB REQUIRED IMPORTED_TARGET taglib)

add_executable(xotic-stereoz
    src/main.cpp
    src/types.hpp
    src/app_icon.hpp
    src/metadata.hpp
    src/metadata.cpp
    src/library_store.hpp
    src/library_store.cpp
    src/lyrics_fetcher.hpp
    src/lyrics_fetcher.cpp
    src/mpris_service.hpp
    src/mpris_service.cpp
    src/lyricist_widget.hpp
    src/lyricist_widget.cpp
    src/main_window.hpp
    src/main_window.cpp
)

target_link_libraries(xotic-stereoz PRIVATE
    Qt6::Widgets
    Qt6::Multimedia
    Qt6::Network
    Qt6::Concurrent
    Qt6::DBus
    PkgConfig::TAGLIB
)

target_compile_options(xotic-stereoz PRIVATE -Wall -Wextra -Wpedantic)

install(TARGETS xotic-stereoz RUNTIME DESTINATION bin)
