# Changelog

## [7.5.0] - 2027-01-02 — Concert-Hall Symphony Boot, 6-Phase Hardware Probe & Tuning, Thermal Sweet Spot & Engine Overdrive

### Added & Upgraded
- **Concert-Hall Symphony Orchestra Cold-Boot Theme (`ui/audio/StartupOrchestra.kt`, `StartupLoadingScreen.kt`, `SettingsScreen.kt`):**
  - Pure-Kotlin zero-asset **44.1 kHz stereo 16-bit PCM** synthesizer (**`~8.2 s`**) streamed via `AudioTrack` across 5 symphonic sections: **Double Bass & Cello** (`D2`/`A2`/`D3`/`F#3`, bowed sawtooth + bow-rosin attack noise + `165/310 Hz` wood body formants), **10-desk stereo Viola & Violin choir** (per-desk vibrato `4.7–5.8 Hz` + `290/540/2250 Hz` body formant EQ), **French Horn choir** (`D3`/`A3`/`D4`/`F#4`, dynamic brass waveshaping + `1350 Hz` roll-off), **Timpani roll crescendo → `4.05 s` felt-mallet downbeat impact**, and **11-note D Lydian Concert Harp glissando** (`2.70–4.02 s`) crowned by **Celesta** harmonic bells (`4.10–6.80 s`).
  - Acoustic chain: asymmetric stereo early reflections (`17/29/43/61 ms`) → **4 damped prime comb filters + 2 cascaded allpass diffusers** per channel → speaker-safe **`55 Hz` HPF** → soft tape limiter calibrated at **`~0.52` peak**, exact cosine ramps (zero clicks), `RINGER_MODE_NORMAL` + `bootChimeEnabled` aware, smooth `250 ms` cosine fade-out on `SKIP ▸` or game launch, expanding harmonic aura rings synced to the live envelope, and **`Boot Orchestra Theme` + `PREVIEW` / `STOP ◼`** controls in `04 SYS`.
- **6-Phase Real Boot Hardware Probe & Per-SoC / Per-GPU Tuning (`arm64_compat.h/cpp`, `vulkan_renderer.h/cpp`, `jni_bridge.cpp`):**
  - Upgraded boot orchestration to live **`CPU → BENCH → GPU → TUNE → CACHE → READY`** phases supporting Android 9.0+ **Snapdragon** (Adreno `6xx`/`7xx`/`8xx`), **MediaTek Dimensity** (Mali/Immortalis), **Samsung Exynos** (Mali & Xclipse RDNA), **Tensor**, **Kirin**, and generic **ARM64 / x86-64**.
  - Runs a headless Vulkan capability probe (`probeHardwareCapabilities()`, safe before surface attach) plus **`64 MiB` NEON fill & `16 MiB` CRC32C** micro-benchmarks (`runCpuProbeBench()`), then applies `HardwareTuningProfile` via `computeHardwareTuningProfile()` and `VulkanRenderer::applyTuningProfile()`: **FP16 vs FP32** fragment precision, **BCn pre-decode hint**, **anisotropy cap**, **descriptor pool chunk size**, **VB/IB arena sizing**, **JIT hot threshold & burst cap**, and **sweet-spot resolution scale cap**.
- **Expanded 28-Shader Starter Bank & 8 Staple Pre-Warmed Textures (`vulkan_gpu_backend.cpp`, `texture_cache.h/cpp`):**
  - Expanded the starter GCN 1.1 → SPIR-V 1.3 pre-warm bank to **28 shaders (+BCn CS)** with representative VS×PS and compute pipeline warmup.
  - Added `TextureCache::preloadCommonTextures()` (wired through `LiverpoolVkBackend::preloadCommonTextures()`) pre-warming **8 staple textures**: `1×1` white, `1×1` black, `1×1` transparent, `1×1` flat tangent-space normal, `4×4` Bayer dither, `8×8` neutral checkerboard, `64×64` radial glow, and `256×1` linear→sRGB LUT.
- **Upgraded Startup Loading Deck & Hardware Readout (`StartupLoadingScreen.kt`, `SettingsScreen.kt`):**
  - Upgraded `StartupLoadingScreen.kt` to all 6 live phases with a live **Hardware Tuning Card** and comfortable **`~5.4 s` minimum hold** paired with the symphonic opening (always instantly skippable via **`SKIP ▸`**).
  - Added a compact **Hardware Tuning Profile** readout card in `04 SYS` (`SettingsScreen.kt`) surfacing detected SoC & GPU labels, `tuneSummary`, CPU & CRC MB/s, FP16/FP32 + BCn + Aniso + JIT cap badges, and `Textures Warmed` count alongside existing shader cache stats.
- **Thermal Sweet Spot — Sustained Peak CPU Without Throttling (`ThermalGovernor.kt`, `host_vm.*`, `emulator.*`, `x86_64_cpu.cpp`, `jni_bridge.cpp`):**
  - Predictive `ThermalGovernor.sampleDecision()` using `getThermalHeadroom(5)` (API 30+) → `currentThermalStatus` (API 29+) → battery temp fallback (API 28) with **thermal velocity (`dHeadroom/dt`)** and 4-stage hysteresis (`PRIME PEAK`, `SWEET SPOT`, `COOL GUARD`, `THERMAL SAVE`).
  - Added `CoreClass::BigOnly` (excludes hot Prime core on asymmetric flagship SoCs with symmetric/4+4 fallback) + `CoreClass::PrimeOnly`, live re-pinning in `Emulator::workerLoop()`, `setLowHeatPacing(true)` (`0.20 ms` OS-sleep tail vs `1.2 ms` busy-spin tail), `kMaxJitCompilesPerSlice = 4u` burst cap, `nativeSetCoreAffinityMode` / `nativeSetLowHeatPacing` JNI hooks, and live **`THERMAL SWEET SPOT`** card in `04 SYS`.
