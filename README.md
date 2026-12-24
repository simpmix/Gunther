<p align="center">
  <img src="docs/images/gunther_mascot.png" alt="Günther — UNIT // 0x4F monochrome manga mascot" width="240" />
</p>

# Gunther — Clean-Room PS4 (Orbis OS) Emulator for Android

![Build CI](https://github.com/simpmix/Gunther/actions/workflows/build.yml/badge.svg)
![Version](https://img.shields.io/badge/release-v5.1.0-000000)
![APK Size](https://img.shields.io/badge/APK%20size-3.52%20MiB-18181B)
![Platform](https://img.shields.io/badge/platform-Android%209%2B%20(ARM64%20%7C%20x86__64)-18181B)
![License](https://img.shields.io/badge/license-MIT-3F3F46)

**Gunther** is a clean-room C++20 PlayStation 4 (Orbis OS) emulator core and OLED black-and-white Android app fronted by **Günther (`UNIT // 0x4F`)** — an avant-garde monochrome anime mascot with an asymmetric choppy bob, oscilloscope ahoge, barcode hairclip, and live reactive CRT monocle. Built with Kotlin / Jetpack Compose, a hardened Vulkan 1.1+ presenter, AAudio 48 kHz output, an 8K pre-decoded & fused x86-64/SSE4.1/BMI1 interpreter with an ARM64 NEON/CRC32C compatibility layer, 12 Orbis HLE modules, and a Liverpool PM4 GPU pipeline.

> **Honest Scope:** Gunther executes **unencrypted x86-64 Orbis ELF64 and fSELF homebrew binaries** and inspects `PARAM.SFO` / `\x7FCNT` PKG containers. It does **not** decrypt or run encrypted retail commercial PS4 AAA games. Its ARM64 compatibility layer uses runtime-guarded NEON/CRC32C kernels and a pre-decoded fused IR interpreter — not yet a raw AArch64 dynamic binary recompiler (JIT) or a full GCN 1.1 ISA → SPIR-V shader compiler. See [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

---

## Verified Emulator Output Captures

Rendered directly by Gunther's emulated x86-64 Orbis ELF64 homebrew demos through the CPU interpreter, SHA-1 NID linker, HLE runtime, and Liverpool PM4 GPU pipeline:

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
    Loader --> Mem["Sparse 4 KiB 64-bit MemoryManager + TLB"]
    Mem --> CPU["8K Pre-Decoded Fused x86-64 Interpreter"]
    CPU --> Compat["ARM64 Compat Layer (NEON / CRC32C)"]
    CPU --> HLE["12 Orbis HLE Modules + Syscalls"]
    HLE --> GPU["Liverpool PM4 GPU + Analytic Scanline Rasterizer"]
    HLE --> Audio["Lock-free 48 kHz AudioMixer"]
    HLE --> Pad["DualShock 4 Input + LightBar"]
    Compat --> GPU
    GPU --> VK["Zero-Wait Vulkan 1.1+ Swapchain Presenter"]
    Audio --> AA["Android AAudio Low-Latency Sink"]
    UI["Monochrome Compose UI + Smart Landscape"] --> VK
    UI --> Pad
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for memory layout, `.gstate` v2 format, PM4 handling, and shader lifting details.

---

## Features & Highlights (`v5.1.0`)

### Performance & ARM64 Compatibility
- **Lean Native Release (`3.52 MiB` APK / `3,688,319 bytes`):** Built with `-O3 -DNDEBUG -fomit-frame-pointer -fno-rtti -fno-exceptions` and R8 shrinking. `libgunther.so` is `298,537 B` compressed (`717,432 B` raw) on `arm64-v8a` and `314,318 B` compressed (`812,824 B` raw) on `x86_64`.
- **8,192-Entry Pre-Decoded x86-64 Super-Cache (`X86_64Cpu::DecodedInst`):** Direct-mapped pre-decoded cache with exact per-page self-modifying code (`isCode` / `codeGen_`) invalidation, 64-instruction burst loop, `kEvenParity[256]` lookup table, and slice-cached `tlbLookupFast` (eliminating per-instruction `ldar` acquire barriers on ARM64).
- **Peephole Super-Instruction Fusion:** Fuses `ALU/TEST/INC/DEC + Jcc` pairs into single cached dispatches (`FusedAluRImmJcc`, `FusedAluRRJcc`, `FusedTestRRJcc`, `FusedIncDecRJcc`), eliminating **1.26M** dispatches on `orbis_selftest.elf`, with expanded IR coverage (`CDQ`/`CQO`, `XCHG`, `XORPS`/`XORPD`/`PXOR`, `MOVAPS`/`MOVUPS`/`MOVDQA`/`MOVDQU`, `CVTSI2SS/SD`, `CVTTSS/SD2SI`, `UCOMISS/SD`).
- **ARM64 / Snapdragon / Dimensity Compatibility Layer (`core/include/gunther/cpu/arm64_compat.h`):** Runtime `getauxval(AT_HWCAP)` ISA detection (`NEON`, `CRC32`, `LSE`, `AES`, `FP16`, `DOTPROD`, `SVE`, core count, tier label `FLAGSHIP` / `HIGH` / `STD`), 4× unrolled 128-bit NEON framebuffer clears (`vst1q_u32`), NEON `vqtbl1q_u8` `BGRA→RGBA` row swizzles, and runtime-guarded ARMv8 hardware CRC32C (`__builtin_arm_crc32cd`).
- **Analytic HD Rasterizer & Zero-Wait Presenter:** Half-space analytic scanline clipping `[xL, xR]` with flat-shaded fast paths, incremental `z`/`r`/`g`/`b` stepping, hoisted frustum checks, and zero-lock TLB `VideoOut` reads for **`540p` / `720p` / `1080p` HD**. Frames present via `frameCv_.notify_one()` (no `4 ms` polling) with hybrid OS-sleep + `1.5 ms` `yield()` tail frame pacing.

### Benchmarks (`v4.0.0` → `v5.0.0` → `v5.1.0`)
Verified with **100/100** passing host C++20 tests (`gunther_tests`). All three versions below were benchmarked back-to-back in the same run (Clang 23.1.8 `-O3`, identical host clock/thermals):

| Homebrew ELF | Workload | `v4.0.0` | `v5.0.0` (Cache ON) | `v5.1.0` (Fused + Analytic Scanline) | vs `v4.0.0` |
| :--- | :--- | :---: | :---: | :---: | :---: |
| `orbis_starfield.elf` | PM4 `IB` + `DRAW_INDEX_2` + `EOP` (2M instrs) | `1,123.14 ms` (`4,674 FPS`) | `1,055.20 ms` (`4,975 FPS`) | **`934.32 ms` (`5,619.1 FPS`)** | **`+20.2%` FPS** *(`+12.9%` vs v5)* |
| `orbis_cube.elf` | PM4 `DRAW_INDEX_AUTO` + SSE2 3D cube (2M instrs) | `690.41 ms` (`2,571 FPS`) | `435.28 ms` (`4,078 FPS`) | **`439.99 ms` (`4,034.2 FPS`)** | **`1.57×` (+56.9% FPS)** |
| `orbis_plasma.elf` | Pixel-by-pixel plasma + audio synth (5M instrs) | `343.60 ms` (`14.55 MIPS` / `34.9 FPS`) | `185.10 ms` (`27.01 MIPS` / `64.8 FPS`) | **`173.75 ms` (`28.78 MIPS` / `69.1 FPS`)** | **`1.98×` faster** *(`2.77×` vs OFF)* |
| `orbis_selftest.elf` | Pixel-by-pixel x86-64 framebuffer (5M instrs) | `227.48 ms` (`21.98 MIPS` / `39.6 FPS`) | `124.63 ms` (`40.12 MIPS` / `72.2 FPS`) | **`113.95 ms` (`43.88 MIPS` / `79.0 FPS`)** | **`2.00×` faster** *(`3.37×` vs OFF)* |

### UI, Orientation & Gameplay
- **Günther Mascot Identity (`UNIT // 0x4F`):** Live animated Compose vector mascot (`GuntherMascot.kt`) with spring-hop tap physics, deadpan `GuntherQuips`, reactive moods (`IDLE`, `RUNNING`, `PAUSED`, `FAULT`, `INSPECT`, `HAPPY`, `GLUM`), monochrome adaptive launcher icon, and poster art ([`gunther_mascot.svg`](docs/images/gunther_mascot.svg) / [`gunther_mascot.png`](docs/images/gunther_mascot.png)).
- **Brutalist Monochrome Hardware UI:** Sharp `2.dp–4.dp` corners, `1.dp` hairlines, dot-matrix canvas, tabular monospace counters (`tnum`), `150 ms` tab crossfade, and a 4-tab inverted bottom deck:
  - **`01 DECK`:** 2-column cartridge grid with procedural monochrome artwork (`CartridgeArt.kt`), live search, relative last-played timestamps, `SORT: IDX / RECENT / PLAYS / A-Z`, Quick-Resume auto-save strip, host arch badge, persistent imported `.elf`/`.self` library (`LibraryStore`), and per-title overrides (`TitleConfigStore`).
  - **`02 LAB`:** Header matrix + preservation checksums (`BIN`), live as-you-type SHA-1 NID calculator (`NID`), line-numbered `DISASM` / `GLSL 450` toggle (`GCN`), proportional address-space map + live 128-byte Hex/ASCII viewer (`MEM`), and `A+`–`F` Stability Grade Stamp + on-device Cache OFF vs ON & `PM4 720p HD` micro-benchmark (`DOC`).
  - **`03 LOGS`:** Live filterable console (`ALL` | `HLE` | `WARN/ERR` | `STDOUT` via `nativeGetStdoutText()`), substring search, follow toggle, Copy All, and Clear.
  - **`04 SYS`:** Performance presets (`BATTERY 30Hz | BALANCED 60Hz | MAX TURBO`), `540p`/`720p`/`1080p` resolution options, compat-layer telemetry card, connected Bluetooth/USB gamepad readout, haptic test, and settings reset.
- **Smart Vertical-to-Horizontal Orientation:** `AUTO_LANDSCAPE` (default) keeps menus portrait/natural and automatically switches to `SCREEN_ORIENTATION_SENSOR_LANDSCAPE` on game launch, restoring on exit. Includes `LOCK_PORTRAIT`, `SYSTEM_FREE`, and a mid-game `ROT: L/P` drawer toggle.
- **Gameplay HUD & Controls:** Sleek `38.dp` landscape top bar, hold-to-turbo (`FF▸`), optional CRT micro-scanlines, `320 ms` boot splash, slide-down Quick Control Drawer (`S0`–`S3` + `AUTO` slots, speed, scaling filter, screenshot, step, reset), Frame Budget Bar, `1% Low FPS`, Cache Hit %, Fused Ops counter, Audio Peak VU bar, rolling 60-sample sparklines with dashed `60Hz`/`30Hz` target line, Compact Corner Pill, native `ACTION_SEND` crash report sharing, and Canvas-drawn DualShock 4 touch overlay with live `scePadSetLightBar` RGB strip + Bluetooth/USB gamepad passthrough.

### Emulation Core & Preservation
- **x86-64 / SSE4.1 / BMI1 CPU Interpreter (`core/src/cpu/`):** 64-bit GPRs, `RFLAGS`, `FS`/`GS` bases (Orbis TLS `fs:[0]`), `XMM0`–`XMM15`, `CPUID` (AMD Jaguar), `RDTSC`, `SYSCALL`, `DIV`/`IDIV` `#DE` guards, `CMPXCHG`/`XADD`/`MOVBE`/`CRC32C`/`TZCNT`/`LZCNT`/`POPCNT`/`BSWAP`/`CMOVcc`/`SETcc`/`REP` string ops, SSE/SSE2/SSE4.1 scalar & packed FP/int ops, breakpoints, and disassembler.
- **Orbis Binary Loaders & Authentic NID Linker (`core/src/loader/`):** ELF64 & unencrypted PS4 SELF (`0x1D3D154F`) loader (cleanly refuses encrypted SELFs), RFC 3174 SHA-1 + Orbis suffix 11-char Base64 NID dynamic linker (`DT_NEEDED`, `PT_SCE_DYNLIBDATA`, `JUMP_SLOT`/`GLOB_DAT`/`RELATIVE`/`64`), binary `PARAM.SFO` parser, `\x7FCNT` PKG inspector, and preservation checksums (**Size, CRC32C, FNV-1a 64, SHA-1**).
- **12 Orbis HLE Modules & Raw Syscalls (`core/src/hle/`):** `libkernel`, `libSceVideoOut`, `libSceGnmDriver`, `libScePad`, `libSceAudioOut`, `libSceSysmodule`, `libSceUserService`, `libSceSystemService`, `libSceRtc`, `libSceLibcInternal`, `libSceSaveData` (`/savedata0`), `libSceAppContent` (`/tmp`), plus FreeBSD/Orbis syscalls (`read`, `write`, `open`, `close`, `lseek`, `mmap`, `munmap`, `mprotect`, `clock_gettime`, `gettimeofday`, `nanosleep`, `thr_self`, `sysarch`, `getrandom`, `exit`).
- **Liverpool PM4 GPU & GCN 1.1 → GLSL 450 Lifter (`core/src/gpu/`):** Parses Type-3 PM4 packets (`SET_*_REG`, `INDEX_TYPE`, `DRAW_INDEX_AUTO`, `DRAW_INDEX_2`, `INDIRECT_BUFFER` chaining, `DMA_DATA`, `EVENT_WRITE_EOP`, `RELEASE_MEM`, `CLEAR_STATE`), depth-buffered RGBA8888 rasterizer, `VideoOut` `R8G8B8A8`/`B8G8R8A8` scanout, GCN 1.1 disassembler, and cached GLSL 450 shader lifter (`translateGcnToGlsl`).
- **Preservation Safety & Diagnostics:** Copy-on-write **Time-Travel Rewind Ring Buffer**, CRC32C-verified zero-page-compressed atomic **`.gstate` v2** save states (v1 compatible) + auto-save resume thumbnails, **Orbis Flight Recorder & Stability Doctor** (unresolved NID tracker, PM4 opcode histogram, `A+`–`F` grade), and a runaway spin-loop **Execution Watchdog**.

---

## Bundled Orbis Homebrew & Test Binaries

| Title ID | File | What It Exercises |
| :--- | :--- | :--- |
| `BREW00001` | `orbis_cube.elf` | 3D rotating cube using x86-64 + SSE2 + `sinf`/`cosf`, real PM4 Type-3 `DRAW_INDEX_AUTO`, DualShock 4 steering, lightbar RGB, stereo audio chime |
| `BREW00002` | `orbis_plasma.elf` | Animated `VideoOut` pixel buffer plasma + interactive DualShock 4 PCM chord synthesizer on AAudio |
| `BREW00003` | `orbis_selftest.elf` | Live 8-check diagnostic (ALU, `IDIV`/`CQO`, `CPUID` Jaguar, TLS `fs:[0]`, SSE2 FP, SSE2 `PADDD`, DirectMem, Libc `malloc`/`free`) + live Pad bar |
| `BREW00004` | `orbis_starfield.elf` | Indexed 3D octahedron driven by PM4 `IT_INDIRECT_BUFFER` chaining, `IT_INDEX_TYPE`, `IT_DRAW_INDEX_2`, and `IT_EVENT_WRITE_EOP` GPU fence writeback |
| Inspector Sample | `sample_homebrew.pkg` | Unencrypted `\x7FCNT` fake-PKG containing entry table and embedded `PARAM.SFO` |

---

## Installing on Android

1. Download **`Gunther-PS4-Android-v5.1.0.apk`** (`3.52 MiB`) from [GitHub Releases](https://github.com/simpmix/Gunther/releases/latest), or build it from source below.
2. Install on Android 9.0+ (`minSdk 28`, `arm64-v8a` or `x86_64`) via your file manager or ADB:
   ```bash
   adb install -r Gunther-PS4-Android-v5.1.0.apk
   ```
3. Launch any of the 4 bundled homebrew demos immediately, or import an unencrypted Orbis `.elf`/`.self` or inspect a `.pkg`/`.sfo` from `01 DECK`.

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
