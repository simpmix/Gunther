<p align="center">
  <img src="docs/images/gunther_emblem.png" alt="Gunther — Project Valkyrie Sheared Monolith emblem" width="240" />
</p>

# Gunther — Clean-Room PS4 (Orbis OS) Emulator for Android

![Build CI](https://github.com/simpmix/Gunther/actions/workflows/build.yml/badge.svg)
![Version](https://img.shields.io/badge/release-v7.5.0-000000)
![Platform](https://img.shields.io/badge/platform-Android%209%2B%20(ARM64%20%7C%20x86__64)-18181B)
![License](https://img.shields.io/badge/license-MIT-3F3F46)

**Gunther** (**Project Valkyrie**) is a clean-room C++20 PlayStation 4 (Orbis OS) emulator core and Android app styled with an original **JoJo × Gunther editorial** Jetpack Compose UI, **5 live cross-fading themes**, an interactive **Sheared Monolith** crest, an original **~8.2 s 5-section concert-hall symphony orchestra cold-boot theme** (`StartupOrchestra`), procedural `UiSfx`, a **6-phase live hardware-probe, tuning & shader/texture-preloading startup screen** (`CPU → BENCH → GPU → TUNE → CACHE → READY`), and a predictive **Thermal Sweet Spot** governor (`BigOnly` core affinity + low-heat pacing). Under the hood it pairs a hardened Vulkan 1.1+ backend (`LiverpoolVkBackend` + TBDR batching + indexed draw ring + FIFO thermal pacing + multi-pool descriptors + hardware-probed anisotropy + persistent atomic `VkPipelineCache`), AAudio 48 kHz + ATRAC9 IMDCT audio, an 8K pre-decoded fused x86-64/AVX1/SSE4.1/BMI1 interpreter with a live **Tier-1 AArch64 hot-loop JIT** (`Gunther-DynIR`, incl. packed FP/SIMD physics ops), deterministic cooperative `pthread` multi-threading, multi-module PRX `DynamicLinker`, `OrbisArena`, **`/app0` game-folder mounting**, **30+ Orbis HLE modules (478 unique symbols)**, and a GCN 1.1 → SPIR-V 1.3 (`DS` LDS + `MUBUF` SSBO) + Sea Islands detiler/BCn GPU pipeline.

> **Honest Clean-Room Scope:** Gunther executes **unencrypted/extracted x86-64 Orbis game folders (`/app0` + `eboot.bin` + `sce_sys/param.sfo`), ELF64/fSELF binaries, and unencrypted fake/homebrew PKGs**. It ships **no Sony DRM keys** and **does not decrypt or execute encrypted commercial retail PS4 PKGs/SELFs**. While Project Valkyrie includes a live Tier-1 AArch64 hot-loop JIT, `VkPipeline` compiler, and GCN 1.1 → SPIR-V 1.3 translator, full commercial retail AAA compatibility remains work-in-progress. See [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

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
    ELF["Orbis ELF64 / fSELF / PRX / fPKG"] --> Loader["PRX DynamicLinker + SHA-1 NIDs"]
    Loader --> Mem["OrbisArena + Sparse 64-bit Memory / TLB"]
    Mem --> CPU["Fused x86-64/AVX1 + Tier-1 AArch64 JIT"]
    CPU --> HLE["30+ Orbis HLE Modules + stdio + Pthreads"]
    HLE --> GPU["Liverpool PM4 + Detiler / BCn / SPIR-V 1.3"]
    HLE --> Audio["ATRAC9 IMDCT + 48 kHz AudioMixer"]
    HLE --> Pad["DS4 Input + 6-Axis Motion + Rumble"]
    GPU --> VK["LiverpoolVkBackend (Vulkan 1.1+ Multi-Pool)"]
    Audio --> AA["Android AAudio Low-Latency Sink"]
    UI["Editorial Compose UI + Preloader + ADPF"] --> VK
    UI --> Pad
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for memory layout, `.gstate` format details, PM4 handling, and shader lifting notes.

---

## Features & Highlights (`v7.5.0`)

### Concert-Hall Symphony Boot, 6-Phase Hardware Probe, Per-SoC Tuning & Thermal Sweet Spot (`v7.5.0`)
- **~8.2 s 5-Section Concert-Hall Symphony Orchestra (`StartupOrchestra.kt`):** Pure-Kotlin zero-asset **44.1 kHz stereo 16-bit PCM** synthesizer streamed via `AudioTrack`: **Double Bass & Cello** (`D2`/`A2`/`D3`/`F#3`, bowed sawtooth + bow-rosin attack noise + `165/310 Hz` wood body formants), **10-desk stereo Viola & Violin choir** (per-desk vibrato `4.7–5.8 Hz` + `290/540/2250 Hz` body formant EQ), **French Horn choir** (`D3`/`A3`/`D4`/`F#4`, dynamic brass waveshaping + `1350 Hz` roll-off), **Timpani roll crescendo → `4.05 s` felt-mallet downbeat**, and an **11-note D Lydian Concert Harp glissando + Celesta** harmonic bells. Routed through asymmetric stereo early reflections (`17/29/43/61 ms`) → 4 damped prime comb filters + 2 cascaded allpass diffusers per channel → speaker-safe **`55 Hz` HPF** → soft tape limiter calibrated at **`~0.52` peak**, with `RINGER_MODE_NORMAL` + `bootChimeEnabled` checks, `250 ms` cosine fade-out on skip/launch, and `PREVIEW` / `STOP ◼` controls in `04 SYS`.
- **6-Phase Real Boot Hardware Probe & Micro-Bench (`arm64_compat.*`, `vulkan_renderer.*`, `jni_bridge.cpp`):** Runs live **`CPU → BENCH → GPU → TUNE → CACHE → READY`** phases at startup across Android 9.0+ **Snapdragon** (Adreno `6xx`/`7xx`/`8xx`), **MediaTek Dimensity** (Mali/Immortalis), **Samsung Exynos** (Mali & Xclipse RDNA), **Tensor**, **Kirin**, and generic **ARM64 / x86-64** devices using a headless Vulkan capability probe (`probeHardwareCapabilities()`) plus a **`64 MiB` NEON fill & `16 MiB` CRC32C** micro-benchmark (`runCpuProbeBench()`).
- **Custom Per-SoC / Per-GPU Runtime Tuning (`computeHardwareTuningProfile()` + `VulkanRenderer::applyTuningProfile()`):** Automatically tunes **FP16 vs FP32** fragment precision, **BCn pre-decode hint**, **anisotropy cap**, **descriptor pool chunk size**, **VB/IB arena sizing**, **JIT hot threshold & burst cap**, and **sweet-spot resolution scale cap** per detected chipset/GPU.
- **28-Shader Starter Bank & 8 Staple Pre-Warmed Textures (`vulkan_gpu_backend.cpp`, `texture_cache.cpp`):** Expands the GCN 1.1 → SPIR-V 1.3 pre-warm bank to **28 starter shaders (+BCn compute shader)** and adds `TextureCache::preloadCommonTextures()` pre-warming **8 staple textures** (`1×1` white/black/transparent/flat-normal, `4×4` Bayer dither, `8×8` checker, `64×64` radial glow, `256×1` linear→sRGB LUT) alongside representative VS×PS & compute pipeline warmup.
- **Upgraded Startup & Hardware Readout UI (`StartupLoadingScreen.kt`, `SettingsScreen.kt`):** Displays all **6 live phases**, a live **Hardware Tuning Card**, and a comfortable **`~5.4 s` hold** synchronized with the symphonic opening (always instantly skippable via **`SKIP ▸`**), paired with a compact **Hardware Tuning Profile** readout card in `04 SYS` showing SoC/GPU labels, `tuneSummary`, CPU/CRC MB/s, FP16/FP32 + BCn + Aniso + JIT cap badges, and `Textures Warmed` alongside shader cache stats.
- **Thermal Sweet Spot, Indexed Draw Ring & Engine Overdrive (base `v7.5.0`):** Predictive `ThermalGovernor` (`PRIME PEAK` / `SWEET SPOT` / `COOL GUARD` / `THERMAL SAVE`), `CoreClass::BigOnly` / `PrimeOnly` affinity, low-heat pacing (`0.20 ms` OS-sleep tail), `kMaxJitCompilesPerSlice = 4u` burst cap, `drawIbArena_` indexed draw ring (`1 → 8 MiB`), thermal-safe `VK_PRESENT_MODE_FIFO_KHR`, SOP1 bit ops & folding (`s_not_b32`, `s_brev_b32`, `s_bcnt1_i32_b32`, `s_ff1_i32_b32`, `v_min3`/`v_max3`), `IMUL imm` / `TEST imm32` / `BSF` / `BSR` lifter ops, and **`478` unique Orbis HLE symbols (`0` duplicates)**.

### JoJo × Gunther Editorial UI, Multi-Pool Vulkan & Physics SIMD JIT (`v7.4.0`)
- **Original JoJo × Gunther Editorial UI & 5 Live Themes:** Built on the calmed Persona polish (`2.5–4.dp` subtle slants, `1.dp` hairline cards, smooth `220 ms` `animateColorAsState` cross-fades, directional `AnimatedContent` tab slides, gliding bottom-nav indicator, spring detents, and zero-asset synthesized `UiSfx` via 44.1 kHz WAV / `SoundPool`) with refined Araki-inspired diamond/checker ribbon accents, toggleable whisper-alpha `ゴ` impulse particles, brief diagonal launch/switch action speed-lines, a **Hero Spotlight / Last-Played** card, and a live mini system-pulse + shader counter strip. Cycle all **5 persisted live themes** (`PHANTOM` / `PHM`, `VELVET` / `VLV`, `MIDNIGHT` / `MDN`, **`MORIOH` / `MRH`**, **`STARLIGHT` / `STR`**) from `01 DECK` or `04 SYS`.
- **Interactive Sheared Monolith Crest (`ValkyrieEmblem.kt` + [`gunther_emblem.svg`](docs/images/gunther_emblem.svg) / [`gunther_emblem.png`](docs/images/gunther_emblem.png)):** Architectural Sheared Monolith Project Valkyrie sigil with drag/tilt 3D perspective wobble, touch-triggered shear glitch flash, expanding aura ring, impulse glyph bursts, haptic/`UiSfx` feedback, matching adaptive launcher icon, and updated `v7.4.0` museum plate artwork featuring a refined Araki-inspired diamond/checker accent line.
- **Real Dynamic Shader-Preloading Startup Screen (`StartupLoadingScreen.kt` + `LiverpoolVkBackend::preloadShaders`):** Opens straight into live preloading (`nativeStartPreload()` + `nativeGetPreloadStatusJson()` polling at ~80 ms) across real `CACHE → SPIRV → VULKAN → READY` phases with tabular counters (`shadersCached`, `shadersCompiled`, `pipelinesWarmed`, `elapsedMs`), skewed progress bar, `SKIP` action, and diagonal shear + fade exit into `01 DECK`. Compiles the starter GCN 1.1 bank into `PersistentShaderCache` on a thread-safe background worker, warms `VkPipelineCache`, persists `.gshc` / `.pcache` atomically when dirty, and exposes non-blocking `nativePrewarmGameShaders()` + in-app re-warm controls.
- **Vulkan Multi-Pool Descriptors, Anisotropy & Expanded GCN 1.1 → SPIR-V 1.3:** Extends TBDR batching, double-buffered `HostArena` rings, `TextureCache`, and atomic dirty-tracked caches with a **multi-pool `VkDescriptorPool` allocator** (growing cleanly past 64 textures up to 256 cached textures), hardware-probed **`samplerAnisotropy`** (`4.0f` linear sampler when supported), strict `VK_TIMEOUT` / `VK_ERROR_DEVICE_LOST` / `VK_SUBOPTIMAL_KHR` / zero-extent swapchain guards, and new GCN 1.1 → SPIR-V 1.3 opcodes (`v_ffbh_u32` / `FindUMsb`, `v_ffbl_b32` / `FindILsb`, `v_sad_u32`, `s_abs_i32`, `s_min/max_i32/u32`, and unordered/inverse float `VOPC` compares, keeping `RelaxedPrecision` strictly float-only).
- **Packed FP/SIMD Physics JIT, Frame-Pacing Clamp & HLEs:** Lifts strict prefix-guarded packed FP/SIMD physics ops (`SUBPS`, `MULPS`, `DIVPS`, `MINPS`, `MAXPS`, `SQRTPS`, `ANDPS`, `ORPS`, `XORPS`, `PADDD`, `PSUBD`) across `x86_lifter`, `IrInterpreter`, and `AArch64JitBackend` (building on `MOVZX`/`MOVSX`/`MOVSXD`/`TEST` memory forms and `ir_optimizer` `defSize` safety), audits `X86_64Cpu` FP/physics & `MXCSR` FTZ/DAZ edge cases (including x86 vs ARM64 `NaN`/`-0.0` `MINPS`/`MAXPS` parity), clamps runaway `nextFrameDeadlineUs` drift in `Emulator::workerLoop()` to avoid suspend/resume fast-forward spikes, shortens `teleMutex_` holds, and adds bounded Orbis physics/threading/boot HLE symbols.

### Core Platform & Prior Milestones (Through `v7.3.0` / `5d08c7e`)
- **Live Tier-1 AArch64 Hot-Loop JIT (`Gunther-DynIR`):** Lazily promotes hot guest loops directly inside `X86_64Cpu::runBatch()` on `__aarch64__` hosts with W^X dual-view `memfd` arenas, linear-scan allocation, lazy dead-`RFLAGS` elimination, `usedXmmMask` NEON save/restore, exact `codeGen` SMC invalidation, and `qemu-aarch64` CI oracle verification.
- **Hardened GPU Pipeline (`LiverpoolVkBackend` + `TextureCache` + SPIR-V 1.3):** Real `VkGraphicsPipeline` compilation, `DS` LDS `Workgroup` arrays + `MUBUF` SSBO bindings, `SOP2`/`SOPC`/`s_cselect` lowering, Sea Islands `Thin1D`/`Thin2D` Morton detiler, BC1–BC5 / BC7 → `RGBA8888` decoder, `.gshc` v2 stage/binding validation, and atomic dirty-tracked cache persistence.
- **Multi-Module PRX `DynamicLinker`, `OrbisArena` & Cooperative Multi-Threading:** Auto-loads `/app0/sce_module/*.prx` / `*.sprx`, scales direct memory up to `5.375 GiB` with `memfd` aliasing, runs deterministic cooperative `GuestThread` pthreads/mutexes/condvars/semaphores/event flags, mounts `/app0` game folders (`param.sfo` + `DT_INIT_ARRAY`), and unpacks unencrypted fake-PKG containers safely (refusing encrypted retail PKGs).
- **Audio & Preservation:** Clean-room cosine-windowed overlap-add **ATRAC9 IMDCT** kernel + `sceAjmBatchStartBuffer` walking, phase-continuous `AudioMixer::pushResampledStereo()`, 48 kHz AAudio low-latency sink, copy-on-write **Time-Travel Rewind Ring Buffer**, CRC32C-verified zero-page-compressed atomic **`.gstate` v3** save states (v1/v2 compatible), **Orbis Flight Recorder & Stability Doctor** (`A+`–`F`), and runaway spin-loop **Execution Watchdog**.
- **ARM64 Compat & Fast Tier-0 Interpreter:** 8K pre-decoded direct-slot-chained super-cache (`DecodedInst::nextHint`), peephole `ALU/TEST/INC/DEC + Jcc` fusion, 64-entry TLB, runtime `getauxval(AT_HWCAP)` detection (`NEON`, `CRC32`, `LSE`, `AES`, `FP16`, `DOTPROD`, `SVE`), NEON framebuffer clears & `BGRA→RGBA` swizzles, analytic convex scanline rasterizer, and zero-wait `frameCv_` presentation.

### Verification & Historical Benchmarks
- **Verified `v7.5.0` Release (`versionCode = 15`, in-place upgrade):** **`203/203`** passing host C++20 tests (`0` warnings, `0` failures), **`58/58`** `spirv-val --target-env vulkan1.1` OK (all 28 starter shaders incl. 17 `_relaxed` FP16 fragment variants + BCn CS + 12 extra modules), **`478`** unique Orbis HLE `registerFunc` symbols (`0` duplicates), **`StartupOrchestra.kt`** offline DSP check (`8.20 s`, peak `0.376/0.428` vs `0.52` ceiling, RMS `-20.60 dBFS`, DC `<5e-5`, `0` clipping, `0` NaN, exact `0.0` silence tail), and Android `:app:assembleRelease` **`BUILD SUCCESSFUL`** (`0` Kotlin warnings, **`4.32 MiB`** / `4,532,315 bytes`, SHA-256 `948A03F390A5A87165185EC8D4265B9ADB2912DF330306593420EBC76F7A2408`). **No physical Android device is currently attached** (`adb devices` empty), so real-device audio, thermal, and vendor-GPU validation remains pending hardware testing.
- **Historical 3-Way Host `-O3` Progression (`v4.0.0` → `v5.0.0` → `v5.1.0`, identical run):**

| Homebrew ELF | Workload | `v4.0.0` | `v5.0.0` (Cache ON) | `v5.1.0` (Fused + Analytic Scanline) | vs `v4.0.0` |
| :--- | :--- | :---: | :---: | :---: | :---: |
| `orbis_starfield.elf` | PM4 `IB` + `DRAW_INDEX_2` + `EOP` (2M instrs) | `1,123.14 ms` (`4,674 FPS`) | `1,055.20 ms` (`4,975 FPS`) | **`934.32 ms` (`5,619.1 FPS`)** | **`+20.2%` FPS** *(`+12.9%` vs v5)* |
| `orbis_cube.elf` | PM4 `DRAW_INDEX_AUTO` + SSE2 3D cube (2M instrs) | `690.41 ms` (`2,571 FPS`) | `435.28 ms` (`4,078 FPS`) | **`439.99 ms` (`4,034.2 FPS`)** | **`1.57×` (+56.9% FPS)** |
| `orbis_plasma.elf` | Pixel-by-pixel plasma + audio synth (5M instrs) | `343.60 ms` (`14.55 MIPS` / `34.9 FPS`) | `185.10 ms` (`27.01 MIPS` / `64.8 FPS`) | **`173.75 ms` (`28.78 MIPS` / `69.1 FPS`)** | **`1.98×` faster** *(`2.77×` vs OFF)* |
| `orbis_selftest.elf` | Pixel-by-pixel x86-64 framebuffer (5M instrs) | `227.48 ms` (`21.98 MIPS` / `39.6 FPS`) | `124.63 ms` (`40.12 MIPS` / `72.2 FPS`) | **`113.95 ms` (`43.88 MIPS` / `79.0 FPS`)** | **`2.00×` faster** *(`3.37×` vs OFF)* |

### App Screens, Controls & Emulation Subsystems
- **4-Tab Editorial Deck:**
  - **`01 DECK`:** Hero Spotlight / Last-Played card, live system-pulse + shader-preload counter strip, 1-tap **5-theme cycle pill** (`PHM` / `VLV` / `MDN` / `MRH` / `STR`), 2-column cartridge grid (`CartridgeArt.kt`), search, `SORT: IDX / RECENT / PLAYS / A-Z`, Quick-Resume auto-save strip, **`LOAD PKG / ELF`**, **`+ /APP0 DIR`**, persistent `LibraryStore`, and per-title overrides (`TitleConfigStore`).
  - **`02 LAB`:** Header matrix + preservation checksums (`BIN`: Size, CRC32C, FNV-1a 64, SHA-1), live SHA-1 NID calculator (`NID`), `DISASM` / `GLSL 450` viewer (`GCN`), proportional address-space map + 128-byte Hex/ASCII viewer (`MEM`), and `A+`–`F` Stability Grade Stamp + **Valkyrie Runtime Subsystems** matrix + on-device micro-benchmark (`DOC`).
  - **`03 LOGS`:** Live filterable console (`ALL` | `HLE` | `WARN/ERR` | `STDOUT` via `nativeGetStdoutText()`), substring search, follow toggle, Copy All, and Clear.
  - **`04 SYS`:** Performance presets (`BATTERY 30Hz | BALANCED 60Hz | MAX TURBO`), **5 live theme selector**, **`Boot Orchestra Theme` (`PREVIEW` / `STOP ◼`)**, **`UI SFX` toggle**, **Hardware Tuning Profile readout** (SoC/GPU, `tuneSummary`, CPU/CRC MB/s, FP16/FP32, BCn, Aniso, JIT cap, textures warmed), **shader pre-warm controls**, **Thermal Sweet Spot** governor card (`BALANCED | AGGRESSIVE`), Vulkan resolution scale (`0.50x–1.00x`), Tier-1 AArch64 hot-loop JIT toggle, 6-axis gyro/motion toggle, connected Bluetooth/USB gamepad readout, haptic test, and settings reset.
- **Smart Orientation & Gameplay HUD:** `AUTO_LANDSCAPE` (plus `LOCK_PORTRAIT`, `SYSTEM_FREE`, and mid-game `ROT: L/P`), `38.dp` landscape top bar, hold-to-turbo (`FF▸`), optional CRT micro-scanlines, slide-down Quick Control Drawer (`S0`–`S3` + `AUTO` slots, speed, live `JIT` / `SCL` / `GYRO` / `ADPF` toggles, scaling filter, step, reset), Frame Budget Bar, `1% Low FPS`, Audio Peak VU bar, rolling 60-sample sparklines, Compact Corner Pill, native `ACTION_SEND` crash report sharing, and stylized Canvas-drawn DualShock 4 touch overlay with live `scePadSetLightBar` RGB strip, dual-motor rumble (`vibL`/`vibS`), and Bluetooth/USB gamepad passthrough.
- **30+ Orbis HLE Modules (478 Unique Symbols) & Loaders:** `libkernel`, `libSceVideoOut`, `libSceGnmDriver`, `libScePad`, `libSceAudioOut`, `libSceSysmodule`, `libSceUserService`, `libSceSystemService`, `libSceRtc`, `libSceLibcInternal`, `libSceSaveData`, `libSceAppContent`, `libSceCommonDialog`, `libSceMsgDialog`, `libScePlayGo`, `libSceNpManager`, `libSceAjm`, `libSceVideodec`, `libSceAvPlayer`, `libSceFiber`, `libSceImeDialog`, `libSceSaveDataDialog`, `libSceNpTrophy`, `libSceNet`/`NetCtl`/`Http`/`Ssl`, `libSceRandom`, `libSceDiscMap`, `libSceAudio3d`, plus FreeBSD/Orbis syscalls, ELF64/unencrypted fSELF/PRX loading, `PARAM.SFO`, and `\x7FCNT` fake-PKG inspection/extraction.

---

## Bundled Orbis Homebrew & Test Binaries

| Title ID | File | What It Exercises |
| :--- | :--- | :--- |
| **`BREW00005`** | **`games/BREW00005/` (`ZERO-VECTOR`)** | **Playable 60 FPS `/app0` arcade shooter** — loads `/app0/assets/level.dat`, textured 8×8 RGBA ship/enemy sprites (`IT_DRAW_TEX_QUAD`), additive glow particles (`CB_BLEND0_CONTROL`), enemy return fire, plasma bolts, waves, lives, score HUD, DS4 rumble/lightbar, and synthesized laser/boom audio |
| `BREW00001` | `orbis_cube.elf` | 3D rotating cube using x86-64 + SSE2 + `sinf`/`cosf`, real PM4 Type-3 `DRAW_INDEX_AUTO`, DualShock 4 steering, lightbar RGB, stereo audio chime |
| `BREW00002` | `orbis_plasma.elf` | Animated `VideoOut` pixel buffer plasma + interactive DualShock 4 PCM chord synthesizer on AAudio |
| `BREW00003` | `orbis_selftest.elf` | Live 8-check diagnostic (ALU, `IDIV`/`CQO`, `CPUID` Jaguar, TLS `fs:[0]`, SSE2 FP, SSE2 `PADDD`, DirectMem, Libc `malloc`/`free`) + live Pad bar |
| `BREW00004` | `orbis_starfield.elf` | Indexed 3D octahedron driven by PM4 `IT_INDIRECT_BUFFER` chaining, `IT_INDEX_TYPE`, `IT_DRAW_INDEX_2`, and `IT_EVENT_WRITE_EOP` GPU fence writeback |
| Inspector Sample | `sample_homebrew.pkg` | Unencrypted `\x7FCNT` fake-PKG containing entry table and embedded `PARAM.SFO` |

---

## Installing on Android

1. Download the latest APK from [GitHub Releases](https://github.com/simpmix/Gunther/releases/latest), or build `v7.5.0` from source below.
2. Install on Android 9.0+ (`minSdk 28`, `arm64-v8a` or `x86_64`) via your file manager or ADB:
   ```bash
   adb install -r app-release.apk
   ```
3. Wait briefly through the **6-phase live hardware-probe, tuning & shader/texture-preloading startup screen** (`CPU → BENCH → GPU → TUNE → CACHE → READY`, `~5.4 s` comfortable hold paired with the symphonic boot theme — or tap **`SKIP ▸`** to enter immediately while caching finishes in the background), then launch **`ZERO-VECTOR`** (`BREW00005`) or any bundled demo, tap **`+ /APP0 DIR`** to mount an extracted unencrypted Orbis game folder (`eboot.bin` + `sce_sys/param.sfo`), or tap **`LOAD PKG / ELF`** to launch an `.elf`/`.self` or extract/inspect an unencrypted fake `.pkg`.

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