- **Vulkan Indexed Draw Ring, Thermal-Safe FIFO & Shader Upgrades (`vulkan_renderer.*`, `gcn_decoder.cpp`, `gcn_spirv_compiler.cpp`, `liverpool_gpu.cpp`):**
  - Added `VK_BUFFER_USAGE_INDEX_BUFFER_BIT` ring (`drawIbArena_`, `1 → 8 MiB`) + overflow-/bounds-checked `submitOffscreenDrawIndexed()`, strictly preferred tear-free thermal-safe `VK_PRESENT_MODE_FIFO_KHR` in `createSwapchain()`, and optimized `LiverpoolGpu` index loops / degenerate-triangle & rect early-outs.
  - Added `s_not_b32` (`OpNot=200`), `s_brev_b32` (`OpBitReverse=204`), `s_bcnt1_i32_b32` (`OpBitCount=205`), `s_ff1_i32_b32` (`FindILsb=73`), 32-bit `constBits` wrapping/shift folding, `v_min3`/`v_max3` partial/full folding, and VOP3 `v_add_i32`/`v_sub_i32`/`v_subrev_i32`.
- **CPU Lifter & +20 Orbis HLEs (`x86_lifter.cpp`, `ir_interpreter.cpp`, `aarch64_jit.cpp`, `libkernel.cpp`, `libSceGameModules.cpp`):**
  - Added `IMUL r, r, imm8/imm32`, `TEST r, imm32`, and `BSF`/`BSR` (`IrOp::Ctz`/`Clz`, exact `X86_64Cpu` zero-input `ZF=1` / 64-bit preserve semantics), plus 20 bounded non-duplicate HLEs (**`478`** total unique symbols, `0` duplicates).
- **Verification & Honest Scope:** Keeps `versionCode = 15`, `versionName = "7.5.0"` (in-place `v7.5.0` upgrade; clean-room scope unchanged: zero Sony DRM keys, zero encrypted retail PKG decryption). Verified results: **`203/203`** host C++20 tests (`0` warnings, `0` failures), **`58/58`** `spirv-val --target-env vulkan1.1` PASS (all 28 starter shaders incl. 17 `_relaxed` FP16 fragment variants + BCn CS + 12 extra modules), **`478`** unique `registerFunc` HLE symbols (`0` duplicates), **`StartupOrchestra.kt`** offline DSP check (`8.20 s`, peak `0.376/0.428` vs `0.52` ceiling, RMS `-20.60 dBFS`, DC `<5e-5`, `0` clipping, `0` NaN, exact `0.0` silence tail), and Android `:app:assembleRelease` **`BUILD SUCCESSFUL`** (`0` Kotlin warnings, **`4.32 MiB`** / `4,532,315` bytes, SHA-256 `948A03F390A5A87165185EC8D4265B9ADB2912DF330306593420EBC76F7A2408`). **No physical Android device is attached (`adb devices` empty)**, so on-device audio, thermal, and vendor-GPU validation remains pending hardware testing.

## [7.4.0] - 2027-01-01 — Gunther × JoJo Editorial UI, Dynamic Shader Preloading, Multi-Pool Vulkan & Physics SIMD JIT

### Added & Upgraded
- **JoJo × Gunther Hybrid Editorial UI & 5 Live Themes (`ui/theme/`, `ui/screens/`, `ui/audio/UiSfx.kt`, `GuntherApp.kt`):**
  - Evolved the calmed Persona UI (`5d08c7e`: `2.5–4.dp` slants, `1.dp` hairline cards, `220 ms` `animateColorAsState` palette cross-fades, directional `AnimatedContent` tabs, gliding bottom-nav indicator, spring detents, and zero-asset synthesized `UiSfx` via 44.1 kHz WAV / `SoundPool`) into an original **Gunther × JoJo × Editorial Manga** identity.
  - Expanded selectable live themes from 3 to **5** (persisted via `personaTheme` `0..4`, 1-tap Deck masthead cycle pill): `PHANTOM` (`PHM`, crimson/black/cyan/yellow), `VELVET` (`VLV`, cobalt/midnight/aqua/gold), `MIDNIGHT` (`MDN`, signal yellow/ink/crimson/teal), plus **`MORIOH`** (`MRH`, royal violet/sun gold/mint teal/aubergine/hot rose) and **`STARLIGHT`** (`STR`, stand emerald/star magenta/tarot gold/obsidian teal).
  - Added subtle Araki-inspired diamond-lattice / checker-ribbon accents, restrained toggleable drifting `ゴ` impulse particles, diagonal launch/switch action speed-lines, a Hero Spotlight / Last-Played card on `01 DECK`, and a live mini system-pulse + shader-preload status strip.
- **Interactive Sheared Monolith Crest (`ValkyrieEmblem.kt`, `ic_launcher_*.xml`, `docs/images/gunther_emblem.svg/.png`):**
  - Preserves the architectural **Sheared Monolith** Project Valkyrie sigil introduced at `c9e2706` while adding drag/tilt 3D perspective wobble, touch-triggered shear glitch flash, expanding aura ring, impulse glyph bursts, and haptic/`UiSfx` feedback.
  - Updated the `docs/images/gunther_emblem.svg` / `800×800` PNG plate stamp from `v7.3.0` to `v7.4.0` with a refined Araki-inspired diamond/checker accent line and crimson index diamond.
- **Real Dynamic Shader-Preloading Startup Screen (`StartupLoadingScreen.kt`, `gcn_spirv_compiler.*`, `vulkan_gpu_backend.*`, `jni_bridge.cpp`, `EmulatorBridge.kt`):**
  - Opens directly into a live dynamic preloader (`nativeStartPreload()` + `nativeGetPreloadStatusJson()` polling at ~80 ms) displaying real `CACHE → SPIRV → VULKAN → READY` phases, tabular counters (`shadersCached`, `shadersCompiled`, `pipelinesWarmed`, `elapsedMs`), skewed progress bar, `SKIP` option, and diagonal shear + fade transition into `01 DECK`.
  - Runs a thread-safe, double-start-guarded background starter GCN 1.1 shader bank compiler (`PersistentShaderCache` + `VkPipelineCache` warmup, cleanly joined on teardown, atomic dirty-gated `.gshc` / `.pcache` saves) plus non-blocking per-title `nativePrewarmGameShaders()` and in-app re-warm control.
