cmake_minimum_required(VERSION 3.22)
project(gunther_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(GUNTHER_CORE_SOURCES
    src/common/logger.cpp
    src/memory/memory_manager.cpp
    src/input/pad_state.cpp
    src/audio/audio_mixer.cpp
    src/vfs/vfs.cpp
    src/loader/nid.cpp
    src/loader/sfo_parser.cpp
    src/loader/pkg_parser.cpp
    src/loader/elf_loader.cpp
    src/cpu/arm64_compat.cpp
    src/cpu/x86_64_cpu.cpp
    src/gpu/liverpool_gpu.cpp
    src/gpu/gcn_decoder.cpp
    src/hle/hle_registry.cpp
    src/hle/modules/libkernel.cpp
    src/hle/modules/libSceVideoAndGnm.cpp
    src/hle/modules/libScePeripheralsAndLibc.cpp
    src/emulator.cpp
)

add_library(gunther_core STATIC ${GUNTHER_CORE_SOURCES})
target_include_directories(gunther_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(gunther_core PRIVATE -Wall -Wextra -Wno-unused-parameter -O3 -DNDEBUG -fomit-frame-pointer -fno-rtti -fno-exceptions -ffunction-sections -fdata-sections)

if(ANDROID)
    target_link_libraries(gunther_core PUBLIC m)
elseif(UNIX)
    target_link_libraries(gunther_core PUBLIC pthread m)
endif()

option(GUNTHER_BUILD_TESTS "Build host unit and integration tests" OFF)
if(GUNTHER_BUILD_TESTS)
    enable_testing()
    add_executable(gunther_tests tests/test_main.cpp)
    target_link_libraries(gunther_tests PRIVATE gunther_core)
    if(WIN32)
        target_link_libraries(gunther_tests PRIVATE pthread)
    endif()
    add_test(NAME gunther_tests COMMAND gunther_tests)
endif()
