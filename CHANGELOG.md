# Changelog

## [2.0.0] - 2026-12-23

### Added
- **Expanded x86-64 CPU & SIMD ISA:** `CMPXCHG`, `XADD`, `MOVNTI`, `MOVBE`, `CRC32C`, `TZCNT`, `LZCNT`, `CMPS*`, `SCAS*`, `RSQRTSS`, `RCPSS`, `UNPCKLPS`/`UNPCKHPS`, `MOVLHPS`/`MOVHLPS`/`MOVLPS`/`MOVHPS`, `CVTDQ2PS`, `CVTTPS2DQ`, `CVTPS2DQ`, `PADDB`/`PADDW`, `PSUBB`/`PSUBW`, `PMINSD`/`PMAXSD`.
- **Burst Single-Lock Instruction Fetch:** `MemoryManager::readUpTo` reduces mutex acquisitions up to 15x per decoded instruction.
- **Full Raw FreeBSD/Orbis Syscall Table:** `SYS_read`, `SYS_open`, `SYS_close`, `SYS_lseek`, `SYS_mmap`, `SYS_munmap`, `SYS_mprotect`, `SYS_clock_gettime`, `SYS_gettimeofday`, `SYS_thr_self`, `SYS_sysarch` (`AMD64_GET/SET_FSBASE`), `SYS_getrandom`.
- **12 Orbis HLE Modules:** Added `libSceSaveData` and `libSceAppContent`, plus equeues, clocks, random, `sceKernelStat`, `sceKernelMmap`, pthread attr/cond stubs, and expanded `libSceLibcInternal` (`memcmp`, `strncpy`, `strchr`, `atoi`, `fabsf`, `tanf`, `powf`, `expf`, `logf`, `floorf`, `ceilf`, `rand`, `srand`).
- **GCN 1.1 → GLSL 450 Shader IR Lifter:** `translateGcnToGlsl()` translates scalar/vector/export GCN bytecode into readable GLSL 450 fragment shader source, integrated into the Inspector tab.
- **Binary Save / Load States (`.gstate`):** Full CPU register/XMM/RIP/TLS, memory page table, heap cursor, and DS4 lightbar persistence with Android toolbar Save/Load buttons and transient status pill.
- **4th Bundled Homebrew (`orbis_starfield.elf` / `BREW00004`):** Indexed 3D octahedron exercising PM4 `IT_INDIRECT_BUFFER` chaining, `IT_INDEX_TYPE`, `IT_DRAW_INDEX_2`, and `IT_EVENT_WRITE_EOP` GPU fence writeback.
- **Android UI & Rendering Polish:** Immersive fullscreen system-bar hiding during gameplay, selectable Vulkan scaling filter (`VK_FILTER_LINEAR` vs `VK_FILTER_NEAREST`), guest virtual memory map inspector, and refreshed `orbis_cube.elf` camera framing + balanced stereo audio chime.
- **Docs & CI:** Added `LICENSE`, `CHANGELOG.md`, `CONTRIBUTING.md`, `docs/ARCHITECTURE.md`, `docs/COMPATIBILITY.md`, `docs/HOMEBREW_DEV.md`, showcase PNGs, and `.github/workflows/build.yml`.

## [1.0.0] - 2026-12-23

### Added
- Clean-room C++20 Orbis/PS4 emulator core (`core/`) with sparse 4 KiB-paged memory manager, x86-64/SSE2 interpreter, authentic SHA-1 Orbis NID linker, ELF64/unencrypted SELF/PARAM.SFO/PKG loaders, 10 HLE modules, Liverpool PM4 Type-3 GPU processor with depth-buffered rasterizer, GCN 1.1 disassembler, lock-free 48 kHz `AudioMixer`, DualShock 4 `PadState`, and sandboxed VFS.
- Android app (`app/`) with Kotlin + Jetpack Compose Material 3 UI, Vulkan 1.1+ swapchain presenter with `ANativeWindow_lock` fallback, AAudio low-latency output, DualShock 4 touch overlay & Bluetooth/USB gamepad support, live debugger HUD, and Inspector tab.
- Bundled x86-64 Orbis homebrew ELFs (`orbis_cube.elf`, `orbis_plasma.elf`, `orbis_selftest.elf`) and `sample_homebrew.pkg`.
- 33 passing host C++20 unit & integration tests.
