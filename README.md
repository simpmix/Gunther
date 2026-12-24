<p align="center">
  <img src="docs/images/gunther_mascot.png" alt="Günther — UNIT // 0x4F monochrome manga mascot" width="260" />
</p>

# Gunther — Clean-Room PS4 (Orbis OS) Emulator for Android

![Build CI](https://github.com/simpmix/Gunther/actions/workflows/build.yml/badge.svg)
![Version](https://img.shields.io/badge/release-v5.0.0-000000)
![APK Size](https://img.shields.io/badge/APK%20size-3.52%20MiB-18181B)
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

## Key Features & Innovations (v5.0.0)

- **Leaner & Faster Native Core (`3.52 MiB` APK / `3,688,319 bytes`):** Compiled with `-O3 -DNDEBUG -fomit-frame-pointer -fno-rtti -fno-exceptions` (`libgunther.so`: `298,537 B` / `292 KiB` compressed on `arm64-v8a` with native NEON + runtime-guarded ARMv8 CRC32C, `314,318 B` / `307 KiB` on `x86_64`).
- **ARM64 / Snapdragon / Dimensity Compatibility Layer (`core/include/gunther/cpu/arm64_compat.h`):** Runtime `getauxval(AT_HWCAP)` ISA probe (`NEON`, `CRC32`, `LSE`, `AES`, `FP16`, `DOTPROD`, `SVE`, core count & tier label), 4× unrolled 128-bit NEON framebuffer clears (`vst1q_u32`), NEON `vqtbl1q_u8` `BGRA→RGBA` row swizzles, and runtime-guarded ARMv8 hardware CRC32C (`__builtin_arm_crc32cd`). *(Honest note: this is a native-accelerated IR/super-instruction compatibility layer, not yet a raw AArch64 dynamic binary recompiler/JIT.)*
- **Peephole Super-Instruction Fusion & Analytic HD Rasterizer:** Fuses `ALU/TEST/INC/DEC + Jcc` pairs in `X86_64Cpu` (eliminating **1.26M** dispatches on `orbis_selftest.elf`), expands `DecodedInst` with `CDQ`/`CQO`/`XCHG`/`XORPS`/`MOVAPS`/`CVTSI2SS`/`CVTTSS2SI`/`UCOMISS`, analytically clips convex triangle scanlines `[xL, xR]` for **`540p`/`720p`/`1080p` HD**, and uses hybrid OS-sleep + `1.5 ms` `yield()` tail frame pacing.
- **Smart Vertical-to-Horizontal Orientation & Preservation Tools:** `AUTO_LANDSCAPE` keeps menus portrait/natural and automatically switches to `SCREEN_ORIENTATION_SENSOR_LANDSCAPE` on game launch (with mid-game `ROT: L/P` drawer toggle and `LOCK_PORTRAIT` / `SYSTEM_FREE` modes); `02 LAB → BIN` computes preservation checksums (`Size`, `CRC32C`, `FNV-1a 64`, `SHA-1`); `SparklineChart` draws a dashed `60Hz`/`30Hz` target line.
- **Up to 3.34× Faster x86-64 Interpreter (`X86_64Cpu::DecodedInst`):** 8,192-entry direct-mapped pre-decoded instruction cache (`100.0%` hit rate on bundled demos) with exact per-page self-modifying code (`isCode` / `codeGen_`) invalidation, 64-instruction burst loop, `kEvenParity[256]` lookup table, and slice-cached `tlbLookupFast` (eliminates per-instruction `ldar` acquire barriers on ARM64).
- **Accelerated Liverpool PM4 GPU & Zero-Wait Presenter:** Flat-shaded triangle fast path, incremental `z`/`r`/`g`/`b` stepping, hoisted frustum `z` checks, convex scanline early-exit, 64-bit pair clears, zero-lock TLB `VideoOut` row reads, and condition-variable Vulkan presentation (`frameCv_.notify_one()`, replacing `4ms` polling).
- **Multi-Slot Saves, Per-Title Config & Live Hex Lab:** `S0`–`S3` save slots + `AUTO` inside the Quick Control Drawer, per-cartridge overrides (`TitleConfigStore`: res/FPS/speed/filter/audio), live 128-byte guest Hex & ASCII viewer (`02 LAB → MEM → HEX`), and an on-device Cache OFF vs ON micro-benchmark (`02 LAB → DOC` & `04 SYS`).
- **Gameplay & Deck Polish:** Hold-to-Fast-Forward (`FF▸`), optional CRT micro-scanlines, `320ms` CRT-lock boot splash, Frame Budget Bar + `1% Low FPS` + Cache Hit % + Audio Peak VU bar, Compact Corner Pill, native `ACTION_SEND` crash report sharing, one-tap performance presets (`BATTERY 30Hz | BALANCED 60Hz | MAX TURBO`), pulsing status LED, and `SORT: IDX / RECENT / PLAYS / A-Z`.
- **Günther Mascot Identity (`UNIT // 0x4F`):** Live animated monochrome Compose vector anime mascot (`GuntherMascot.kt`) with spring-hop tap interaction, deadpan `GuntherQuips`, reactive moods (`IDLE`, `RUNNING`, `PAUSED`, `FAULT`, `INSPECT`, `HAPPY`, `GLUM`), monochrome adaptive launcher icon, and standalone poster art ([`docs/images/gunther_mascot.svg`](docs/images/gunther_mascot.svg) / [`gunther_mascot.png`](docs/images/gunther_mascot.png)).
- **Brutalist Monochrome Hardware UI:** Sharp `2.dp–4.dp` corners, `1.dp` hairlines, blueprint dot-matrix canvas, corner registration brackets, tabular monospace counters (`tnum`), custom inverted bottom deck (`01 DECK`, `02 LAB`, `03 LOGS`, `04 SYS`), 2-column cartridge sleeve grid with procedural monochrome artwork (`CartridgeArt.kt`), Quick-Resume auto-save strip, uncluttered gameplay bar with slide-down Quick Control Drawer, Fault Recovery Sheet, and Canvas-drawn DualShock 4 glyphs (preserving live `scePadSetLightBar` strip).
- **Persistent User Library & Live `LOGS` Console:** Imported `.elf`/`.self` files persist in `filesDir/library/` with play count, last-played metadata, and deletion (`LibraryStore`). Dedicated `03 LOGS` tab filters `ALL` | `HLE` | `WARN/ERR` | `STDOUT` (`nativeGetStdoutText()`), search, auto-scroll, Copy All, and Clear.
- **Upgraded Reverse Lab (`02 LAB`):** Parsed key-value header matrix (`BIN`), live as-you-type SHA-1 NID calculator + quick Orbis symbol presets (`NID`), line-numbered `DISASM` / `GLSL 450` toggle (`GCN`), proportional virtual address-space bars (`MEM`), and `A+`–`F` Stability Grade Stamp paired with reactive Günther (`DOC`).
- **Hardware Settings Deck (`04 SYS`):** Numbered hairline sections (`01`–`06`), live Bluetooth/USB gamepad detection & names, `TEST HAPTICS` pulse, `RESET ALL SETTINGS`, and `ABOUT GUNTHER`.
- **Time-Travel Rewind Ring Buffer:** Automatic copy-on-write deduplicated 4 KiB page snapshots (zero pages stored as `nullptr`) enabling instant rollback mid-gameplay or fault recovery.
- **CRC32C `.gstate` v2 Save States & Auto-Save Resume:** Atomic write-then-rename, zero-page compression, full CPU/memory/heap/GPU/HLE persistence (v1 compatible), tamper rejection, and automatic `.auto.gstate` + PNG thumbnail on exit / system Back gesture.
- **Orbis Flight Recorder, Live Sparkline Profiler & Watchdog:** Rolling 60-sample frame latency/MIPS sparklines inside the HUD, `avg`/`p95`/`max`/`jitter` metrics, unresolved NID stub tracker, PM4 opcode histogram, `A+`–`F` stability grade, copyable report, speed cycle (`0.5x`/`1x`/`2x`/`MAX`), and tight-spin runaway loop watchdog.
- **100/100 Passing Host C++20 Tests & 3-Way Same-Run Benchmarks (`v4.0.0` → `v5.0.0` → `v5.1.0`, Clang 23.1.8 `-O3`):**

| Homebrew ELF | Workload | `v4.0.0` | `v5.0.0` (Cache ON) | `v5.1.0` (Fused + Analytic Scanline) | Total vs `v4.0.0` |
| :--- | :--- | :---: | :---: | :---: | :---: |
| `orbis_starfield.elf` | PM4 `IB` + `DRAW_INDEX_2` + `EOP` (2M instrs) | `1,123.14 ms` (`4,674 FPS`) | `1,055.20 ms` (`4,975 FPS`) | **`934.32 ms` (`5,619.1 FPS`)** | **`+20.2%` FPS** *(`+12.9%` vs v5)* |
| `orbis_cube.elf` | PM4 `DRAW_INDEX_AUTO` + SSE2 3D cube (2M instrs) | `690.41 ms` (`2,571 FPS`) | `435.28 ms` (`4,078 FPS`) | **`439.99 ms` (`4,034.2 FPS`)** | **`1.57×` (+56.9% FPS)** |
| `orbis_plasma.elf` | Pixel-by-pixel plasma + audio synth (5M instrs) | `343.60 ms` (`14.55 MIPS` / `34.9 FPS`) | `185.10 ms` (`27.01 MIPS` / `64.8 FPS`) | **`173.75 ms` (`28.78 MIPS` / `69.1 FPS`)** | **`1.98×` faster** *(`2.77×` vs OFF)* |
| `orbis_selftest.elf` | Pixel-by-pixel x86-64 framebuffer (5M instrs) | `227.48 ms` (`21.98 MIPS` / `39.6 FPS`) | `124.63 ms` (`40.12 MIPS` / `72.2 FPS`) | **`113.95 ms` (`43.88 MIPS` / `79.0 FPS`)** | **`2.00×` faster** *(`3.37×` vs OFF)* |

*(All 3 versions were run back-to-back in the same command under identical clock/thermal conditions; `v5.1.0` fuses **1.26M** dispatches out of `orbis_selftest.elf`'s 5M-instruction workload.)*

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

1. Build from source below (output: `app/build/outputs/apk/release/app-release.apk`, **3.52 MiB**), or grab the latest published build from [Releases](https://github.com/simpmix/Gunther/releases).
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
