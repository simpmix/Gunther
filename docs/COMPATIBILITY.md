# Compatibility Matrix

Gunther focuses on clean-room accuracy, transparency, and verifiable homebrew execution on Android.

## Executable & Container Formats

| Executable & Container Formats | Status | Notes |
| :--- | :--- | :--- |
| Extracted `/app0` Game Folder (`eboot.bin` + `sce_sys/param.sfo`) | **Supported** | Mounts directory read-only at `/app0`, parses `PARAM.SFO`, runs bounded `DT_INIT`, boots `eboot.bin`/`eboot.elf`/`eboot.self` |
| Unencrypted Orbis ELF64 (`x86-64`) | **Supported** | Full load, `PT_LOAD`, `PT_TLS`, `PT_DYNAMIC`, `PT_SCE_DYNLIBDATA`, NID linking |
| Unencrypted PS4 fSELF (`0x1D3D154F`) | **Supported** | Unwraps unencrypted embedded ELF64 segments |
| Encrypted retail PS4 SELF | **Not Supported** | Detected by SELF encryption flag and cleanly rejected (no Sony DRM keys) |
| `PARAM.SFO` (`\0PSF`) | **Supported** | Full binary parser for UTF-8 and uint32 entries |
| PS4 fPKG (`\x7FCNT`) | **Inspector + Plain Extractor** | Parses header/entries/names and extracts unencrypted plain entries (`sce_sys/param.sfo`, assets, `eboot.bin`) safely |
| Encrypted retail PS4 PKG | **Header Only** | Reads unencrypted header metadata; cannot decrypt payload |

## Subsystems

| Subsystem | Status | Details |
| :--- | :--- | :--- |
| x86-64 GPR & ALU | **Strong** | Full 64-bit integer + `AH/CH/DH/BH`, stack, branch, `CMPXCHG`, `XADD`, `MOVBE`, `CRC32C`, `TZCNT`/`LZCNT`/`POPCNT`, `SHLD`/`SHRD`, `BT*`, guarded `DIV`/`IDIV`, bulk `REP STOS`/`MOVS` |
| SSE / SSE2 / SSE4.1 | **Strong** | Scalar & packed float/int arithmetic, NaN-safe conversions, `PCMPEQ*`/`PCMPGT*`, `PMOVMSKB`/`MOVMSKPS`, `PMULLD`/`PMULLW`/`PMULUDQ`, `PUNPCK*`, `PSLL*/PSRL*`, `CMPPS*`, `ROUNDSS/D`, `PEXTRD`/`PINSRD`, `PTEST`, `FENCE`/`MXCSR` |
| AVX / AVX2 / FMA | **Planned** | Not yet implemented |
| Dynamic Recompiler (JIT) | **Planned** | Current engine uses an 8K pre-decoded, peephole-fused, direct-slot-chained C++20 interpreter + 64-entry TLB + ARM64 NEON/CRC32C compat layer |
| Multi-Threading (`pthreads`) | **Supported (Cooperative)** | Deterministic `GuestThread` round-robin scheduler with `scePthreadCreate`/`Join`/`Detach`/`Exit`/`Once`, real blocking mutexes, condvars, semaphores, and event flags |
| Orbis HLE Modules | **16 Modules** | `libkernel` (pthreads/sema/evf/`VirtualQuery`/`Mprotect`/flip equeues), `libSceVideoOut`, `libSceGnmDriver`, `libScePad`, `libSceAudioOut`, `libSceSysmodule`, `libSceUserService`, `libSceSystemService`, `libSceRtc`, `libSceLibcInternal` (SysV `printf`/`snprintf` + VFS-backed `FILE*` stdio + C/C++ runtime), `libSceSaveData`, `libSceAppContent`, `libSceCommonDialog`, `libSceMsgDialog`, `libScePlayGo`, `libSceNpManager` |
| Liverpool PM4 Command Processor | **Good** | Register writes, `CB_BLEND0_CONTROL` (opaque/alpha/additive), `DB_DEPTH_CONTROL` override, `DRAW_INDEX_AUTO`, batched `DRAW_INDEX_2`/`OFFSET_2`, `INDIRECT_BUFFER`, `IT_DRAW_SOLID_RECT`, `IT_DRAW_TEX_QUAD` (RGBA8888 tinted sprites), `DMA_DATA`, `EVENT_WRITE_EOP`, `RELEASE_MEM`, analytic scanline rasterizer, scissor clipping, NaN vertex guard |
| GCN 1.1 Shaders | **Cached Analyzer + Lifter** | Disassembles 13 encodings (incl. `SOPC`/`VOP3`) with FNV-1a analysis cache and lifts `SOP`/`VOP`/`VOP3`/`EXP` flows to GLSL 450; no full SPIR-V draw pipeline yet |
| Vulkan 1.1+ Presentation | **Hardened** | Zero-wait `frameCv_` wake, swapchain-only resize reuse, bounded fence waits, `BLIT_SRC`/`DST` check, Linear/Nearest filter toggle, pure black letterbox, `ANativeWindow` fallback |
| AAudio 48 kHz Stereo | **Hardened** | Lock-free SPSC ring buffer, fixed float mono (`param == 2`), atomic-safe reset, underrun exponential fade-out |
| Save States & Rewind | **v3 + Rewind** | CRC32C-verified zero-page-compressed `.gstate` v3 (threads, mutexes, semaphores, event flags; atomic write, v1/v2 compat) + deduplicated Copy-on-Write Time-Travel Rewind Ring Buffer |
| Diagnostics & Stability | **Flight Recorder** | Execution Watchdog, rolling 60-sample frame latency/MIPS profiler & dashed-target sparkline HUD, unresolved NID stub tracker, `A+`–`F` stability grade |
| Commercial Encrypted Retail AAA | **Not Supported** | Gunther executes unencrypted/extracted games & homebrew only — no Sony DRM decryption keys, full GCN→SPIR-V shader compiler, or raw AArch64 JIT yet |
