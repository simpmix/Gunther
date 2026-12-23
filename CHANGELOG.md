# Changelog

## [2.1.0] - 2026-12-23

### Fixed
- **GitHub Actions CI:** Replaced `android-actions/setup-android@v3` (which failed requesting the deprecated legacy `tools` SDK package) with the runner's preinstalled `sdkmanager` directly. CI now builds the R8-minified release APK.

### Optimized & Bloat Removed
- **94.3% Smaller Android APK:** Shrunk from **55.55 MiB** (`58,248,010 bytes`) to **3.19 MiB** (`3,345,583 bytes`) by removing `material-icons-extended` (~16 MB) in favor of inline vector paths (`GuntherIcons.kt`), enabling R8 minification & resource shrinking, `-O3 -ffunction-sections -fdata-sections -Wl,--gc-sections`, and compressed JNI packaging.
- **64-Entry Direct-Mapped Software TLB + Zero-Copy Instruction Fetch:** Eliminated per-instruction mutex locks, hash lookups, and 15-byte `memcpy` calls on the hot CPU path.
- **O(1) Prefix Lookup Table:** Replaced the chained prefix `if/else if` loop with `kLegacyPrefix[256]`, lifting `orbis_selftest.elf` from 13.9 → **21.5 MIPS** (+55%) and `orbis_plasma.elf` from 12.3 → **17.2 MIPS** (+40%).
- **Zero-Alloc Liverpool PM4 GPU & Incremental Edge-Stepper:** Persistent PM4/vertex/row scratch buffers and incremental barycentric deltas lifted `orbis_starfield.elf` from 3,552 → **4,979 FPS** (+40%).
- **O(1) Circular HLE Trace Ring & Persistent Vulkan Staging Map:** Replaced `erase(begin())` shifts in `HleRegistry` and per-frame `vkMapMemory`/`vkUnmapMemory` calls in `VulkanRenderer`.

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
