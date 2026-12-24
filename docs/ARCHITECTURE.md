# Gunther Architecture

## High-Level Layers

Gunther separates emulation logic from platform UI so the core engine compiles identically on desktop hosts (unit/integration testing) and Android NDK (`arm64-v8a` / `x86_64`).

1. **`core/` (Pure C++20, zero Android deps):** CPU interpreter, MemoryManager + Software TLB, VFS, Binary Loaders, NID Linker, HLE Runtime (12 modules), Liverpool PM4 GPU, cached GCN 1.1 Analyzer/Lifter, AudioMixer, PadState, Castagnoli CRC32C helper (`common/crc32c.h`), Copy-on-Write Time-Travel Rewind Ring Buffer (`emulator/rewind_buffer.h`), Orbis Flight Recorder types (`diagnostics/flight_recorder.h`), Execution Watchdog, and `.gstate` v2/v1 Save/Load State.
2. **`app/src/main/cpp/` (Android NDK / JNI):** Hardened Vulkan 1.1+ swapchain presenter (`vulkan_renderer.cpp`), AAudio 48 kHz low-latency output (`aaudio_sink.cpp`), and JSON/native JNI bridge (`jni_bridge.cpp`).
3. **`app/src/main/java/com/gunther/ps4emu/` (Kotlin + Jetpack Compose):** Pure OLED black-and-white (`#000000`/`#FFFFFF`) UI with `LibraryScreen`, `EmulatorScreen` (immersive fullscreen, DualShock 4 overlay, `BackHandler` auto-save + PNG thumbnail export, live `SparklineChart` profiler HUD, speed cycle, rewind & save/load toolbar), `InspectorScreen` (`BIN` | `NID` | `GCN` | `MEM` | `DOCTOR` tabs), and `SettingsScreen` persisted via `SettingsStore` (`SharedPreferences` `"gunther_prefs_v3"`).

---

## Virtual Address Space Layout

| Range | Purpose |
| :--- | :--- |
| `0x0000_0000_0040_0000` | Default guest executable (`ET_DYN` load bias) |
| `0x0000_0000_2000_0000` | Dynamic module space |
| `0x0000_0007_EF80_0000 .. 0x0000_0007_F000_0000` | Main thread stack (8 MiB, 16-byte aligned ABI) |
| `0x0000_0007_FF00_0000 .. 0x0000_0007_FF04_0000` | TLS segment (`FS_BASE`, self-pointer at `fs:[0]`) |
| `0x0000_0008_0000_0000` | Direct memory virtual window (512 MiB cap) |
| `0x0000_0010_0000_0000` | Flexible memory virtual window |
| `0x0000_0020_0000_0000 .. 0x0000_0020_1000_0000` | HLE libc heap (`malloc`/`calloc`/`realloc`/`free`, 256 MiB) |
| `0x0000_00F0_0000_0000 .. 0x0000_00F0_0010_0000` | HLE trampoline thunk space (8 bytes per registered symbol) |
| `0x0000_00F0_00FF_FFF0` | Exit sentinel return address |

Memory is backed sparsely by 4 KiB pages stored in `std::unordered_map<u64, Page>` alongside region descriptors (`regions_`), direct allocations (`directAllocs_`), and heap free-list blocks (`heapBlocks_`).

### Memory Fast Paths & Thread Safety
- **64-Entry Direct-Mapped Software TLB (`tlbLookup`):** Keyed by `pageIdx & 63` and validated against an atomic generation counter (`std::atomic<u64> tlbGen_`, acquire on lookup / release on `invalidateTlbLocked()`), eliminating per-instruction mutex locks and hash lookups on the CPU hot path (used directly for instruction fetch when `pageOff + 15 <= 4096`).
- **Single-Thread Fast Helpers vs Locked Helpers:** `fastReadBytes` / `fastWriteBytes` serve single-page CPU accesses through the TLB and fall back to mutex-locked `readBytes` / `writeBytes` across page boundaries. `readUpTo` fetches up to 15 bytes under a single mutex acquisition for page-crossing instruction fetches. Non-CPU callers (GPU, HLE, loader, diagnostics) use locked `readBytes` / `writeBytes` / `fillBytes` / `queryRegion` with overflow checks.

---

## CPU Execution, Concurrency Barrier & Watchdog