- **Vulkan Multi-Pool Descriptors, Hardware-Probed Anisotropy & GCN 1.1 → SPIR-V 1.3 (`vulkan_renderer.*`, `gcn_decoder.cpp`, `gcn_spirv_compiler.cpp`, `spirv_emitter.*`):**
  - Builds on TBDR batching, double-buffered `HostArena` rings, `TextureCache`, atomic dirty-tracked caches, and zero-`swapchainExtent_` guard (`5d08c7e` / `ce80e24`) with a **multi-pool `VkDescriptorPool` allocator** (scaling past 64 textures cleanly up to 256 cached textures) and hardware-probed **`samplerAnisotropy`** (`4.0f` linear sampler when supported).
  - Expanded GCN 1.1 → SPIR-V 1.3 lowering with `v_ffbh_u32` (`FindUMsb`), `v_ffbl_b32` (`FindILsb`), `v_sad_u32`, integer scalar min/max/abs (`s_abs_i32`, `s_min/max_i32/u32`), and unordered/inverse float `VOPC` compares while keeping `RelaxedPrecision` strictly float-only (building on `SOP2`/`SOPC`/`s_cselect`/LDS/`MUBUF` lowering from `5d08c7e`).
- **Packed FP/SIMD Physics JIT, Deterministic Frame Pacing & HLEs (`x86_lifter.cpp`, `ir_interpreter.cpp`, `aarch64_jit.cpp`, `x86_64_cpu.cpp`, `emulator.*`, `hle/`):**
  - Added strict prefix-guarded packed FP/SIMD physics ops (`SUBPS`, `MULPS`, `DIVPS`, `MINPS`, `MAXPS`, `SQRTPS`, `ANDPS`, `ORPS`, `XORPS`, `PADDD`, `PSUBD`) across `x86_lifter`, `IrInterpreter`, and `AArch64JitBackend` (alongside `MOVZX`/`MOVSX`/`MOVSXD`/`TEST` memory forms and `ir_optimizer` `defSize` safety from `5d08c7e`).
  - Audited `X86_64Cpu` FP/physics ops (`DPPS`, `RSQRT*`, `RCP*`, `HADDPS`/`HSUBPS`, `ROUND*`, `CVT*`, `MXCSR` FTZ/DAZ) and ARM64 vs x86 `NaN`/`-0.0` `MINPS`/`MAXPS` semantics; clamped runaway `nextFrameDeadlineUs` drift in `Emulator::workerLoop()` to prevent suspend/resume fast-forward spikes and shortened `teleMutex_` holds.
  - Added bounded non-duplicate physics/threading/boot Orbis HLE symbols.
- **Release & Verification:** Bumped Android `versionCode` to `14` and `versionName` to `"7.4.0"`. Pre-`v7.4.0` baseline (`5d08c7e`) passed **`198/198`** host C++20 tests (`0 failure(s)`) with a **`4.13 MiB`** (`4,326,551 B`) release APK (SHA-256 `41B838D33B2B9A81B5C109E5D176F53C5D90758F452501683B6BAA882444467A`); `v7.4.0` merged build & test results are pending final verification.

## [7.3.0] - 2026-12-31 — Engine Hardening, Texture Cache, Offscreen Vulkan 3D & UI Polish

### Added & Hardened
- **Vulkan Offscreen 3D, Fence Safety & Device Recreation (`vulkan_renderer.h/cpp`, `jni_bridge.cpp`):**
  - Guarded all pre-submit `offscreenFencePending_` waits in `createDefaultTextureResources()`, `ensureGuestTexture()`, and `submitOffscreenDraw()` so `VK_TIMEOUT` / `VK_ERROR_DEVICE_LOST` skip the upload/draw safely without clearing `offscreenFencePending_` or resetting an in-flight command buffer; moved the guest-texture staging fence wait ahead of `vkMapMemory`, moved `submitOffscreenDraw()`'s wait ahead of `ensureGuestTexture()` to avoid double 500 ms stalls, and guarded `tmpBuf`/`tmpMem` teardown plus `vkMapMemory` success in `createDefaultTextureResources()`.
  - Updated `VulkanRenderer::resizeSurface()` to report when `attachSurfaceLocked()` recreated (or tore down) the `VkDevice`, so `nativeSurfaceChanged()` clears `LiverpoolVkBackend` pipeline caches and reloads `gunther_vk.pcache` even on surface swaps without `nativeDetachSurface()`.
- **Shader Recompiler, `.gshc` v2 Validation & `TextureCache` (`gcn_spirv_compiler.cpp`, `texture_cache.h/cpp`, `spirv_emitter.*`, `vulkan_gpu_backend.*`, `liverpool_gpu.cpp`):**
  - Validated `SpvStage` (`{Vertex (0), Fragment (4), GLCompute (5)}`) and binding `kind` (`0..3`) in `PersistentShaderCache::loadFromFile()` before mutating `entries_`, with dedicated regression test coverage.
  - Added dedicated `TextureCache` module (preserving oversized single entries in `fetch()` to avoid dangling returns), expanded GCN/SPIR-V 1.3 lowering, `MIMG`/`MUBUF` handling, and GPU backend telemetry.
- **Audio Resampler Phase Continuity (`audio_mixer.h/cpp`):**
  - Carried fractional phase across calls in `AudioMixer::pushResampledStereo()` (reset on rate change or `reset()`), avoided `NaN` neighbor poisoning at exact `frac == 0`, and held a single `ScopedOp` around the ring-buffer write via `pushFloatStereoUnchecked()`.
- **Android UI & JIT/IR Refinements (`ui/`, `core/src/cpu/jit/`, `libSceGameModules.cpp`):**
  - Upgraded `CartridgeArt`, `SparklineChart`, `EmulatorScreen`, `InspectorScreen`, `LibraryScreen`, `LogsScreen`, and `SettingsScreen` (including `7.3` header/banner alignment) alongside `x86_lifter`, `ir_optimizer`, `ir_interpreter`, and `aarch64_jit` hardening.
- **Artifacts:** Verified `v7.2.0` release APK size was **`3.87 MiB`**; `v7.3.0` APK size is pending CI build.

