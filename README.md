<p align="center">
  <img src="docs/images/gunther_mascot.png" alt="Günther — UNIT // 0x4F monochrome manga mascot" width="260" />
</p>

# Gunther — Clean-Room PS4 (Orbis OS) Emulator for Android

![Build CI](https://github.com/simpmix/Gunther/actions/workflows/build.yml/badge.svg)
![Version](https://img.shields.io/badge/release-v4.0.0-000000)
![APK Size](https://img.shields.io/badge/APK%20size-3.46%20MiB-18181B)
![Platform](https://img.shields.io/badge/platform-Android%209%2B%20(ARM64%20%7C%20x86__64)-18181B)
![License](https://img.shields.io/badge/license-MIT-3F3F46)

**Gunther** is a clean-room C++20 PlayStation 4 (Orbis OS) emulator core and **OLED black-and-white industrial hardware** Android application featuring **Günther (`UNIT // 0x4F`)** — a weird, avant-garde monochrome female anime mascot with an asymmetric choppy bob, broken oscilloscope ahoge, barcode hairclip, hypnotic spiral eye, and live reactive bolted CRT monocle. Under the hood: Kotlin / Jetpack Compose UI, hardened Vulkan 1.1+ swapchain presenter, AAudio 48 kHz stereo sink with underrun fade-out, x86-64/SSE4.1/BMI1 CPU interpreter, Orbis SHA-1 NID dynamic linker, 12 HLE modules, AMD GCN 1.1 PM4 command processor, cached GCN-to-GLSL 450 shader IR lifter, **Time-Travel Rewind Ring Buffer**, **CRC32C-verified `.gstate` v2 save states**, **Orbis Flight Recorder & Stability Doctor**, **live sparkline frame profiler**, **execution watchdog**, persistent user library, dedicated live `LOGS` console, and bundled x86-64 Orbis homebrew demos.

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

## Key Features & Innovations (v4.0.0)

- **Lean Monochrome Android Release APK:** **3.46 MiB** (`3,632,567 bytes`) — `libgunther.so`: 294 KiB (`301,363 B`) compressed on `arm64-v8a`, 306 KiB (`313,497 B`) on `x86_64`, R8 minified + resource shrunk.
- **Günther Mascot Identity (`UNIT // 0x4F`):** Live animated monochrome Compose vector anime mascot (`GuntherMascot.kt`) with spring-hop tap interaction, deadpan `GuntherQuips`, reactive moods (`IDLE`, `RUNNING`, `PAUSED`, `FAULT`, `INSPECT`, `HAPPY`, `GLUM`), monochrome adaptive launcher icon, and standalone poster art ([`docs/images/gunther_mascot.svg`](docs/images/gunther_mascot.svg) / [`gunther_mascot.png`](docs/images/gunther_mascot.png)).
- **Brutalist Monochrome Hardware UI:** Sharp `2.dp–4.dp` corners, `1.dp` hairlines, blueprint dot-matrix canvas, corner registration brackets, tabular monospace counters (`tnum`), custom inverted bottom deck (`01 DECK`, `02 LAB`, `03 LOGS`, `04 SYS`), 2-column cartridge sleeve grid with procedural monochrome artwork (`CartridgeArt.kt`), Quick-Resume auto-save strip, uncluttered gameplay bar with slide-down Quick Control Drawer, Fault Recovery Sheet, and Canvas-drawn DualShock 4 glyphs (preserving live `scePadSetLightBar` strip).
- **Persistent User Library & Live `LOGS` Console:** Imported `.elf`/`.self` files persist in `filesDir/library/` with play count, last-played metadata, and deletion (`LibraryStore`). Dedicated `03 LOGS` tab filters `ALL` | `HLE` | `WARN/ERR` | `STDOUT` (`nativeGetStdoutText()`), search, auto-scroll, Copy All, and Clear.
- **Upgraded Reverse Lab (`02 LAB`):** Parsed key-value header matrix (`BIN`), live as-you-type SHA-1 NID calculator + quick Orbis symbol presets (`NID`), line-numbered `DISASM` / `GLSL 450` toggle (`GCN`), proportional virtual address-space bars (`MEM`), and `A+`–`F` Stability Grade Stamp paired with reactive Günther (`DOC`).
- **Hardware Settings Deck (`04 SYS`):** Numbered hairline sections (`01`–`06`), live Bluetooth/USB gamepad detection & names, `TEST HAPTICS` pulse, `RESET ALL SETTINGS`, and `ABOUT GUNTHER`.
- **Time-Travel Rewind Ring Buffer:** Automatic copy-on-write deduplicated 4 KiB page snapshots (zero pages stored as `nullptr`) enabling instant rollback mid-gameplay or fault recovery.
- **CRC32C `.gstate` v2 Save States & Auto-Save Resume:** Atomic write-then-rename, zero-page compression, full CPU/memory/heap/GPU/HLE persistence (v1 compatible), tamper rejection, and automatic `.auto.gstate` + PNG thumbnail on exit / system Back gesture.
- **Orbis Flight Recorder, Live Sparkline Profiler & Watchdog:** Rolling 60-sample frame latency/MIPS sparklines inside the HUD, `avg`/`p95`/`max`/`jitter` metrics, unresolved NID stub tracker, PM4 opcode histogram, `A+`–`F` stability grade, copyable report, speed cycle (`0.5x`/`1x`/`2x`/`MAX`), and tight-spin runaway loop watchdog.
- **97/97 Passing Host C++20 Tests & Benchmarks (`-O3`, Clang 23.1.8, Intel Core i7-8665U @ 1.90GHz):**

| Homebrew ELF | Workload | `gunther_tests` (200k / 1.2M instrs, warmed) | A/B `bench.exe` Median (2M / 5M instrs, v3 vs v2.1.0) |
| :--- | :--- | :---: | :---: |
| `orbis_starfield.elf` | PM4 `IT_INDIRECT_BUFFER` + batched `IT_DRAW_INDEX_2` + `EOP` (320×180) | **4,425–4,436 FPS** (`1.69 MIPS`) | **4,695 FPS** (`1.79 MIPS`) vs `4,593 FPS` |
| `orbis_cube.elf` | PM4 `IT_DRAW_INDEX_AUTO` + SSE2 3D cube (320×180) | **2,400–2,820 FPS** (`2.70–3.17 MIPS`) | **2,744 FPS** (`3.09 MIPS`) vs `2,854 FPS` |
| `orbis_selftest.elf` | Pixel-by-pixel x86-64 software framebuffer (guest 160×90, host 320×180) | **15.04–17.92 MIPS** (`37.6–44.8 FPS`) | **18.67 MIPS** (`33.6 FPS`) vs `19.43 MIPS` |
| `orbis_plasma.elf` | Pixel-by-pixel x86-64 plasma + live audio synth (guest 160×90, host 320×180) | **13.86–19.30 MIPS** (`34.7–48.2 FPS`) | **15.39 MIPS** (`36.9 FPS`) vs `16.18 MIPS` |

*(5-round alternating A/B test comparing v3 — after fixing the v3 `IMUL` `__int128`, cold `fault(const char*)`, and out-of-line `readReg`/`mod==3` regressions — against `HEAD`/v2.1.0 compiled with identical Clang 23.1.8 `-O3` flags shows parity within ~4% laptop turbo/scheduler variance: v3 ranges `4,318–4,868 FPS` starfield, `2,462–2,855 FPS` cube, `15.12–21.26 MIPS` selftest, `14.04–19.18 MIPS` plasma vs v2.1.0 ranges `3,807–5,042 FPS`, `2,694–2,966 FPS`, `17.66–22.24 MIPS`, `14.34–18.81 MIPS`. On a cold/throttled ~1.5 GHz battery clock, **both** v3 and v2.1.0 drop proportionally (e.g., `~2,424–2,863 FPS` starfield, `~1,618–1,838 FPS` cube, `~10.4–11.3 MIPS` selftest, `~8.2–8.4 MIPS` plasma). `gunther_tests` also runs shorter instruction budgets than `bench.exe` — 200k vs 2M for cube/starfield and 1.2M vs 5M for selftest/plasma — and `selftest` averages more frames/M instructions early in its 1.2M window.)*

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
- **Binary Save / Load States (`.gstate` v2, v1 compatible)**
  - Castagnoli CRC32C-verified, zero-page-compressed, atomic write-then-rename snapshots of CPU registers/XMM/RIP/TLS, memory pages & allocator metadata, GPU registers/backbuffer, DS4 lightbar, and HLE handles — callable from C++ and from the Android top toolbar (`Save` / `Load`)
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

1. Build from source below (output: `app/build/outputs/apk/release/app-release.apk`, **3.46 MiB**), or grab the latest published build from [Releases](https://github.com/simpmix/Gunther/releases).
2. Sideload via ADB or file manager on Android 9.0+ (`minSdk 28`, `arm64-v8a` or `x86_64`):
   ```bash
   adb install -r app/build/outputs/apk/release/app-release.apk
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