`X86_64Cpu` interprets x86-64 GPRs (including non-REX high-8-bit `AH`/`CH`/`DH`/`BH` encoding), SSE/SSE2/SSE4.1, BMI1 (`TZCNT`/`LZCNT`/`POPCNT`), `SHLD`/`SHRD`, `BT*`, guarded `DIV`/`IDIV` `#DE` faults (preventing host `SIGFPE` on `INT_MIN / -1` or divide-by-zero), native `IMUL` overflow tracking (`__builtin_mul_overflow` for 64-bit, exact `i64`/`i32` widening for 32/16-bit), NaN/Inf-safe `CVTT*` conversions, and bulk cross-page `REP STOS`/`MOVS`. An O(1) `kLegacyPrefix[256]` table drives prefix decoding. To keep the hot `step()` loop compact inside L1 I-cache, `fault(const char*)` is marked cold/noinline (avoiding inline `std::string` temporaries and EH tables at 200+ call sites), while `readReg`/`writeReg`/`evalCondition` and the `mod == 3` operand fast paths of `readRm`/`writeRm` are always-inlined over shared `readMemSlow`/`writeMemSlow` fallbacks.

### Synchronized Worker Barrier
Control and snapshot operations (`configure`, `pause`, `reset`, `stepOnce`, `runSync`, `captureRewindPoint`, `rewindSteps`, `saveStateToMemory`, `loadStateFromMemory`) coordinate with the background worker thread via:
- `opMutex_` (`std::recursive_mutex`) serializing external operations.
- `stateMutex_` + `cv_` controlling `paused_`, `quitWorker_`, and `state_`.
- `syncMutex_` + `idleCv_` + `workerInSlice_` (`std::atomic<bool>`) waiting up to 2,000 ms for the active instruction slice to release before touching CPU, memory, GPU, or HLE state.
- `stateGeneration_` (`std::atomic<u64>`) telling the worker to reset frame pacing and watchdog baselines after state restoration or rewind.
- `workerInSlice_` is cleared **before** sleeping on the frame-pacing budget (`0.5x`, `1.0x`, `2.0x`, or unthrottled `0.0f` = `MAX`/turbo), so pause/save/rewind calls return without waiting for frame sleep.

### Execution Watchdog
When `watchdogEnabled_` is active (default on), both `workerLoop()` and `runSync()` track backward RIP jumps (`curRip <= prevRip && prevRip - curRip <= 16`). If `spinSteps` accumulates to `watchdogMaxSpinSteps` (default `5,000,000`) with unchanged GPRs and `RFLAGS`, zero intervening HLE calls, and zero VBlank flips (resetting if more than 8 instructions elapse between back-edges), the watchdog sets `faulted = true`, increments `watchdogTriggers_`, records the RIP in `faultReason`, and transitions to `Faulted` — allowing clean recovery via Rewind or Load State instead of hanging the app.

---

## Orbis Dynamic Linking & NIDs

Gunther computes standard Orbis NIDs inside `core/src/loader/nid.cpp`:
1. Append the 16-byte Orbis dynlib suffix to the ASCII symbol name.
2. Compute RFC 3174 SHA-1 digest.
3. Reverse the first 8 digest bytes and encode with Base64 (alphabet `A-Za-z0-9+-`, replacing `/` with `-`, stripping `=`) to produce the 11-character NID.

Both standard SysV `PT_DYNAMIC` tables and Orbis `PT_SCE_DYNLIBDATA` tables are supported (`elf_loader.cpp` validates program header entry sizes `phEntSize >= 56` and guards offset/size overflows; `#lib#mod` suffixes are stripped before lookup). Imported slots (`R_X86_64_JUMP_SLOT`, `R_X86_64_GLOB_DAT`, `R_X86_64_64`) are patched to HLE trampoline addresses in `0xF000_xxxx`. Unresolved imports receive tracked logging stubs (`stubIndices_`) returning `SCE_OK`, with per-stub hit counts surfaced by `unresolvedStubSummary()` in the Flight Recorder.

---

## Liverpool PM4 GPU & GCN 1.1 → GLSL 450 Lifter

`LiverpoolGpu` decodes AMD GCN 1.1 PM4 Type-3 packets from guest RAM using persistent scratch buffers (`pm4Scratch_`, `ibScratch_[9]`, `indexScratch_`, `vbScratch_`, `vertexScratch_`, `rowScratch_`):
- **Register banks:** Config (`0x0000`), Context (`0xA000`), SH (`0x2C00`), UConfig (`0xC000`)
- **Command chaining:** `IT_INDIRECT_BUFFER` (bounded recursion depth ≤ 8)
- **Fast clear:** Writing `CB_COLOR0_CLEAR_WORD0` clears color and depth buffers
- **Drawing:** `IT_DRAW_INDEX_AUTO` and batch-cached `IT_DRAW_INDEX_2` (reads dense index and vertex buffers under single locks, falling back to sparse per-vertex reads otherwise; supports 16/32-bit indices, `DI_PT_TRILIST`, `TRISTRIP`, `LINELIST`, `LINESTRIP`) reading `GpuVertex` streams pointed to by `SPI_SHADER_USER_DATA_VS0/1`
- **Hardened rasterization:** `NaN`/`Inf` vertex and area rejection, clamped bounding coordinates, `PA_SC_SCREEN_SCISSOR_TL/BR` clipping (empty scissor `BR <= TL` discards cleanly), and `PA_SU_SC_MODE_CNTL` front/back culling (`CULL_FRONT`, `CULL_BACK`, `FACE` bit)
- **Sync, DMA & Telemetry:** `IT_DMA_DATA`, `IT_EVENT_WRITE_EOP`, `IT_RELEASE_MEM`, `pm4OpcodeCounts_[256]` histogram, and `GpuStateSnapshot` capture/restore (including registers, `displayBuffers[16]`, backbuffer, and depth buffer)

