# Gunther — Clean-Room PS4 (Orbis OS) Emulator for Android

![Build CI](https://github.com/simpmix/Gunther/actions/workflows/build.yml/badge.svg)
![Version](https://img.shields.io/badge/release-v2.1.0-3B82FF)
![APK Size](https://img.shields.io/badge/APK%20size-3.19%20MiB-10B981)
![Platform](https://img.shields.io/badge/platform-Android%209%2B%20(ARM64%20%7C%20x86__64)-10B981)
![License](https://img.shields.io/badge/license-MIT-8B5CF6)

**Gunther** is a clean-room C++20 PlayStation 4 (Orbis OS) emulator core and Android application featuring a Kotlin / Jetpack Compose UI, Vulkan 1.1+ swapchain presenter, AAudio 48 kHz stereo sink, x86-64/SSE4.1/BMI1 CPU interpreter, Orbis SHA-1 NID dynamic linker, 12 HLE modules, AMD GCN 1.1 PM4 command processor, GCN-to-GLSL 450 shader IR lifter, binary `.gstate` save/load states, and bundled x86-64 Orbis homebrew demos.

> **Honest Scope:** Gunther executes **unencrypted x86-64 Orbis ELF64 and fSELF homebrew binaries** and inspects `PARAM.SFO` / `\x7FCNT` PKG containers. It does **not** decrypt or run encrypted commercial retail PS4 AAA games, and does not yet include an x86-64 → ARM64 JIT recompiler or full GCN 1.1 ISA → SPIR-V compiler pipeline. See [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) for the exact breakdown.

---

## Verified Emulator Output Captures

All four images below are rendered directly by Gunther's emulated x86-64 Orbis ELF64 homebrew demos passing through the CPU interpreter, SHA-1 NID linker, HLE runtime, and Liverpool GPU pipeline:

| Orbis 3D Cube (`BREW00001` — PM4 `DRAW_INDEX_AUTO`) | Orbis Crystal 3D (`BREW00004` — PM4 `IB` + `DRAW_INDEX_2` + `EOP`) |
| :---: | :---: |
| ![Orbis 3D Cube](docs/images/cube_frame.png) | ![Orbis Crystal 3D](docs/images/starfield_frame.png) |
| **Orbis Plasma & Synth (`BREW00002` — `VideoOut` + `AudioOut`)** | **CPU & NID Self-Test (`BREW00003` — 8/8 Checks + Pad)** |
| ![Orbis Plasma](docs/images/plasma_frame.png) | ![Orbis Self-Test](docs/images/selftest_frame.png) |

---

## Architecture Overview

```mermaid
flowchart LR
    ELF["Orbis ELF64 / fSELF / PKG / SFO"] --> Loader["Loader + SHA-1 NID Linker"]
    Loader --> Mem["Sparse 4 KiB 64-bit MemoryManager"]
    Mem --> CPU["x86-64 / SSE4.1 / BMI1 Interpreter"]
    CPU --> HLE["12 Orbis HLE Modules + Syscalls"]
    HLE --> GPU["Liverpool PM4 GPU + Depth Rasterizer"]
    HLE --> Audio["Lock-free 48 kHz AudioMixer"]
    HLE --> Pad["DualShock 4 Input + LightBar"]
    GPU --> VK["Vulkan 1.1+ Swapchain Presenter"]
    Audio --> AA["Android AAudio Low-Latency Sink"]
    UI["Jetpack Compose UI + Immersive Mode"] --> VK
    UI --> Pad
```

For deep technical documentation, read [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

---

## Key Features & Optimizations (v2.1.0)

- **Ultra-Lean Android Release APK:** **3.19 MiB** (`3,345,583 bytes`) — reduced by **94.3%** from v2.0.0's 55.55 MiB by replacing the ~16 MB `material-icons-extended` dependency with inline vector glyphs (`GuntherIcons.kt`), enabling R8 minification + resource shrinking, `-O3 -ffunction-sections -fdata-sections -Wl,--gc-sections`, and compressed native libraries (`libgunther.so`: 218 KB compressed on `arm64-v8a`, 227 KB on `x86_64`).
- **Measured Performance (`-O3`, 64-entry Software TLB, Zero-Copy Fetch & Prefix LUT):**

| Homebrew ELF | Workload | Throughput (i7-8665U host) |
| :--- | :--- | :---: |
| `orbis_starfield.elf` | PM4 `IT_INDIRECT_BUFFER` + `IT_DRAW_INDEX_2` + `EOP` (320×180) | **4,979 FPS** |
| `orbis_cube.elf` | PM4 `IT_DRAW_INDEX_AUTO` + SSE2 3D cube (320×180) | **2,448 FPS** |
| `orbis_selftest.elf` | Pixel-by-pixel x86-64 software framebuffer (160×90) | **21.5 MIPS (38.8 FPS)** |
| `orbis_plasma.elf` | Pixel-by-pixel x86-64 plasma + live audio synth (160×90) | **17.2 MIPS (41.3 FPS)** |

- **x86-64 CPU Interpreter (`core/src/cpu/x86_64_cpu.cpp`)**
  - Direct-mapped 64-entry Software TLB (`MemoryManager::tlbLookup`), zero-copy instruction fetch pointer, and O(1) `kLegacyPrefix[256]` lookup table
  - Full 64-bit GPRs (`RAX`–`R15`), `RFLAGS`, `FS`/`GS` bases (Orbis TLS `fs:[0]`), `XMM0`–`XMM15`
  - Core ALU, `MUL`/`IMUL`/`DIV`/`IDIV`, shifts/rotates, `CMPXCHG`, `XADD`, `MOVNTI`, `MOVBE`, `CRC32C`, `TZCNT`, `LZCNT`, `POPCNT`, `BSF`/`BSR`, `BSWAP`, `CMOVcc`, `SETcc`, `REP MOVS/CMPS/STOS/SCAS`
  - SSE/SSE2/SSE4.1: scalar & packed FP (`ADD`/`SUB`/`MUL`/`DIV`/`SQRT`/`RSQRT`/`RCP`/`MIN`/`MAX`), `UCOMISS`/`UCOMISD`, `UNPCKLPS`/`UNPCKHPS`/`MOVLHPS`/`MOVHLPS`, conversions (`CVTSI2SS/SD`, `CVTTSS2SI/SD2SI`, `CVTDQ2PS`, `CVTTPS2DQ`), packed int (`PADDB/W/D/Q`, `PSUBB/W/D/Q`, `PMULLD`, `PMINSD`, `PMAXSD`, shifts, shuffles)
  - `CPUID` (reports AMD Jaguar), `RDTSC`, `SYSCALL`, breakpoints, and disassembler
- **Orbis Binary Loaders & Authentic NID Linker (`core/src/loader/`)**
  - ELF64 & unencrypted PS4 SELF (`0x1D3D154F`) loader (cleanly detects & refuses encrypted SELFs)
  - RFC 3174 SHA-1 + Orbis suffix 11-character Base64 NID calculator & dynamic relocation linker (`DT_NEEDED`, `PT_SCE_DYNLIBDATA`, `R_X86_64_JUMP_SLOT`, `GLOB_DAT`, `RELATIVE`, `64`)
  - Binary `PARAM.SFO` parser and PS4 `\x7FCNT` PKG header/entry table inspector
- **12 Orbis HLE Modules + FreeBSD/Orbis Syscall Table (`core/src/hle/`)**
  - `libkernel` (timers, clocks, random, direct/flex memory, VFS, equeues, mutex/cond/attr/TLS, `dlsym`, `mmap`)
  - `libSceVideoOut`, `libSceGnmDriver`, `libScePad`, `libSceAudioOut`, `libSceSysmodule`
  - `libSceUserService`, `libSceSystemService`, `libSceRtc`, `libSceLibcInternal`
  - `libSceSaveData` (backed by `/savedata0`), `libSceAppContent` (backed by `/tmp`)
  - Raw `SYSCALL` dispatch for `exit`, `read`, `write`, `open`, `close`, `lseek`, `mmap`, `munmap`, `mprotect`, `getpid`, `clock_gettime`, `gettimeofday`, `nanosleep`, `thr_self`, `sysarch` (`FSBASE`), `getrandom`
- **Liverpool PM4 GPU & GCN 1.1 → GLSL 450 Lifter (`core/src/gpu/`)**
  - Parses AMD GCN 1.1 PM4 Type-3 packets: `IT_SET_CONFIG_REG`, `IT_SET_CONTEXT_REG`, `IT_SET_SH_REG`, `IT_SET_UCONFIG_REG`, `IT_INDEX_TYPE`, `IT_DRAW_INDEX_AUTO`, `IT_DRAW_INDEX_2`, `IT_INDIRECT_BUFFER` chaining, `IT_DMA_DATA`, `IT_EVENT_WRITE_EOP` fence writeback, `IT_RELEASE_MEM`, `IT_CLEAR_STATE`
  - Depth-buffered RGBA8888 software rasterizer + `VideoOut` guest framebuffer copy (`R8G8B8A8` & `B8G8R8A8`)
  - Clean-room GCN 1.1 disassembler + **GLSL 450 shader IR lifter** (`translateGcnToGlsl`)
- **Binary Save / Load States (`.gstate`)**
  - Full CPU register/XMM/RIP/TLS, memory page table, heap cursor, and lightbar snapshots callable from C++ and from the Android top toolbar (`Save` / `Load`)
- **Android App (`app/`)**
  - Vulkan 1.1+ swapchain presenter with selectable **Linear (Smooth)** / **Nearest (Crisp)** scaling filter and graceful `ANativeWindow_lock` fallback
  - Low-latency AAudio 48 kHz stereo float output sink
  - Immersive fullscreen mode while playing (`WindowInsetsControllerCompat`)
  - DualShock 4 translucent touch overlay with haptics and live `scePadSetLightBar` RGB indicator + automatic Bluetooth/USB gamepad passthrough
  - Library, ELF/SELF/PKG/SFO/NID/GCN/GLSL/MemoryMap Inspector, Settings, and toggleable live CPU/GPU/PM4/NID debugger HUD

---

## Bundled Orbis Homebrew & Test Binaries

| Title ID | File | What It Exercises |
| :--- | :--- | :--- |
| `BREW00001` | `orbis_cube.elf` | 3D rotating cube using x86-64 + SSE2 + `sinf`/`cosf`, real PM4 Type-3 `DRAW_INDEX_AUTO`, DualShock 4 steering, lightbar RGB, balanced stereo audio chime |
| `BREW00002` | `orbis_plasma.elf` | Animated `VideoOut` pixel buffer plasma + interactive DualShock 4 PCM chord synthesizer on AAudio |
| `BREW00003` | `orbis_selftest.elf` | Live 8-check diagnostic (ALU, `IDIV`/`CQO`, `CPUID` Jaguar, TLS `fs:[0]`, SSE2 FP, SSE2 `PADDD`, DirectMem, Libc `malloc`/`free`) + live Pad bar |
| `BREW00004` | `orbis_starfield.elf` | Indexed 3D octahedron driven by PM4 `IT_INDIRECT_BUFFER` chaining, `IT_INDEX_TYPE`, `IT_DRAW_INDEX_2`, and `IT_EVENT_WRITE_EOP` GPU fence writeback |
| Inspector Sample | `sample_homebrew.pkg` | Unencrypted `\x7FCNT` fake-PKG containing entry table and embedded `PARAM.SFO` |

---

## Installing on Android

1. Download `Gunther-PS4-Android-v2.1.0.apk` (**3.19 MiB**) from the [Releases](https://github.com/simpmix/Gunther/releases) page (or build from source below).
2. Sideload via ADB or file manager on Android 9.0+ (`minSdk 28`, `arm64-v8a` or `x86_64`):
   ```bash
   adb install -r Gunther-PS4-Android-v2.1.0.apk
   ```
3. Launch one of the 4 bundled homebrew demos immediately, or tap **Load ELF / SELF / PKG** to run an unencrypted Orbis executable or inspect a `.pkg` / `.sfo` file.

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
