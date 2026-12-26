cmake_minimum_required(VERSION 3.22)
project(xotic-stereoz VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Multimedia Network Concurrent DBus)
find_package(PkgConfig REQUIRED)
pkg_check_modules(TAGLIB REQUIRED IMPORTED_TARGET taglib)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
    libavformat
    libavcodec
    libavutil
    libswresample
)

# Optional: Rubber Band Library enables independent time-stretching & pitch-shifting
# in Mashup Songs. Builds cleanly with varispeed fallback when absent.
option(STEREOZ_ENABLE_RUBBERBAND "Enable Rubber Band independent time/pitch engine when available" ON)
set(STEREOZ_HAVE_RUBBERBAND OFF)
if(STEREOZ_ENABLE_RUBBERBAND)
    pkg_check_modules(RUBBERBAND IMPORTED_TARGET rubberband)
    if(RUBBERBAND_FOUND)
        set(STEREOZ_HAVE_RUBBERBAND ON)
        message(STATUS "Rubber Band Library found (${RUBBERBAND_VERSION}): enabling independent pitch/time shifting.")
    else()
        message(STATUS "Rubber Band Library not found: Mashup pitch shifting will use varispeed fallback.")
    endif()
endif()

# Shared audio decoding, DSP effects, and dual-track mixing library
add_library(stereoz_audio STATIC
    src/pcm_ring_buffer.hpp
    src/audio_decoder.hpp
    src/audio_decoder.cpp
    src/audio_effects.hpp
    src/audio_effects.cpp
    src/effects_audio_engine.hpp
    src/effects_audio_engine.cpp
    src/mashup_mixer.hpp
    src/mashup_mixer.cpp
)

target_link_libraries(stereoz_audio PUBLIC
    Qt6::Core
    Qt6::Multimedia
    PkgConfig::FFMPEG
)

if(STEREOZ_HAVE_RUBBERBAND)
    target_link_libraries(stereoz_audio PUBLIC PkgConfig::RUBBERBAND)
    target_compile_definitions(stereoz_audio PUBLIC HAVE_RUBBERBAND=1)
endif()

target_compile_options(stereoz_audio PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(stereoz_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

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
    src/audio_effects_dialog.hpp
    src/audio_effects_dialog.cpp
    src/mashup_dialog.hpp
    src/mashup_dialog.cpp
    src/main_window.hpp
    src/main_window.cpp
)

target_link_libraries(xotic-stereoz PRIVATE
    stereoz_audio
    Qt6::Widgets
    Qt6::Multimedia
    Qt6::Network
    Qt6::Concurrent
    Qt6::DBus
    PkgConfig::TAGLIB
)

target_compile_options(xotic-stereoz PRIVATE -Wall -Wextra -Wpedantic)

install(TARGETS xotic-stereoz RUNTIME DESTINATION bin)

option(STEREOZ_BUILD_TESTS "Build DSP and mashup mixer unit tests" ON)
if(STEREOZ_BUILD_TESTS)
    enable_testing()
    add_executable(stereoz_dsp_tests tests/test_audio_dsp.cpp)
    target_link_libraries(stereoz_dsp_tests PRIVATE stereoz_audio Qt6::Core)
    target_compile_options(stereoz_dsp_tests PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME stereoz_dsp_tests COMMAND stereoz_dsp_tests)
endif()