`gcn_decoder.cpp` disassembles 13 Sea Islands / Liverpool instruction encodings (`SOP2`, `SOP1`, `SOPK`, `SOPC`, `SOPP`, `SMRD`, `VOP2`, `VOP1`, `VOPC`, `VOP3`, `EXP`, `MUBUF`, `DS`) plus a `RAW` fallback. `translateGcnToGlsl()` lifts decoded scalar/vector/VOP3/export flows into `#version 450` GLSL fragment shader IR. Both analysis and GLSL output share an FNV-1a-keyed cache (`g_shaderCache`, verified with byte-exact comparison to prevent hash-collision reuse).

---

## Time-Travel Rewind Ring Buffer (`RewindBuffer`)

Implemented in `core/include/gunther/emulator/rewind_buffer.h`, `RewindBuffer` stores periodic full-state snapshots inside a bounded `std::deque<RewindFrame>`:
- **Copy-on-Write Page Deduplication:** Each 4 KiB page is stored as `std::shared_ptr<const std::array<u8, 4096>>`. All-zero pages store `nullptr`. Unchanged pages are checked with full `std::memcmp` against the previous frame and share the existing immutable `shared_ptr` block.
- **Snapshot Contents:** `CpuState`, `PadLightBar`, `MemoryManager::MetaSnapshot` (`regions`, `directAllocs`, `heapBlocks`, cursors), deduplicated pages, `GpuStateSnapshot`, and `HleStateSnapshot`.
- **Bounds & Eviction:** Defaults to `kDefaultMaxFrames = 20` and `kDefaultMaxBytes = 12 MiB`, evicting oldest frames from the front whenever frame count or tracked unique byte usage exceeds the cap. Capture interval is clamped to `250..10,000 ms` (UI presets: `0.6s`, `1.2s`, `2.5s`).
- **Instant Rollback:** `Emulator::rewindSteps(steps)` pauses the worker via the barrier, materializes the selected frame's pages, restores CPU/GPU/HLE/lightbar state, clears `faulted`/`halted`/`faultReason`, transitions `Faulted`/`Exited` → `Paused`, bumps `stateGeneration_`, and fires the frame-ready callback.

---

## Orbis Flight Recorder, Sparkline Profiler & Stability Doctor

Defined in `core/include/gunther/diagnostics/flight_recorder.h` and populated by `Emulator`:
- **CPU Instruction Mix (`CpuMixStats`):** Lightweight non-atomic counters for `aluOps`, `simdOps`, `branchOps`, `memOps`, `stringOps`, `hleCalls`, `syscalls`, `guardedFaults`, and `watchdogTriggers`.
- **Rolling 60-Sample Profiler (`FrameProfilerSnapshot`):** Records per-frame delta latency (`frameMsHistory[60]`) and throughput (`mipsHistory[60]`) in `workerLoop()`, computing `avgFrameMs`, `p95FrameMs`, `maxFrameMs`, standard-deviation `jitterMs`, and a 0–100 `stabilityScore` (penalizing jitter > 2 ms, active faults, watchdog hits, and audio underruns). Rendered live as monochrome Canvas sparklines by `SparklineChart.kt`.
- **Stability Doctor (`DiagnosticsReport`):** Combines telemetry, profiler stats, top 10 PM4 opcodes, `unresolvedStubSummary()` hit counts, audio underruns, warnings, and fault details into a human-readable copyable report (`toText()`) with letter grades: `A+` (`>= 96`), `A` (`>= 88`), `B` (`>= 75`), `C` (`>= 55`), `F` (`< 55`).

---

## Binary Save-State Format (`.gstate` v2, v1 Compatible)

`.gstate` v2 adds Castagnoli CRC32C integrity checking (`core/include/gunther/common/crc32c.h`, polynomial `0x82F63B78`), zero-page compression, full allocator/GPU/HLE persistence, and strict size/count bounds validation:

