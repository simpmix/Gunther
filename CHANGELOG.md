# Changelog

## [4.0.0] - 2026-12-24

### Added — Günther Mascot Identity & Brutalist Monochrome Hardware Redesign
- **Meet Günther (`UNIT // 0x4F`):** Weird, avant-garde monochrome female anime mascot featuring an asymmetric choppy bob, broken oscilloscope ahoge, `0x4F` barcode hairclip, diamond earring, bolted CRT visor monocle with live reactive waveform/reticle/flatline/error states, hypnotic spiral deadpan right eye with sleepless hatching, crooked snaggletooth smirk, and oversized high-collar lab turtleneck.
  - Live animated Compose vector mascot (`GuntherMascot.kt`, tap-to-hop spring physics + cycling deadpan `GuntherQuips`, reactive moods: `IDLE`, `RUNNING`, `PAUSED`, `FAULT`, `INSPECT`, `HAPPY`, `GLUM`).
  - Redesigned monochrome adaptive launcher icon (`ic_launcher_foreground.xml` / `ic_launcher_background.xml`).
  - High-resolution zine poster artwork in `docs/images/gunther_mascot.png` & `docs/images/gunther_mascot.svg`.
- **Anti-Slop Industrial Hardware UI Overhaul:** Replaced rounded Material template cards and default `NavigationBar` with sharp `2.dp–4.dp` radii, `1.dp` hairlines, blueprint dot-matrix canvas, corner registration brackets, tabular monospace typography (`fontFeatureSettings = "tnum"`), and a custom numbered inverted bottom deck (`01 DECK`, `02 LAB`, `03 LOGS`, `04 SYS`).
- **2-Column Tactile Cartridge Grid & Procedural Sleeve Art (`CartridgeArt.kt`):** Bespoke geometric monochrome sleeve artwork per Title ID (isometric cube, moiré interference waves, 8-bar matrix, faceted octahedron, hex reticle), index stamps, play-count badges, saved-thumbnail previews, and a Quick-Resume auto-save strip.
- **Persistent User Library (`LibraryStore`):** Imported `.elf`/`.self` files are copied into `filesDir/library/` and persist across app restarts with play count, last-played timestamps, and one-tap deletion.
- **Dedicated Live Console Tab (`03 LOGS` — `LogsScreen.kt`):** Real-time terminal viewer with `ALL` | `HLE` | `WARN/ERR` | `STDOUT` filter tabs (wired to new `nativeGetStdoutText()` JNI export), substring search, follow/auto-scroll toggle, Copy All, and Clear.
- **Uncluttered Gameplay Chrome & Quick Control Drawer (`EmulatorScreen.kt`):** Replaced the cramped 11-icon portrait toolbar with 4 primary actions (`PAUSE/PLAY`, `REWIND`, `HUD`, `⋮`) plus a slide-down monochrome Quick Control Drawer (`STEP +1`, `SAVE`, `LOAD`, `SHOT`, `0.5x/1x/2x/MAX`, `LINEAR/NEAREST`, `TOUCH ON/OFF`, `COLD RESET`, `QUIT TO DECK`), CRT corner registration ticks, and a Fault Recovery Sheet featuring `GuntherMood.FAULT`.
- **Canvas-Drawn DualShock 4 Overlay (`DualShockOverlay.kt`):** Crisp geometric `△ ○ ✕ □` and directional glyphs drawn directly on `Canvas`, crosshair analog ring ticks, and live Bluetooth/USB hardware gamepad indicator badge (`InputDevice.getDeviceIds()`).
- **Upgraded Reverse Lab (`02 LAB` — `InspectorScreen.kt`):** Parsed key-value header matrix on `BIN`, live as-you-type SHA-1 NID calculator + quick Orbis symbol presets on `NID`, `DISASM` vs `GLSL 450` toggle with line numbers on `GCN`, proportional visual address-space bars on `MEM`, and a brutalist `A+`–`F` Stability Grade Stamp paired with reactive Günther on `DOC`.
- **Hardware Settings Deck (`04 SYS` — `SettingsScreen.kt`):** Numbered hairline sections (`01`–`06`), live connected Bluetooth/USB controller names, `TEST HAPTICS` trigger, `RESET ALL SETTINGS`, and `06 ABOUT GUNTHER` card linking to GitHub.

## [3.0.0] - 2026-12-23