## [7.2.0] - 2026-12-29 — Project Valkyrie Live (Tier-1 Hot-Loop JIT, Native `VkPipeline`, `LDS`/`MUBUF` SPIR-V & IMDCT ATRAC9)

### Added & Upgraded
- **Live Tier-1 AArch64 Hot-Block JIT in `X86_64Cpu::runBatch()` (`x86_64_cpu.h/cpp`, `x86_lifter.cpp`, `aarch64_jit.cpp`):**
  - Lazily initializes `AArch64JitBackend` on `__aarch64__` hosts and promotes hot guest blocks (`blockHeat_[curRip] == jitHotThreshold_`) into W^X-safe ARMv8-A + NEON machine code directly inside the interpreter burst loop with exact `codeGen` invalidation, fuel-underflow guards, non-fastmem `touchesMemory` safety gating, and `JP`/`JNP` parity fallback.
  - Expanded `x86_lifter.cpp` (+ `IrInterpreter`) with `MOV r, imm32` (`0xC7 /0`), `MOVZX r, r8/r16` (`0x0F B6/B7`), and `BSWAP r32/r64` (`0x0F C8..CF`).
- **Native Vulkan 1.1 `VkPipeline` Compiler & Cache (`vulkan_renderer.h/cpp`, `jni_bridge.cpp`, `EmulatorBridge.kt`):**
  - Wired `LiverpoolVkBackend` live into `EngineHolder`, creating persistent `VkPipelineCache`, `offscreenRenderPass_`, `defaultPipelineLayout_`, and real `VkGraphicsPipeline` objects with matching vertex input (`pos`/`color`), blend mode, cull/front-face mode, primitive topology, and dynamic viewport/scissor.
  - Added `loadPipelineCache()` / `savePipelineCache()`, `nativeSetJitEnabled()`, `nativeSetResolutionScale()`, and live `vkPipelines`, `bcnNative`, `jitBlocks`, `jitHits`, and `jitNative` telemetry fields.
  - Fixed duplicate pipeline teardown inside `VulkanRenderer::resizeSurface()` so compiled pipelines survive swapchain recreation.
- **Full `DrawCallState` Forwarding & `DS` LDS + `MUBUF` SSBO SPIR-V (`liverpool_gpu.cpp`, `spirv_emitter.*`, `gcn_spirv_compiler.cpp`):**
  - `LiverpoolGpu` now populates full `DrawCallState` (`vsPgmAddr`, `psPgmAddr`, `colorTargetBase`, `blendMode`, `cullMode`, `depthControl`, `primitiveType`) and routes shader-backed `IT_DRAW_INDEX_AUTO` / `IT_DRAW_INDEX_2` draws to `IGpuBackend::executeDraw()`.
  - Added `SpirvEmitter::typeArray()` (`OpTypeArray = 28`), emitting real `Workgroup` LDS `float[256]` arrays for `DS` instructions and secondary `StorageBuffer` (`set=0, binding=1`) descriptors for `MUBUF`/`MTBUF` shaders (validated as 5 modules by `spirv-val --target-env vulkan1.1`).
- **ATRAC9 IMDCT Overlap-Add Kernel & `sceAjmBatchStartBuffer` (`atrac9_decoder.*`, `libSceGameModules.cpp`):**
  - Upgraded `Atrac9Decoder` with a clean-room cosine-windowed overlap-add IMDCT synthesis kernel (no FFmpeg bloat), soft-clamped NaN-safe output, and batch job descriptor walking inside `sceAjmBatchStartBuffer`.
- **+40 Commercial Game HLE Compatibility Symbols (`libkernel.cpp`, `libScePeripheralsAndLibc.cpp`, `libSceVideoAndGnm.cpp`):**
  - Added `libkernel` equeue timer/read/user + sema/eventflag cancel/open/close + process-name helpers, internal `libSceSysmodule` loaders, `libSceUserService`, `libSceSystemService` params, `libSceRtc` UTC/tick math, `libSceNpManager` offline ID/country/premium APIs, `libScePad` motion/deadband controls, and `libSceGnmDriver` shader/marker/CU/hw-init helpers.
- **CI Verification:** Added live `X86_64Cpu::runBatch()` hot-loop JIT test under `qemu-aarch64`, ATRAC9 synthesis test, `DS+MUBUF+s_barrier` 5-module `spirv-val` check, `DrawCallState` forwarding spy, `MOV/BSWAP/MOVZX` differential oracle, and HLE compatibility pack checks.

## [7.1.0] - 2026-12-29 — Live AArch64 JIT Execution, `LiverpoolVkBackend`, `spirv-val` & `qemu-aarch64` CI

