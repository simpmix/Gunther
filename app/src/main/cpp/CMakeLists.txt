cmake_minimum_required(VERSION 3.22)
project(gunther_android LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Reuse pure C++20 emulator core
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../../core ${CMAKE_CURRENT_BINARY_DIR}/gunther_core_build)

add_library(gunther SHARED
    jni_bridge.cpp
    vulkan_renderer.cpp
    aaudio_sink.cpp
)

target_include_directories(gunther PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(gunther PRIVATE -Wall -Wextra -Wno-unused-parameter -O3 -DNDEBUG -fomit-frame-pointer -fno-rtti -fno-exceptions -ffunction-sections -fdata-sections -fvisibility=hidden)
target_link_options(gunther PRIVATE -Wl,--gc-sections)
target_link_libraries(gunther PRIVATE
    gunther_core
    android
    log
    vulkan
    aaudio
)