### Added — Personal Innovations & Monochrome Redesign
- **Time-Travel Rewind Ring Buffer (`core/include/gunther/emulator/rewind_buffer.h`):** Automatic copy-on-write deduplicated 4 KiB page snapshot ring buffer (zero pages stored as `nullptr`, unchanged pages shared via `std::shared_ptr`) with configurable capture interval (`0.6s`/`1.2s`/`2.5s`), toolbar Rewind button, and one-tap fault recovery.
- **Orbis Flight Recorder & Stability Doctor (`core/include/gunther/diagnostics/flight_recorder.h`):** Tracks CPU instruction mix, top PM4 opcodes, unresolved NID stub hit counts, audio underruns, guarded faults, watchdog hits, frame pacing jitter, and composite `A+`–`F` stability grade, with a dedicated `DOCTOR` Inspector tab and one-tap Copy Report.
- **Rolling 60-Sample Frame Profiler & Monochrome Sparkline HUD (`SparklineChart.kt`):** Live frame-latency (`avg`, `p95`, `max`, `jitter`) and CPU MIPS sparklines drawn directly inside the emulator overlay.
- **Playback Speed Control, Auto-Save Resume & PNG Thumbnail Capture:** Cycle `0.5x`/`1.0x`/`2.0x`/`MAX` (turbo unthrottled) live; optional auto-save `.auto.gstate` on exit/Back gesture with **RESUME AUTO-SAVE** badge on Library cards; native RGBA -> Android PNG thumbnail/screenshot export.
- **Persistent Preferences (`SettingsStore`):** All display, speed, scaling filter, audio, touch control, rewind, auto-save, watchdog, and profile settings persist via `SharedPreferences`.
- **Sleek OLED Black-and-White UI Redesign:** Pure `#000000` / `#FFFFFF` monochrome palette, hairline dividers, segmented Inspector tabs (`BIN` | `NID` | `GCN` | `MEM` | `DOCTOR`), library category filters (`ALL` | `PM4` | `VIDEO` | `DIAG`), smoked-glass monochrome DualShock 4 overlay (preserving the live hardware `scePadSetLightBar` strip), and redesigned monochrome prism launcher icon.

### Fixed & Hardened — Stability & Accuracy
- **Synchronized Worker Barrier (`Emulator::pauseWorkerAndWait`):** Closed races between the CPU worker thread and `saveState`, `loadState`, `rewindSteps`, `configure`, `reset`, and `telemetry` polling (`stateMutex_` + `syncMutex_` + `idleCv_`, eliminating TOCTOU wakeup gaps).
- **CRC32C-Verified `.gstate` v2 Save States (`core/include/gunther/common/crc32c.h`):** Atomic write-then-rename, zero-page compression, full restoration of heap free-list metadata, regions, direct allocations, GPU registers/backbuffer, and HLE handles (videoOut, audioPorts, equeues, flipEventEqueues, RNG), with tamper/truncation rejection and v1 backward compatibility.
- **Execution Watchdog:** Cleanly halts tight runaway spin loops (e.g., `jmp $`) without hanging the app.
- **x86-64 CPU Fixes & Expansion (`core/src/cpu/x86_64_cpu.cpp`):** Fixed `AH`/`CH`/`DH`/`BH` high-byte register decoding without REX, `REX.B` + `0x90` (`XCHG r8d, eax`), `DIV`/`IDIV` overflow / `INT32_MIN / -1` / `INT128_MIN / -1` guarded `#DE` faults (no host SIGFPE), `ROL`/`ROR` 64-bit shift-by-0 UB, `CVTT*` NaN/Inf indefinite integer results, `IMUL` OF/CF flags on `0x69`/`0x6B`, `UNPCK*PD`, `SHUFPD`, `PSHUFHW`/`PSHUFLW`, and `CVTPS2PD`/`CVTPD2PS`. Added `BT`/`BTS`/`BTR`/`BTC` r/m,r, `SHLD`/`SHRD`, `PCMPEQ*`, `PCMPGT*`, `PMOVMSKB`, `MOVMSKPS/PD`, `PMULLW`, `PMULUDQ`, `PUNPCKL*/H*`, `PSLLW/PSRLW/PSRAW`, `PSLLQ/PSRLQ/PSLLDQ/PSRLDQ`, `CMPPS/PD/SS/SD`, `MOVNTPS`/`MOVNTDQ`, `LFENCE`/`MFENCE`/`SFENCE`/`LDMXCSR`/`STMXCSR`, `PREFETCH*`, `ROUNDSS`/`ROUNDSD`, `PEXTRD`/`PINSRD`, `PTEST`, `<bit>` intrinsics, bulk cross-page `REP STOS`/`REP MOVS`, and 1-entry hot code-page cache.
- **Liverpool GPU & GCN Decoder Hardening:** Batch-cached `IT_DRAW_INDEX_2` index/vertex reads into persistent scratch buffers (eliminating per-vertex locks/allocs), `NaN`/`Inf` vertex guards, `PA_SC_SCREEN_SCISSOR` clipping, optional `PA_SU_SC_MODE_CNTL` culling, PM4 opcode histogram, FNV-1a shader analysis/GLSL cache, and `SOPC`/`VOP3` (`v_mad_f32`/`v_fma_f32`) decoding.
- **Vulkan & Audio Hardening:** `VulkanRenderer::resizeSurface` reuses existing `VkDevice` instead of rebuilding Vulkan on resize; bounded 500 ms `vkWaitForFences` timeout + guaranteed fence-reset ordering + `BLIT_SRC`/`BLIT_DST` capability checks prevent driver deadlocks; pure black letterbox clear; fixed `sceAudioOutOutput` `param == 2` (Float Mono upmix instead of 2x over-read); added atomic-safe `AudioMixer::reset()` and smooth exponential underrun fade-out.
- **HLE & Loader Hardening:** Real SysV AMD64 variadic formatting for `printf`/`sprintf`/`snprintf`; wired `sceVideoOutAddFlipEvent` into equeues; added `sceKernelVirtualQuery`, `sceKernelMprotect`, `sceKernelGetCompiledSdkVersion`, `sceKernelCheckReachability`, `sceKernelGetModuleList`, pthread mutexattr/condwait/rwlock/yield helpers, and extra libc string/math functions; integer overflow & `phEntSize < 56` guards in `elf_loader.cpp` and `sfo_parser.cpp`; `BackHandler` in `EmulatorScreen.kt`.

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