| Section | Layout / Size |
| :--- | :--- |
| Header | 16 bytes: magic `"GNST"` (`0x54534E47`), version (`2`), `payloadSize` (`u32`), Castagnoli `crc32c` over payload (`u32`) |
| CPU state | 436 bytes: `gpr[16]`, `rip`, `rflags`, `fsBase`, `gsBase`, `xmm[16]`, `mxcsr`, `instructionsExecuted`, `cycles` |
| Memory cursors | 24 bytes: `heapCursor`, `directVirtCursor`, `flexVirtCursor` |
| Memory metadata | `regions` table (max 4,096; name ≤ 256 B), `directAllocs` table (max 4,096), `heapBlocks` free-list table (max 65,536) |
| Compressed 4 KiB pages | `pageCount` (`u32`, max 65,536), then `(u64 pageIdx, u8 isZero, [u8[4096] if isZero == 0])` |
| DualShock 4 LightBar | 3 bytes: `r`, `g`, `b` |
| GPU snapshot | `fbWidth`, `fbHeight`, `numInstances`, `indexType`, `lastClearColor` (20 B), `configRegs[0x400]`, `contextRegs[0x400]`, `shRegs[0x200]`, `uconfigRegs[0x400]`, `displayBuffers[16]` (384 B), `fbCount` + `backBuffer` RGBA pixels (max `1920×1080`; `depthBuffer` resets to `1.0f` on file restore, whereas `RewindBuffer` preserves both) |
| HLE runtime snapshot | Explicit field-by-field serialization: `videoOut`, `nextAudioHandle`, `audioPorts` (max 64), state flags byte (`padInit`, `padOpen`, `saveDataInit`, `appContentInit`), `rngState`, `nextPthreadKey`, `nextEqueueHandle`, `equeues` (max 256; name ≤ 256 B), `flipEventEqueues` (max 256), `loadedSysmodules` (max 512), `pthreadKeys` (max 4,096), `mutexStates` (max 4,096), `equeuePendingEvents` (max 1,024) |

- **v1 Backward Compatibility:** Legacy `.gstate` v1 files (8-byte header `magic` + `version=1`, 436-byte CPU state, 24-byte cursors, uncompressed `(u64 pageIdx, u8[4096])` pages, optional 3-byte lightbar) continue to load cleanly.
- **Atomic File Writes:** `saveStateToFile()` writes to `<path>.tmp`, flushes and checks stream status, then atomically commits via `std::filesystem::rename()` (deleting `.tmp` on failure).
- **Auto-Save & Thumbnails:** On Android exit or system Back gesture (`BackHandler`), `EmulatorScreen` optionally saves `<slug>.auto.gstate` and captures a PNG preview (`<slug>.thumb.png`) via `nativeCaptureScreenshotArgb()` + `Bitmap.compress(PNG)`.

---

## Hardened Android Rendering, Audio & Persistence

- **Vulkan 1.1+ Presenter (`vulkan_renderer.cpp`):**
  - Reuses the existing `VkDevice` on same-window resize (`surfaceDirty_ = true`) instead of tearing down Vulkan.
  - Verifies `VK_FORMAT_FEATURE_BLIT_SRC_BIT` on `RGBA8_UNORM` and `VK_FORMAT_FEATURE_BLIT_DST_BIT` on the chosen swapchain format before enabling Vulkan blitting.
  - Uploads guest RGBA8888 frames through a persistently mapped host-visible coherent staging buffer to a `DEVICE_LOCAL` image.
  - Uses bounded 500 ms timeouts on `vkWaitForFences` and `vkAcquireNextImageKHR`, resets `inFlightFence_` immediately before `vkQueueSubmit`, and transitions cleanly to the `ANativeWindow_lock` software fallback on `VK_ERROR_DEVICE_LOST` or submit failure (preventing driver/fence deadlocks).
  - Clears the swapchain image to pure OLED black (`{0.0f, 0.0f, 0.0f, 1.0f}`) for letterboxing and blits aspect-ratio-preserved with selectable `VK_FILTER_LINEAR` or `VK_FILTER_NEAREST`.
- **AAudio & `AudioMixer` (`aaudio_sink.cpp`, `audio_mixer.cpp`):**
  - Low-latency callback sink pulling interleaved stereo float PCM at 48 kHz from the lock-free SPSC `AudioMixer` ring buffer.
  - `sceAudioOutOutput` handles `param == 0` (S16 mono), `1` (S16 stereo), `2` (float mono upmixed to stereo without over-reading guest memory), and `3` (float stereo).
  - Atomic-safe `reset()` coordinates with in-flight producer/consumer calls via `activeOps_` + `resetting_` (`ScopedOp`) without locking the audio callback.
  - Clamps non-finite samples to silence and applies a smooth exponential underrun fade-out (`0.92f` per sample decay) instead of hard clicks.
- **Persistent Settings & Monochrome UI:** `Theme.kt` enforces a pure `#000000`/`#FFFFFF` grayscale palette (preserving the live hardware `scePadSetLightBar` accent strip on the smoked-glass DualShock 4 overlay). All display, speed, scaling filter, audio, touch, rewind, auto-save, watchdog, and profile settings persist in `SharedPreferences` (`gunther_prefs_v3`).