### Added & Upgraded
- **Real `AArch64` JIT Allocator, Flags & Conditional Branching (`aarch64_jit.cpp`, `aarch64_emitter.cpp`):**
  - Replaced placeholder slot mapping with a last-use **linear-scan register allocator** across `X0..X7`, `X13..X15` (keeping `X9..X12` temps & `X26..X28` pinned).
  - Implemented real x86-64 `RFLAGS` (`CF`, `ZF`, `SF`, `OF`) materialization from ARM64 `NZCV` (handling ARM64's inverted `SUBS` carry bit correctly!), `NOT`/`NEG`, `BranchIf` (`B.cond` patching), lazy XMM ↔ NEON `V16..V31` save/restore, and `static_assert` 16-byte alignment check for `LDR/STR Q`.
  - Fixed ARMv8-A `SP` vs `XZR` encoding in `AArch64Emitter::emitPrologue()` (`ADD X29, SP, #0`).
- **Hardware Pipeline Backend (`vulkan_gpu_backend.h/cpp`):** Added `LiverpoolVkBackend` implementing `IGpuBackend` with content-hashed `VS`/`PS`/`CS` SPIR-V compilation, `PipelineKey` caching, persistent `.gshc` disk cache loading/saving, and native `VkShaderModule`/`VkPipeline` compile hook.
- **Deduplicated SPIR-V 1.3 Emission & Real `spirv-val` CI Verification (`gcn_spirv_compiler.cpp`, `build.yml`):** Eliminated duplicate `OpTypeImage` definitions and added `--dump-spirv` + **`spirv-val --target-env vulkan1.1`** validation for every emitted `VS`/`PS`/`CS`/`BCn` compute shader.
- **Real ARM64 Execution Oracle in CI (`build.yml`, `test_main.cpp`):** Added `arm64-jit-qemu` cross-compiling Gunther to `aarch64` ELF and executing `AArch64JitBackend`'s emitted ARMv8-A + NEON machine code live under **`qemu-aarch64`** (verifying bit-exact `RAX`, `RBX`, `ZF`, `B.cond`, `FADD.4S`, `RIP`, and fuel)!

## [7.0.0] - 2026-12-29 — Project Valkyrie Foundation (DynIR JIT, SPIR-V 1.3, OrbisArena, PRX Linker & 30 HLE Modules)

### Added & Upgraded
- **Host VM & Streaming I/O (`host_vm.h/cpp`, `file_stream.h/cpp`):** Cross-platform `PhysicalPool` (`memfd_create` / ashmem / pagefile aliasing), Android W^X-safe `JitArena` (dual-view `memfd` RW+RX with RW→RX flip fallback), fault handler hook (`SIGSEGV`/`SIGBUS`/VEH), dynamic host RAM budgeting, big.LITTLE core affinity hints, and 64-bit random-access `IFileStream` (`LocalFileStream::fromOwnedFd` for Android SAF).
- **Unified Memory Arena (`orbis_arena.h/cpp`, `memory_manager.h/cpp`):** Dual-mode `OrbisArena` scaling direct memory up to `5.375 GiB` (based on host RAM), zero-copy virtual aliasing on Android/Linux, `guestBase()` Fastmem pointer, and epoch-based `DirtyPageTracker`. Lifted ELF/SELF/fPKG limits (`256 MiB → 1 GiB`, image span `512 MiB → 2 GiB`, `DT_INIT_ARRAY` `64 → 4096`) and added `RewindBuffer` auto-bypass above `64 MiB`.
- **Multi-Module PRX Dynamic Linker (`dynamic_linker.h/cpp`, `emulator.cpp`, `hle_registry.h/cpp`):** Auto-discovers and links `/app0/sce_module/*.prx` / `*.sprx` inside `Emulator::loadGameDirectory()`, adds weak/strong symbol precedence, full `R_X86_64_{PC32,DTPMOD64,DTPOFF64,TPOFF64,IRELATIVE}` relocations, `PT_SCE_RELRO` protection, TLS `DTV` allocation, and module-scoped NID resolution (`byModuleAndKey_`).
- **AMD Jaguar ISA (`AVX1`) & `Gunther-DynIR` AArch64 JIT (`cpu/jit/`):** Added `ymmHi[16]`, x87 state, `xcr0`, Jaguar `CPUID` (`AVX1`, `XSAVE`, `OSXSAVE`, `MOVBE`, `POPCNT`, `BMI1`, `LZCNT`), `XGETBV`, `RDTSCP`, **2-byte (`0xC5`) & 3-byte (`0xC4`) VEX AVX1 decoding**, live **`x86_lifter`** (`MOV`/`ALU`/`TEST` no-writeback/`SSE`/`JMP`/`Jcc` → typed SSA `IrBlock`), **`ir_optimizer`** (constant folding, algebraic rules, reverse lazy dead-`RFLAGS` elimination, DCE), clean-room **AArch64/NEON machine-code emitter**, and W^X `AArch64JitBackend` with Fastmem lowering, exact SMC page invalidation, and `.gjit` profile persistence.
- **GPU Descriptors, Direct SPIR-V 1.3 Compiler, Detiler & BCn Decoder (`gpu/`):** Added `V#`/`T#`/`S#` descriptors, `IGpuBackend`, clean-room **GCN 1.1 → Binary SPIR-V 1.3 compiler** (VS/PS/CS + structured `OpSelectionMerge`/`OpBranchConditional` for `s_cbranch_*` + `v_subrev_f32` + persistent `.gshc` disk cache), Sea Islands `Thin1D`/`Thin2D` Morton/bank-swizzle detiler & tiler, and BC1–BC5 + BC7 Mode 6 → `RGBA8888` decoder.
- **ATRAC9 Audio & 30 Orbis HLE Modules (`atrac9_decoder.h/cpp`, `libSceGameModules.cpp`):** Added ATRAC9 32-bit header parser, 5.1/7.1 → stereo downmixer, and 14 new modules (`libSceAjm`, `libSceVideodec`, `libSceAvPlayer`, `libSceFiber`, `libSceImeDialog`, `libSceSaveDataDialog`, `libSceNpTrophy`, `libSceNet`, `libSceNetCtl`, `libSceHttp`, `libSceSsl`, `libSceRandom`, `libSceDiscMap`, `libSceAudio3d`).
- **Android Platform Helpers (`app/src/main/java/com/gunther/ps4emu/platform/`):** Added `ThermalGovernor.kt` (Android `getThermalHeadroom()` + ADPF `PerformanceHintManager`), `ControllerManager.kt` (6-axis gyro/accelerometer + dual-motor `Vibrator` rumble), and `VIBRATE` permission.
- **CI & Verification:** Added `spirv-tools` to `.github/workflows/build.yml` and added `testProjectValkyrie()` checks (**`0` failures** on Windows MinGW GCC 16.2 and Linux CI).
- **v7.0.0 Update — Compatibility & End-to-End Wiring Pack:**
  - Added `IrInterpreter` differential oracle (`core/include/gunther/cpu/jit/ir_interpreter.h`, `ir_interpreter.cpp`) proving bit-exact `X86_64Cpu` vs `Gunther-DynIR` equivalence (`RAX/RBX/RSP/ZF`), and expanded `x86_lifter.cpp` with `PUSH`/`POP r64`, `SHL`/`SHR`/`SAR r, imm8`, `NOT`/`NEG r`, `INC`/`DEC r`, `MOV`/`LEA [base+disp8]`.
  - Wired live `DynamicLinker` directly into `sceKernelLoadStartModule`, `sceKernelDlsym`, `sceKernelGetModuleList`, `sceKernelGetModuleInfo`, and `sceKernelGetModuleInfoFromAddr`.
  - Added 50+ high-frequency Orbis compatibility symbols across `libSceGnmDriver` (`MapComputeQueue`, `DingDong`, `AddEqEvent`, `ValidateCommandBuffers`, `RegisterOwner`, shader/draw helpers), `libSceVideoOut` (`RegisterBuffers2`, `AddVblankEvent`, `IsFlipPending`, `ConfigureOutputMode`, `GetVblankStatus`), and `libkernel`/`pthread` (`MapNamedDirectMemory`, `BatchMap`, `ReserveVirtualRange`, `QueryMemoryProtection`, `Pread`/`Pwrite`, `Gettimeofday`, `ClockGettime`, `PthreadAttr*`/`Mutexattr*`/`Condattr*`/`Self`/`Setaffinity`).
  - Wired `libSceAjm` instance table (`ajmInstances`), 7.1 `sceAudioOutOutput` (`param == 4`) stereo downmix, clean-room bundled BCn decompress SPIR-V 1.3 compute shader (`bcn_vk_shaders.h`), GCN `s_barrier` → `OpControlBarrier` (`224`) + `MUBUF` SSBO inference, and `LiverpoolGpu::setBackend()` routing `IT_DISPATCH_DIRECT`.
  - Wired Android 6-axis gyro/accelerometer (`PadState::setMotion` ← `ControllerManager.kt` ← `MainActivity.kt` ← `EmulatorBridge.nativeSetMotion`), `ThermalGovernor` lifecycle, Vulkan `textureCompressionBC` probe, and `nativeGetCapsJson()`.

## [6.1.0] - 2026-12-25 — `DT_INIT_ARRAY`, `.gstate` v3, Bilinear Sprites, `qsort`/`bsearch` & Enemy Fire

### Added & Improved
- **`DT_INIT_ARRAY` / `DT_INIT_ARRAYSZ` C++ Constructor Boot (`elf_loader.cpp`, `emulator.cpp`):** Parses and executes up to 64 bounded `.init_array` global constructors when loading games, unlocking standard Clang/LLVM/OpenOrbis C++ binaries.
- **`.gstate` v3 Multi-Threaded Save States (`emulator.cpp`):** Persists `GuestThread` scheduler state (`activeTid`, `nextTid`, stacks, TLS, wait descriptors), blocking mutexes, semaphores, and event flags with CRC32C verification (keeps full backward compatibility loading `v1` and `v2`).
- **Expanded Libc & Kernel VFS Calls (`libkernel.cpp`, `libScePeripheralsAndLibc.cpp`):** Added real guest-comparator `qsort` and `bsearch`, `fputs`/`fputc`, `sceKernelGetdents` (FreeBSD/Orbis `dirent` records), `sceKernelFstat`, and `sceKernelGetModuleInfo`.
- **GPU Bilinear Sprites & Extra Primitives (`liverpool_gpu.cpp`):** Added smooth bilinear filtering (`flags & 8`) on `IT_DRAW_TEX_QUAD` plus `DI_PT_POINTLIST`, `DI_PT_TRIFAN`, and `DI_PT_QUADLIST` primitive topologies.
- **`ZERO-VECTOR` (`BREW00005`) & UI Polish:** Added enemy return plasma fire with player collision, damage SFX, red flash & rumble, plus crisp `PLAYABLE` micro-badges on `/app0` game cartridges in `01 DECK`.
- **Verified (`109/109` tests, `0 failure(s)`):** `orbis_selftest.elf` hit **`50.80 MIPS` (`127.0 FPS`)**, `orbis_plasma.elf` **`36.03 MIPS` (`90.1 FPS`)**, `orbis_starfield.elf` **`6,151.7 FPS`**, and `orbis_cube.elf` **`4,359.7 FPS`** (Clang 23.1.8 `-O3`).

## [6.0.0] - 2026-12-25 — Playable Gaming Engine, Multi-Threading, `/app0` Folders & `ZERO-VECTOR`

### Added — Real Gaming Support (Unencrypted / Extracted Games & Homebrew)
- **Cooperative Deterministic Guest Multi-Threading (`GuestThread` / `Emulator::stepScheduler`):**
  - Real `scePthreadCreate`, `scePthreadJoin`, `scePthreadDetach`, `scePthreadExit`, `scePthreadOnce`, `scePthreadRename`, `scePthreadMutexLock`/`Trylock`/`Unlock`, `scePthreadCondWait`/`Timedwait`/`Signal`/`Broadcast`, `sceKernelCreateSema`/`WaitSema`/`PollSema`/`SignalSema`/`DeleteSema`, and `sceKernelCreateEventFlag`/`WaitEventFlag`/`PollEventFlag`/`SetEventFlag`/`ClearEventFlag`/`DeleteEventFlag`.
  - Runs deterministically on the emulator worker with per-thread stacks (`512 KiB`), per-thread TLS (`64 KiB`, `fs:[0]`), zero overhead on single-threaded titles, and automatic `__gunther_thread_exit` return trampolines.
- **Extracted Game Folder Loader (`/app0`) & Fake-PKG Extractor:**
  - `Emulator::loadGameDirectory(dirPath)` parses `sce_sys/param.sfo`, mounts `<dirPath>` read-only at `/app0`, boots `eboot.bin`/`eboot.elf`/`eboot.self` directly from disk, invokes `DT_INIT` constructors safely (bounded), and preserves `/app0` across resets.
  - `extractFakePkgToDir()` unpacks unencrypted fake/homebrew `\x7FCNT` PKG containers with path-traversal sanitization (cleanly refusing encrypted retail PKGs — Gunther never embeds Sony DRM keys).
  - Android UI adds **`+ /APP0 DIR`** (`OpenDocumentTree`), direct disk loading via `nativeLoadElfFile` (avoids Java heap OOM on large binaries), automatic fake-PKG extraction + boot, and persistent folder entries in `LibraryStore`.
- **16 Orbis HLE Modules & Full Guest `FILE*` stdio:**
  - Added 4 new modules: **`libSceCommonDialog`**, **`libSceMsgDialog`**, **`libScePlayGo`**, and **`libSceNpManager`**.
  - Added VFS-backed guest `FILE*` stdio (`fopen`, `fclose`, `fread`, `fwrite`, `fseek`, `ftell`, `feof`, `ferror`, `clearerr`, `fgetc`, `ungetc`, `fgets`, `fflush`, `fprintf`), `VfsDirEntry` / `listDirectory` / `mkdir` / `unlink` / `rename` (with 64-bit `fseeko`/`ftello` / `_fseeki64`/`_ftelli64`), plus `strdup`, `strrchr`, `strcasecmp`, `strncasecmp`, `strtod`, `strtof`, `ctype`, `time`, `clock`, `posix_memalign`, `aligned_alloc`, `abort`, `__stack_chk_fail`, and `__cxa_guard_*`.
- **Liverpool GPU Blending, Depth Control & Textured Sprite Pipeline:**
  - Implemented `CB_BLEND0_CONTROL` (`0` = opaque fast path, `1` = straight alpha blend, `2` = additive glow blend), explicit `DB_DEPTH_CONTROL` override (`bit15`: test/write bits), `IT_DRAW_INDEX_OFFSET_2`, **`IT_DRAW_SOLID_RECT`** (resolution-independent `640×360` virtual rect fills), and **`IT_DRAW_TEX_QUAD`** (RGBA8888 tinted textured sprites/fonts/particles).
- **Direct-Slot-Chained CPU Dispatch (`DecodedInst::nextHint`):**
  - Chains hot sequential/branch edges directly to the next `DecodedInst*` slot (eliminating per-instruction cache hashing on tight loops) with zero redundant L1 dirty-cache writes (`prevSlot->nextHint != slotPtr`), lifting `orbis_cube.elf` from `1361 → 2385 FPS` (`+75%`) and `orbis_starfield.elf` from `3755 → 4545 FPS` (`+21%`) vs unguarded chaining.
- **Playable Bundled `/app0` Arcade Game (`BREW00005` — `ZERO-VECTOR`):**
  - Full playable 60 FPS vertical vector shooter packaged as a real `/app0` game folder (`eboot.bin` + `sce_sys/param.sfo` + `assets/level.dat`), featuring textured 8×8 ship/enemy sprites, additive thruster & explosion particles, plasma bolts, DualShock 4 stick/D-Pad/trigger/lightbar/vibration, synthesized laser/boom SFX, wave progression, lives, score HUD, and instant restart.
- **Verified:** **`105/105`** passing host C++20 tests (`0 failure(s)`).

## [5.1.0] - 2026-12-24 — Preservation, Smart Orientation, HD & ARM64 Compat Layer

### Added & Optimized
- **ARM64 / Snapdragon / Dimensity Compatibility Layer (`core/include/gunther/cpu/arm64_compat.h`, `arm64_compat.cpp`):**
  - Runtime Android `__aarch64__` ISA feature probe via `getauxval(AT_HWCAP)` (detects `NEON`, `CRC32`, `LSE`, `AES`, `FP16`, `DOTPROD`, `SVE`, core count, and tier label `FLAGSHIP` / `HIGH` / `STD`).
  - Native 128-bit **ARM64 NEON** fast kernels: `simd::fillU32` (4× unrolled `vst1q_u32`, 16 pixels/loop) and `simd::copyRowForceAlpha` (`vqtbl1q_u8` BGRA↔RGBA swizzle + `vorrq_u32` opaque alpha), with clean portable 64-bit fallbacks on x86-64.
  - Runtime-guarded ARMv8 hardware CRC32C (`__builtin_arm_crc32cd` inside `__attribute__((target("crc")))`, zero `SIGILL` risk on older ARM64 cores).
- **Peephole Super-Instruction Fusion & Expanded IR Cache (`X86_64Cpu`):**
  - Fuses `ALU/TEST/INC/DEC + Jcc` pairs into single cached dispatches (`FusedAluRImmJcc`, `FusedAluRRJcc`, `FusedTestRRJcc`, `FusedIncDecRJcc`), cutting **1.26M dispatches** out of `orbis_selftest.elf`'s 5M-instruction workload while keeping exact instruction budgets, `RFLAGS`, and breakpoint semantics.
  - Added `CDQ`/`CQO`, `XCHG rAX,r`, `XORPS`/`XORPD`/`PXOR`, `MOVAPS`/`MOVUPS`/`MOVDQA`/`MOVDQU`, `CVTSI2SS/SD`, `CVTTSS/SD2SI`, and `UCOMISS/SD` to `DecodedInst`.
- **Analytic Convex Scanline Rasterizer (`LiverpoolGpu`) & Hybrid Precision Frame Pacing (`Emulator::workerLoop`):**
  - Analytically clips each triangle scanline `[xL, xR]` via half-space edge equations, eliminating all 3 edge-test branches and dead bounding-box pixel waste (major boost for `720p`/`1080p` HD!).
  - Replaced coarse `cv_.wait_for(sleepUs)` with hybrid OS sleep + `1.5 ms` `yield()` tail for sub-millisecond frame pacing smoothness.
- **Smart Vertical-to-Horizontal Orientation (`EmulatorScreen.kt`, `SettingsScreen.kt`):**
  - `AUTO_LANDSCAPE` (default): UI menus stay natural portrait; launching any title automatically switches to `SCREEN_ORIENTATION_SENSOR_LANDSCAPE` (and restores orientation on return to Deck). Also supports `LOCK_PORTRAIT`, `SYSTEM_FREE`, and an in-game `ROT: L/P` toggle in the Quick Control Drawer.
- **High-Resolution HD Options & Preservation Checksums:**
  - Added `540p (960×540)`, `720p (1280×720)`, and `1080p (1920×1080)` in `04 SYS` and per-title overrides, plus `PM4 720p HD` in the on-device micro-benchmark.
  - Added `nativeComputeChecksums()` printing preservation-grade **Size, CRC32C, FNV-1a 64, and RFC 3174 SHA-1** for every inspected ELF/SELF/SFO/PKG in `02 LAB → BIN`.
  - Added dashed **60Hz/30Hz target reference line** inside `SparklineChart.kt`, live **FUSED ops** counter in the HUD, and **Host Compat Layer** card in `02 LAB → DOC` and `04 SYS`.

### 3-Way Back-to-Back Host Benchmarks (`v4.0.0` → `v5.0.0` → `v5.1.0`, identical run)
- `orbis_starfield.elf`: `4,674 FPS` → `4,975 FPS` → **`5,619.1 FPS` (`+20.2%` vs v4, `+12.9%` vs v5)**
- `orbis_cube.elf`: `2,571 FPS` → `4,078 FPS` → **`4,034.2 FPS` (`1.57×` / `+56.9%` vs v4)**
- `orbis_plasma.elf`: `14.55 MIPS` → `27.01 MIPS` → **`28.78 MIPS` / `69.1 FPS` (`1.98×` vs v4, `2.77×` vs OFF)**
- `orbis_selftest.elf`: `21.98 MIPS` → `40.12 MIPS` → **`43.88 MIPS` / `79.0 FPS` (`2.00×` vs v4, `3.37×` vs OFF)**

## [5.0.0] - 2026-12-24

### Performance — Up to 3.34× Faster Core & Zero-Wait Presenter
- **8,192-Entry Pre-Decoded x86-64 Super-Cache (`X86_64Cpu::DecodedInst`):** Eliminates prefix scanning, ModRM/SIB decoding, immediate extraction, and target address computation on hot loops (`100.0%` hit rate on all 4 bundled demos). Covers GPR, ALU, branches, stack, shifts, `MOVZX`/`MOVSX`/`MOVSXD`, `IMUL`, `SETcc`/`CMOVcc`, `INC`/`DEC`, and scalar SSE2 FP (`MOVSS`/`MOVSD`/`ADDSS`/`SUBSS`/`MULSS`/`DIVSS`).
- **Exact Self-Modifying Code (SMC) Invalidation:** Per-page `isCode` tracking in `MemoryManager` bumps `codeGen_` strictly when writes hit pages containing decoded code (zero overhead on stack/data/framebuffer writes), verified by a dedicated SMC unit test.
- **Tight 64-Instruction Burst Loop & Lookup Parity Table:** Splits the fast unwatchable cached path from watchdog tracing (`runBatch`), replaces bit-twiddling parity computation with a 256-entry lookup table (`kEvenParity[256]`), and passes a slice-cached TLB generation (`tlbLookupFast`) to eliminate per-instruction `ldar` acquire barriers on ARM64 Android phones.
- **Liverpool PM4 GPU Rasterizer & `VideoOut` Boost:** Adds flat-shaded triangle fast path (skips 3× per-pixel color interpolation & float→uint casts), incremental `z`/`r`/`g`/`b` stepping, hoisted frustum `zAlwaysInRange` & `depthTest` checks, convex scanline early-exit `break`, 64-bit pair clears (`fastFillU32`/`fastClearDepth1`), and zero-lock TLB direct row reads in `presentVideoOutBuffer()`.
- **Zero-Wait Condition-Variable Frame Presenter (`jni_bridge.cpp`):** Replaces `sleep_for(4ms)` polling with `frameCv_.notify_one()` woken straight from `Emulator::setFrameReadyCallback()`.
- **Leaner Native Compiler Flags:** Verified zero exceptions/RTTI in `core/` and enabled `-DNDEBUG -fomit-frame-pointer -fno-rtti -fno-exceptions`.
- **Back-to-Back Verified Host Benchmarks (`v5.0.0` vs `v4.0.0`, identical machine/clock, Clang 23.1.8 `-O3`):**
  - `orbis_selftest.elf`: `418.06 ms` (`11.96 MIPS`) → **`125.25 ms` (`39.92 MIPS` / `71.9 FPS`, `3.34×` faster; `4.58×` vs Cache OFF)**
  - `orbis_plasma.elf`: `517.19 ms` (`9.67 MIPS`) → **`181.69 ms` (`27.52 MIPS` / `66.0 FPS`, `2.85×` faster; `3.04×` vs Cache OFF)**
  - `orbis_starfield.elf`: `2050.99 ms` (`2,560 FPS`) → **`1504.72 ms` (`3,489 FPS`, `+36.3%` FPS)**
  - `orbis_cube.elf`: `1020.92 ms` (`1,739 FPS`) → **`866.62 ms` (`2,048 FPS`, `+17.8%` FPS)**

### Added — Goated Functional & UI Upgrades
- **Multi-Slot Save State Manager (`S0`–`S3` + `AUTO`):** Select, inspect occupied size (`KiB`), Save, Load, and Delete slots directly inside the Quick Control Drawer.
- **Per-Title Override Config (`TitleConfigStore`):** Tap the `CFG` sliders icon on any cartridge sleeve in `01 DECK` to override resolution, FPS, speed, filter, and audio per game (or wipe its auto-save).
- **Live Guest Memory Hex & ASCII Viewer (`02 LAB → MEM → HEX`):** Browse aligned 128-byte dumps at any 64-bit guest address with one-tap `CODE`/`RIP`/`RSP`/`HEAP` quick-jump chips and tap-to-peek from any mapped region.
- **On-Device Micro-Benchmark (`nativeRunQuickBenchmark()`):** One-tap Cache OFF vs Cache ON MIPS, speedup multiplier, and PM4 FPS benchmark right inside `02 LAB → DOC` and `04 SYS`.
- **Hold-to-Fast-Forward (`FF▸`), CRT Micro-Scanlines & Boot Flash:** Hold `FF▸` in the gameplay top bar for instant `MAX` turbo; optional subtle CRT scanline overlay; crisp `320ms` CRT-lock boot splash with `GuntherMood.RUNNING`.
- **Upgraded Telemetry HUD & Fault Share Sheet:** Live Frame Budget Bar vs `16.6 ms` target, `p95` / `1% Low FPS`, Pre-Decode Cache hit %, live Audio Peak VU meter, toggleable Compact Corner Pill, and native Android `ACTION_SEND` crash report sharing.
- **One-Tap Performance Presets & Deck Polish:** `BATTERY 30Hz | BALANCED 60Hz | MAX TURBO` presets and `Pre-Decode Super-Cache (8K)` toggle in `04 SYS`; pulsing hardware status LED and `SORT: IDX / RECENT / PLAYS / A-Z` toggle in `01 DECK`.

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
