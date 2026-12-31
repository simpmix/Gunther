<p align="center">
  <img src="docs/images/gunther_emblem.png" alt="Gunther — Project Valkyrie monochrome emblem" width="240" />
</p>

# Gunther — Clean-Room PS4 (Orbis OS) Emulator for Android

![Build CI](https://github.com/simpmix/Gunther/actions/workflows/build.yml/badge.svg)
![Version](https://img.shields.io/badge/release-v7.3.0-000000)
![Platform](https://img.shields.io/badge/platform-Android%209%2B%20(ARM64%20%7C%20x86__64)-18181B)
![License](https://img.shields.io/badge/license-MIT-3F3F46)

**Gunther** (**Project Valkyrie**) is a clean-room C++20 PlayStation 4 (Orbis OS) emulator core and OLED black-and-white Android app. Built with Kotlin / Jetpack Compose, a hardened Vulkan 1.1+ backend (`LiverpoolVkBackend` + persistent `VkPipelineCache`), AAudio 48 kHz + ATRAC9 IMDCT audio, an 8K pre-decoded fused x86-64/AVX1/SSE4.1/BMI1 interpreter paired with a live **Tier-1 AArch64 hot-loop JIT** (`Gunther-DynIR`), deterministic cooperative `pthread` multi-threading, multi-module PRX `DynamicLinker`, `OrbisArena`, **`/app0` game-folder mounting**, **30+ Orbis HLE modules (300+ symbols)**, and a GCN 1.1 → SPIR-V 1.3 (`DS` LDS + `MUBUF` SSBO) + Sea Islands detiler/BCn GPU pipeline.

> **Honest Scope:** Gunther executes **unencrypted/extracted x86-64 Orbis game folders (`/app0` + `eboot.bin` + `sce_sys/param.sfo`), ELF64/fSELF binaries, and unencrypted fake/homebrew PKGs**. It does **not** ship Sony DRM keys or decrypt/run encrypted commercial retail PS4 AAA games. While Project Valkyrie includes a live Tier-1 AArch64 hot-loop JIT, `VkPipeline` compiler, and GCN 1.1 → SPIR-V 1.3 translator, full commercial retail AAA game compatibility remains work-in-progress. See [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

---

## Verified Emulator Output Captures

Rendered directly by Gunther's emulated x86-64 Orbis binaries through the CPU interpreter, SHA-1 NID linker, HLE runtime, `/app0` VFS, and Liverpool PM4 GPU pipeline:

| **`ZERO-VECTOR` (`BREW00005` — Playable 60 FPS `/app0` Game)** | **Orbis 3D Cube (`BREW00001` — PM4 `DRAW_INDEX_AUTO`)** |
| :---: | :---: |
| ![ZERO-VECTOR Playable Orbis Game](docs/images/zerovector_frame.png) | ![Orbis 3D Cube](docs/images/cube_frame.png) |
| **Orbis Crystal 3D (`BREW00004` — PM4 `IB` + `DRAW_INDEX_2` + `EOP`)** | **Orbis Plasma & Synth (`BREW00002` — `VideoOut` + `AudioOut`)** |
| ![Orbis Crystal 3D](docs/images/starfield_frame.png) | ![Orbis Plasma](docs/images/plasma_frame.png) |
| **CPU & NID Self-Test (`BREW00003` — 8/8 Checks + Pad)** | |
| ![Orbis Self-Test](docs/images/selftest_frame.png) | |

---

## Architecture Overview

```mermaid
flowchart LR
    ELF["Orbis ELF64 / fSELF / PRX / PKG"] --> Loader["PRX DynamicLinker + SHA-1 NIDs"]
    Loader --> Mem["OrbisArena + Sparse 64-bit Memory / TLB"]
    Mem --> CPU["Fused x86-64/AVX1 + Tier-1 AArch64 JIT"]
    CPU --> HLE["30+ Orbis HLE Modules + stdio + Pthreads"]
    HLE --> GPU["Liverpool PM4 + Detiler / BCn / SPIR-V 1.3"]
    HLE --> Audio["ATRAC9 IMDCT + 48 kHz AudioMixer"]
    HLE --> Pad["DS4 Input + 6-Axis Motion + Rumble"]
    GPU --> VK["LiverpoolVkBackend (Vulkan 1.1+)"]
    Audio --> AA["Android AAudio Low-Latency Sink"]
    UI["Monochrome Compose UI + ADPF Governor"] --> VK
    UI --> Pad
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for memory layout, `.gstate` v2 format, PM4 handling, and shader lifting details.

---

## Features & Highlights (`v7.3.0`)

### Hardening, `TextureCache`, Offscreen Vulkan 3D & UI Polish (`v7.2.0` → `v7.3.0`)
- **Vulkan Offscreen Fence & Device-Recreation Safety (`vulkan_renderer.h/cpp`, `jni_bridge.cpp`):** Guards pre-submit `offscreenFencePending_` waits in texture uploads and offscreen draws so non-`VK_SUCCESS` waits skip cleanly without resetting in-flight command buffers, and reports `VkDevice` recreation from `resizeSurface()` so `nativeSurfaceChanged()` clears `LiverpoolVkBackend` pipeline caches and reloads `gunther_vk.pcache`.
- **`.gshc` v2 Stage Validation, `TextureCache` & Audio Resampler (`gcn_spirv_compiler.cpp`, `texture_cache.h/cpp`, `audio_mixer.h/cpp`):** Validates `SpvStage` in `PersistentShaderCache::loadFromFile()` before mutating live cache entries, adds dedicated `TextureCache` and expanded GCN/SPIR-V 1.3 lowering, and carries fractional phase across chunks in `AudioMixer::pushResampledStereo()`.
- **UI & Release Artifacts:** Upgrades `CartridgeArt`, `SparklineChart`, and core screens alongside JIT/IR hardening. Verified `v7.2.0` release APK was **`3.87 MiB`** (`v7.3.0` APK size pending CI build).

### Project Valkyrie Live (`v7.1.0` → `v7.2.0`)
- **Live Tier-1 AArch64 Hot-Loop JIT (`x86_64_cpu.cpp`, `aarch64_jit.cpp`, `x86_lifter.cpp`):** Lazily initializes and executes compiled ARMv8-A + NEON blocks directly inside `X86_64Cpu::runBatch()` on `__aarch64__` hosts with exact `codeGen` SMC invalidation, fuel-underflow and `touchesMemory`/parity guards, plus `MOV r,imm32`, `MOVZX`, and `BSWAP` lifting — verified live under `qemu-aarch64` in CI.
- **Native Vulkan 1.1 `VkPipeline` Compiler & `DrawCallState` Routing (`vulkan_renderer.cpp`, `liverpool_gpu.cpp`, `jni_bridge.cpp`):** Wires `LiverpoolVkBackend` into `VulkanRenderer` with persistent `VkPipelineCache`, real `VkGraphicsPipeline` compilation, full `VS`/`PS`/blend/cull/color-target draw forwarding, and `nativeSetJitEnabled` / `nativeSetResolutionScale` + live telemetry.
- **`DS` LDS + `MUBUF` SSBO SPIR-V 1.3 & ATRAC9 IMDCT (`gcn_spirv_compiler.cpp`, `atrac9_decoder.cpp`, `libSceGameModules.cpp`):** Emits `Workgroup` `float[256]` LDS arrays and dual `StorageBuffer` bindings (5 modules validated by `spirv-val --target-env vulkan1.1`), adds a clean-room cosine-windowed overlap-add IMDCT kernel for ATRAC9 + `sceAjmBatchStartBuffer` packet walking, and adds **+40 commercial game HLE symbols** across `libkernel`, `libSceSysmodule`, `libSceUserService`, `libSceSystemService`, `libSceRtc`, `libSceNpManager`, `libScePad`, and `libSceGnmDriver`.

### Project Valkyrie Foundation (`v6.1.0` → `v7.0.0`)
- **Multi-Module PRX `DynamicLinker` & `OrbisArena`:** Auto-loads `/app0/sce_module/*.prx` / `*.sprx`, adds module-scoped NIDs, weak/strong symbol precedence, `PT_SCE_RELRO`, TLS `DTV`, 64-bit `IFileStream`, dynamic RAM-scaled direct memory pool (up to `5.375 GiB` with `memfd` aliasing on Android/Linux), and epoch-based `DirtyPageTracker`.
- **AMD Jaguar `AVX1` & `Gunther-DynIR` AArch64 JIT Foundation:** Adds `VEX` (`0xC4`/`0xC5`) 128/256-bit AVX1 decoding, `CPUID` Jaguar AVX1/XSAVE/BMI1/LZCNT, `XGETBV`, live x86-64 → typed SSA `IrBlock` lifter, lazy dead-`RFLAGS` optimizer, clean-room ARMv8-A/NEON emitter, and W^X `AArch64JitBackend` with Fastmem lowering, SMC invalidation, and `.gjit` profile persistence.
- **Direct GCN 1.1 → SPIR-V 1.3 Compiler, Detiler & BCn Decoder:** Zero-dependency binary SPIR-V 1.3 emitter (VS/PS/CS + structured `OpSelectionMerge`/`OpBranchConditional` + `.gshc` disk cache), `V#`/`T#`/`S#` descriptors, Sea Islands `Thin1D`/`Thin2D` Morton detiler, and BC1–BC5/BC7 Mode 6 → `RGBA8888` decoder.
- **30 Orbis HLE Modules, ATRAC9 Parser & Android Platform Helpers:** Expands to 30 HLE modules (300+ symbols, adding `libSceAjm`, `libSceVideodec`, `libSceAvPlayer`, `libSceFiber`, `libSceImeDialog`, `libSceSaveDataDialog`, `libSceNpTrophy`, `libSceNet`/`NetCtl`/`Http`/`Ssl`, `libSceRandom`, `libSceDiscMap`, `libSceAudio3d`), ATRAC9 config parser + 7.1→stereo downmixer, `ThermalGovernor.kt` (ADPF), and `ControllerManager.kt` (gyro/accel + rumble).

### Real Gaming & Engine Upgrades (`v6.0.0` → `v6.1.0`)
- **Cooperative Guest Multi-Threading (`GuestThread` / `Emulator::stepScheduler`):** Real `scePthreadCreate`/`Join`/`Detach`/`Exit`/`Once`/`Rename`, blocking mutexes (`Lock`/`Trylock`/`Unlock`), condvars (`Wait`/`Timedwait`/`Signal`/`Broadcast`), semaphores (`sceKernel*Sema`), and event flags (`sceKernel*EventFlag`) with per-thread stacks & TLS (`fs:[0]`).
- **`/app0` Game Folder Loader, `DT_INIT_ARRAY` & Fake-PKG Extractor:** `Emulator::loadGameDirectory()` parses `sce_sys/param.sfo`, mounts `/app0`, runs bounded `DT_INIT` and up to 64 **`DT_INIT_ARRAY`** C++ constructors, and boots `eboot.bin`/`eboot.elf`/`eboot.self` directly from disk; `extractFakePkgToDir()` unpacks plain unencrypted fake-PKG entries (refusing encrypted retail PKGs). Tap **`+ /APP0 DIR`** on `01 DECK` to mount extracted game folders.
- **16 Orbis HLE Modules, Guest `FILE*` stdio & `qsort`/`bsearch`:** Adds `libSceCommonDialog`, `libSceMsgDialog`, `libScePlayGo`, and `libSceNpManager`, VFS-backed `fopen`/`fread`/`fwrite`/`fseek`/`ftell`/`fgets`/`fputs`/`fputc`/`fprintf`, `sceKernelGetdents`/`sceKernelFstat`/`sceKernelGetModuleInfo`, real guest-comparator `qsort`/`bsearch`, directory ops (`mkdir`/`unlink`/`rename`), and C/C++ runtime helpers (`strdup`, `strcasecmp`, `strtod`, `posix_memalign`, `__cxa_guard_*`).
- **GPU Blending, Bilinear Sprites & Depth Control:** `CB_BLEND0_CONTROL` (opaque/alpha/additive glow), explicit `DB_DEPTH_CONTROL` override, `IT_DRAW_INDEX_OFFSET_2`, `DI_PT_POINTLIST`/`DI_PT_TRIFAN`/`DI_PT_QUADLIST`, `IT_DRAW_SOLID_RECT`, and `IT_DRAW_TEX_QUAD` (RGBA8888 tinted sprites with optional **bilinear filtering** via `flags & 8`).
- **`.gstate` v3 Multi-Threaded Save States:** Persists `GuestThread` scheduler state, blocking mutexes, semaphores, and event flags with CRC32C verification (keeps full backward compatibility loading `v1` and `v2`).

### Performance & ARM64 Compatibility
- **Lean Native Release (`3.65 MiB` APK / `3,829,467 bytes`):** Built with `-O3 -DNDEBUG -fomit-frame-pointer -fno-rtti -fno-exceptions` and R8 shrinking. `libgunther.so` is `358,968 B` compressed (`882,984 B` raw) on `arm64-v8a` and `378,255 B` compressed (`998,744 B` raw) on `x86_64`.
- **Direct-Slot-Chained 8K Super-Cache (`DecodedInst::nextHint`):** Direct-mapped pre-decoded cache with exact per-page SMC invalidation, zero-dirty-write chained `nextHint` pointers (eliminating per-op hashing on tight loops), 64-instruction burst loop, `kEvenParity[256]`, and slice-cached `tlbLookupFast`.
- **Peephole Super-Instruction Fusion:** Fuses `ALU/TEST/INC/DEC + Jcc` pairs into single cached dispatches (`FusedAluRImmJcc`, `FusedAluRRJcc`, `FusedTestRRJcc`, `FusedIncDecRJcc`), eliminating **1.26M** dispatches on `orbis_selftest.elf`, with expanded IR coverage (`CDQ`/`CQO`, `XCHG`, `XORPS`/`XORPD`/`PXOR`, `MOVAPS`/`MOVUPS`/`MOVDQA`/`MOVDQU`, `CVTSI2SS/SD`, `CVTTSS/SD2SI`, `UCOMISS/SD`).
- **ARM64 / Snapdragon / Dimensity Compatibility Layer (`core/include/gunther/cpu/arm64_compat.h`):** Runtime `getauxval(AT_HWCAP)` ISA detection (`NEON`, `CRC32`, `LSE`, `AES`, `FP16`, `DOTPROD`, `SVE`, core count, tier label `FLAGSHIP` / `HIGH` / `STD`), 4× unrolled 128-bit NEON framebuffer clears (`vst1q_u32`), NEON `vqtbl1q_u8` `BGRA→RGBA` row swizzles, and runtime-guarded ARMv8 hardware CRC32C (`__builtin_arm_crc32cd`).
- **Analytic HD Rasterizer & Zero-Wait Presenter:** Half-space analytic scanline clipping `[xL, xR]` with flat-shaded fast paths, incremental `z`/`r`/`g`/`b` stepping, hoisted frustum checks, and zero-lock TLB `VideoOut` reads for **`540p` / `720p` / `1080p` HD**. Frames present via `frameCv_.notify_one()` (no `4 ms` polling) with hybrid OS-sleep + `1.5 ms` `yield()` tail frame pacing.

### Benchmarks (`v4.0.0` → `v5.0.0` → `v5.1.0`)
Verified with **109/109** passing host C++20 tests (`gunther_tests`). Latest `v6.1.0` host test-suite peaks (Clang 23.1.8 `-O3`): **`orbis_selftest.elf` `50.80 MIPS` (`127.0 FPS`)**, **`orbis_plasma.elf` `36.03 MIPS` (`90.1 FPS`)**, **`orbis_starfield.elf` `6,151.7 FPS`**, and **`orbis_cube.elf` `4,359.7 FPS`**. Prior 3-way same-run progression (`v4.0.0` → `v5.0.0` → `v5.1.0`):

| Homebrew ELF | Workload | `v4.0.0` | `v5.0.0` (Cache ON) | `v5.1.0` (Fused + Analytic Scanline) | vs `v4.0.0` |
| :--- | :--- | :---: | :---: | :---: | :---: |
| `orbis_starfield.elf` | PM4 `IB` + `DRAW_INDEX_2` + `EOP` (2M instrs) | `1,123.14 ms` (`4,674 FPS`) | `1,055.20 ms` (`4,975 FPS`) | **`934.32 ms` (`5,619.1 FPS`)** | **`+20.2%` FPS** *(`+12.9%` vs v5)* |
| `orbis_cube.elf` | PM4 `DRAW_INDEX_AUTO` + SSE2 3D cube (2M instrs) | `690.41 ms` (`2,571 FPS`) | `435.28 ms` (`4,078 FPS`) | **`439.99 ms` (`4,034.2 FPS`)** | **`1.57×` (+56.9% FPS)** |
| `orbis_plasma.elf` | Pixel-by-pixel plasma + audio synth (5M instrs) | `343.60 ms` (`14.55 MIPS` / `34.9 FPS`) | `185.10 ms` (`27.01 MIPS` / `64.8 FPS`) | **`173.75 ms` (`28.78 MIPS` / `69.1 FPS`)** | **`1.98×` faster** *(`2.77×` vs OFF)* |
| `orbis_selftest.elf` | Pixel-by-pixel x86-64 framebuffer (5M instrs) | `227.48 ms` (`21.98 MIPS` / `39.6 FPS`) | `124.63 ms` (`40.12 MIPS` / `72.2 FPS`) | **`113.95 ms` (`43.88 MIPS` / `79.0 FPS`)** | **`2.00×` faster** *(`3.37×` vs OFF)* |

### UI, Orientation & Gameplay
- **Valkyrie Hardware Emblem (`ValkyrieEmblem.kt`):** Sleek geometric monochrome silicon-die + inverted V-prism emblem with rotating radial calibration ticks, state-reactive pulse bars (`IDLE`, `RUNNING`, `PAUSED`, `FAULT`, `SCAN`, `NOMINAL`), tap-to-ping calibration ring, matching adaptive launcher icon, and hero artwork ([`gunther_emblem.svg`](docs/images/gunther_emblem.svg) / [`gunther_emblem.png`](docs/images/gunther_emblem.png)).
- **Brutalist Monochrome Hardware UI:** Sharp `2.dp–4.dp` corners, `1.dp` hairlines, dot-matrix canvas, tabular monospace counters (`tnum`), `150 ms` tab crossfade, live Valkyrie telemetry strips (`JIT`, `VK PIPE`, `HLE SYM`, `PRX`, `ARENA`), and a 4-tab inverted bottom deck:
  - **`01 DECK`:** 2-column cartridge grid with procedural monochrome artwork (`CartridgeArt.kt`), live search, relative last-played timestamps, `SORT: IDX / RECENT / PLAYS / A-Z`, Quick-Resume auto-save strip, live 4-cell Project Valkyrie status strip, persistent imported `.elf`/`.self` library (`LibraryStore`), and per-title overrides (`TitleConfigStore`).
  - **`02 LAB`:** Header matrix + preservation checksums (`BIN`), live as-you-type SHA-1 NID calculator (`NID`), line-numbered `DISASM` / `GLSL 450` toggle (`GCN`), proportional address-space map + live 128-byte Hex/ASCII viewer (`MEM`), and `A+`–`F` Stability Grade Stamp + **Valkyrie 7.2 Runtime Subsystems** matrix + on-device micro-benchmark (`DOC`).
  - **`03 LOGS`:** Live filterable console (`ALL` | `HLE` | `WARN/ERR` | `STDOUT` via `nativeGetStdoutText()`), substring search, follow toggle, Copy All, and Clear.
  - **`04 SYS`:** Performance presets (`BATTERY 30Hz | BALANCED 60Hz | MAX TURBO`), Vulkan resolution scale (`0.50x–1.00x`), Tier-1 AArch64 hot-loop JIT toggle, Adaptive Thermal Governor (ADPF, `BALANCED | AGGRESSIVE`), 6-axis gyro/motion toggle (`scePad`), connected Bluetooth/USB gamepad readout, haptic test, and settings reset.
- **Smart Vertical-to-Horizontal Orientation:** `AUTO_LANDSCAPE` (default) keeps menus portrait/natural and automatically switches to `SCREEN_ORIENTATION_SENSOR_LANDSCAPE` on game launch, restoring on exit. Includes `LOCK_PORTRAIT`, `SYSTEM_FREE`, and a mid-game `ROT: L/P` drawer toggle.
- **Gameplay HUD & Controls:** Sleek `38.dp` landscape top bar, hold-to-turbo (`FF▸`), optional CRT micro-scanlines, `320 ms` boot splash, slide-down Quick Control Drawer (`S0`–`S3` + `AUTO` slots, speed, **live `JIT` / `SCL` / `GYRO` / `ADPF` toggles**, scaling filter, step, reset), Frame Budget Bar, `1% Low FPS`, live `JIT`/`VK PIPE`/`BCn`/`HLE SYM`/`PRX` telemetry, Audio Peak VU bar, rolling 60-sample sparklines, Compact Corner Pill, native `ACTION_SEND` crash report sharing, and Canvas-drawn DualShock 4 touch overlay with live `scePadSetLightBar` RGB strip, dual-motor rumble (`vibL`/`vibS`), and Bluetooth/USB gamepad passthrough.

### Emulation Core & Preservation
- **x86-64 / SSE4.1 / BMI1 CPU Interpreter (`core/src/cpu/`):** 64-bit GPRs, `RFLAGS`, `FS`/`GS` bases (Orbis TLS `fs:[0]`), `XMM0`–`XMM15`, `CPUID` (AMD Jaguar), `RDTSC`, `SYSCALL`, `DIV`/`IDIV` `#DE` guards, `CMPXCHG`/`XADD`/`MOVBE`/`CRC32C`/`TZCNT`/`LZCNT`/`POPCNT`/`BSWAP`/`CMOVcc`/`SETcc`/`REP` string ops, SSE/SSE2/SSE4.1 scalar & packed FP/int ops, breakpoints, and disassembler.
- **Orbis Binary Loaders & Authentic NID Linker (`core/src/loader/`):** ELF64 & unencrypted PS4 SELF (`0x1D3D154F`) loader (cleanly refuses encrypted SELFs), RFC 3174 SHA-1 + Orbis suffix 11-char Base64 NID dynamic linker (`DT_NEEDED`, `PT_SCE_DYNLIBDATA`, `JUMP_SLOT`/`GLOB_DAT`/`RELATIVE`/`64`), binary `PARAM.SFO` parser, `\x7FCNT` PKG inspector, and preservation checksums (**Size, CRC32C, FNV-1a 64, SHA-1**).
- **16 Orbis HLE Modules & Raw Syscalls (`core/src/hle/`):** `libkernel`, `libSceVideoOut`, `libSceGnmDriver`, `libScePad`, `libSceAudioOut`, `libSceSysmodule`, `libSceUserService`, `libSceSystemService`, `libSceRtc`, `libSceLibcInternal`, `libSceSaveData` (`/savedata0`), `libSceAppContent` (`/tmp`), `libSceCommonDialog`, `libSceMsgDialog`, `libScePlayGo`, `libSceNpManager`, plus FreeBSD/Orbis syscalls (`read`, `write`, `open`, `close`, `lseek`, `mmap`, `munmap`, `mprotect`, `clock_gettime`, `gettimeofday`, `nanosleep`, `thr_self`, `sysarch`, `getrandom`, `exit`).
- **Liverpool PM4 GPU & GCN 1.1 → GLSL 450 Lifter (`core/src/gpu/`):** Parses Type-3 PM4 packets (`SET_*_REG`, `INDEX_TYPE`, `DRAW_INDEX_AUTO`, `DRAW_INDEX_2`, `INDIRECT_BUFFER` chaining, `DMA_DATA`, `EVENT_WRITE_EOP`, `RELEASE_MEM`, `CLEAR_STATE`), depth-buffered RGBA8888 rasterizer, `VideoOut` `R8G8B8A8`/`B8G8R8A8` scanout, GCN 1.1 disassembler, and cached GLSL 450 shader lifter (`translateGcnToGlsl`).
- **Preservation Safety & Diagnostics:** Copy-on-write **Time-Travel Rewind Ring Buffer**, CRC32C-verified zero-page-compressed atomic **`.gstate` v2** save states (v1 compatible) + auto-save resume thumbnails, **Orbis Flight Recorder & Stability Doctor** (unresolved NID tracker, PM4 opcode histogram, `A+`–`F` grade), and a runaway spin-loop **Execution Watchdog**.

---

## Bundled Orbis Homebrew & Test Binaries

| Title ID | File | What It Exercises |
| :--- | :--- | :--- |
| **`BREW00005`** | **`games/BREW00005/` (`ZERO-VECTOR`)** | **Playable 60 FPS `/app0` arcade shooter** — loads `/app0/assets/level.dat`, textured 8×8 RGBA ship/enemy sprites (`IT_DRAW_TEX_QUAD`), additive glow particles (`CB_BLEND0_CONTROL`), plasma bolts, waves, lives, score HUD, DS4 rumble/lightbar, and synthesized laser/boom audio |
| `BREW00001` | `orbis_cube.elf` | 3D rotating cube using x86-64 + SSE2 + `sinf`/`cosf`, real PM4 Type-3 `DRAW_INDEX_AUTO`, DualShock 4 steering, lightbar RGB, stereo audio chime |
| `BREW00002` | `orbis_plasma.elf` | Animated `VideoOut` pixel buffer plasma + interactive DualShock 4 PCM chord synthesizer on AAudio |
| `BREW00003` | `orbis_selftest.elf` | Live 8-check diagnostic (ALU, `IDIV`/`CQO`, `CPUID` Jaguar, TLS `fs:[0]`, SSE2 FP, SSE2 `PADDD`, DirectMem, Libc `malloc`/`free`) + live Pad bar |
| `BREW00004` | `orbis_starfield.elf` | Indexed 3D octahedron driven by PM4 `IT_INDIRECT_BUFFER` chaining, `IT_INDEX_TYPE`, `IT_DRAW_INDEX_2`, and `IT_EVENT_WRITE_EOP` GPU fence writeback |
| Inspector Sample | `sample_homebrew.pkg` | Unencrypted `\x7FCNT` fake-PKG containing entry table and embedded `PARAM.SFO` |

---

## Installing on Android

1. Download the latest APK from [GitHub Releases](https://github.com/simpmix/Gunther/releases/latest), or build `v7.3.0` from source below.
2. Install on Android 9.0+ (`minSdk 28`, `arm64-v8a` or `x86_64`) via your file manager or ADB:
   ```bash
   adb install -r app-release.apk
   ```
3. Launch **`ZERO-VECTOR`** (`BREW00005`) or any bundled demo immediately, tap **`+ /APP0 DIR`** to mount an extracted unencrypted Orbis game folder (`eboot.bin` + `sce_sys/param.sfo`), or tap **`LOAD BIN / PKG`** to launch an `.elf`/`.self` or extract/inspect an unencrypted fake `.pkg`.

---

## Building from Source

### 1. Regenerate bundled homebrew assets (optional — committed in repo)
```bash
python3 tools/build_sample_homebrew.py
```

### 2. Build & run the C++20 host unit & integration test suite
```bash
cmake -S core -B build-host -DGUNTHER_BUILD_TESTS=ON
cmake --build build-host --parallel
./build-host/gunther_tests app/src/main/assets/homebrew
```

### 3. Build the Android APK
Requires JDK 17, Android SDK 35, NDK `27.2.12479018`, and CMake `3.22.1`:
```bash
gradle :app:assembleRelease
```
Output: `app/build/outputs/apk/release/app-release.apk`.

---

## Documentation

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — Internal design, memory map, PM4 & GCN lifter, `.gstate` format
- [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) — Honest compatibility status by feature & binary type
- [docs/HOMEBREW_DEV.md](docs/HOMEBREW_DEV.md) — Writing custom Orbis x86-64 ELF64 homebrew for Gunther
- [CHANGELOG.md](CHANGELOG.md) — Release history
- [CONTRIBUTING.md](CONTRIBUTING.md) — Clean-room contribution guidelines

## License

MIT License — see [LICENSE](LICENSE).
