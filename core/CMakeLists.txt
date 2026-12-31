cmake_minimum_required(VERSION 3.22)
project(gunther_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(GUNTHER_CORE_SOURCES
    src/common/logger.cpp
    src/common/host_vm.cpp
    src/common/file_stream.cpp
    src/memory/orbis_arena.cpp
    src/memory/memory_manager.cpp
    src/input/pad_state.cpp
    src/audio/audio_mixer.cpp
    src/audio/atrac9_decoder.cpp
    src/vfs/vfs.cpp
    src/loader/nid.cpp
    src/loader/sfo_parser.cpp
    src/loader/pkg_parser.cpp
    src/loader/elf_loader.cpp
    src/loader/dynamic_linker.cpp
    src/cpu/arm64_compat.cpp
    src/cpu/x86_64_cpu.cpp
    src/cpu/jit/ir_optimizer.cpp
    src/cpu/jit/ir_interpreter.cpp
    src/cpu/jit/x86_lifter.cpp
    src/cpu/jit/aarch64_emitter.cpp
    src/cpu/jit/aarch64_jit.cpp
    src/gpu/liverpool_gpu.cpp
    src/gpu/vulkan_gpu_backend.cpp
    src/gpu/gcn_decoder.cpp
    src/gpu/texture_cache/gcn_tiling.cpp
    src/gpu/texture_cache/bcn_decoder.cpp
    src/gpu/texture_cache/texture_cache.cpp
    src/gpu/shader_recompiler/spirv_emitter.cpp
    src/gpu/shader_recompiler/gcn_spirv_compiler.cpp
    src/hle/hle_registry.cpp
    src/hle/modules/libkernel.cpp
    src/hle/modules/libSceVideoAndGnm.cpp
    src/hle/modules/libScePeripheralsAndLibc.cpp
    src/hle/modules/libSceGameModules.cpp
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
