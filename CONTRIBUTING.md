# Contributing to Gunther

Thank you for your interest in Gunther!

## Clean-Room Policy

- **No copyrighted Sony code, firmware dumps, encryption keys, or retail game assets** may be submitted or referenced.
- Keep all HLE module implementations clean-room and documented against public behavior.
- Generated sample homebrew binaries (`app/src/main/assets/homebrew/`) must be reproducible from `tools/build_sample_homebrew.py`.

## Development Workflow

1. Run the host C++20 test suite after any `core/` change:
   ```bash
   cmake -S core -B build-host -DGUNTHER_BUILD_TESTS=ON
   cmake --build build-host --parallel
   ./build-host/gunther_tests app/src/main/assets/homebrew
   ```
2. Verify the Android build compiles cleanly for both `arm64-v8a` and `x86_64`:
   ```bash
   gradle :app:assembleDebug
   ```
3. Keep warnings clean (`-Wall -Wextra`) and avoid introducing host-only dependencies inside `core/`.

## High-Value Contribution Areas

- x86-64 → ARM64 dynamic recompiler (JIT) backend implementing the `X86_64Cpu` execution interface.
- Extending `translateGcnToGlsl()` to emit full SPIR-V via `glslang` / custom builder for Vulkan fragment/vertex pipelines.
- Expanding `libSceGnmDriver` texture descriptor (`T#`) and sampler (`S#`) decoding for textured homebrew.
- Real host-thread backing for `scePthreadCreate` / `scePthreadJoin`.
