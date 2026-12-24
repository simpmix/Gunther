# Compatibility Matrix

Gunther focuses on clean-room accuracy, transparency, and verifiable homebrew execution on Android.

## Executable & Container Formats

| Format | Status | Notes |
| :--- | :--- | :--- |
| Unencrypted Orbis ELF64 (`x86-64`) | **Supported** | Full load, `PT_LOAD`, `PT_TLS`, `PT_DYNAMIC`, `PT_SCE_DYNLIBDATA`, NID linking |
| Unencrypted PS4 fSELF (`0x1D3D154F`) | **Supported** | Unwraps unencrypted embedded ELF64 segments |
| Encrypted retail PS4 SELF | **Not Supported** | Detected by SELF encryption flag and cleanly rejected |
| `PARAM.SFO` (`\0PSF`) | **Supported** | Full binary parser for UTF-8 and uint32 entries |
| PS4 fPKG (`\x7FCNT`) | **Inspector** | Parses header, entry table, names, and unencrypted embedded `PARAM.SFO` |
| Encrypted retail PS4 PKG | **Header Only** | Reads unencrypted header metadata; cannot decrypt payload |

## Subsystems

| Subsystem | Status | Details |
| :--- | :--- | :--- |
| x86-64 GPR & ALU | **Strong** | Full 64-bit integer + `AH/CH/DH/BH`, stack, branch, `CMPXCHG`, `XADD`, `MOVBE`, `CRC32C`, `TZCNT`/`LZCNT`/`POPCNT`, `SHLD`/`SHRD`, `BT*`, guarded `DIV`/`IDIV`, bulk `REP STOS`/`MOVS` |
| SSE / SSE2 / SSE4.1 | **Strong** | Scalar & packed float/int arithmetic, NaN-safe conversions, `PCMPEQ*`/`PCMPGT*`, `PMOVMSKB`/`MOVMSKPS`, `PMULLD`/`PMULLW`/`PMULUDQ`, `PUNPCK*`, `PSLL*/PSRL*`, `CMPPS*`, `ROUNDSS/D`, `PEXTRD`/`PINSRD`, `PTEST`, `FENCE`/`MXCSR` |
| AVX / AVX2 / FMA | **Planned** | Not yet implemented |
| Dynamic Recompiler (JIT) | **Planned** | Current engine uses a 64-entry TLB + 1-entry code-page cached C++20 interpreter |
| Orbis HLE Modules | **12 Modules** | `libkernel` (+ `VirtualQuery`, `Mprotect`, rwlock/cond stubs, flip equeues), `libSceVideoOut`, `libSceGnmDriver`, `libScePad`, `libSceAudioOut`, `libSceSysmodule`, `libSceUserService`, `libSceSystemService`, `libSceRtc`, `libSceLibcInternal` (+ SysV `printf`/`sprintf`/`snprintf`), `libSceSaveData`, `libSceAppContent` |
| Liverpool PM4 Command Processor | **Good** | Register writes, `DRAW_INDEX_AUTO`, batched `DRAW_INDEX_2`, `INDIRECT_BUFFER`, `DMA_DATA`, `EVENT_WRITE_EOP`, `RELEASE_MEM`, scissor clipping, NaN vertex guard, PM4 opcode histogram |
| GCN 1.1 Shaders | **Cached Analyzer + Lifter** | Disassembles 13 encodings (incl. `SOPC`/`VOP3`) with FNV-1a analysis cache and lifts `SOP`/`VOP`/`VOP3`/`EXP` flows to GLSL 450; no full SPIR-V draw pipeline yet |
| Vulkan 1.1+ Presentation | **Hardened** | Swapchain-only resize reuse, bounded fence waits, `BLIT_SRC`/`DST` check, Linear/Nearest filter toggle, pure black letterbox, `ANativeWindow` fallback |
| AAudio 48 kHz Stereo | **Hardened** | Lock-free SPSC ring buffer, fixed float mono (`param == 2`), atomic-safe reset, underrun exponential fade-out |
| Save States & Rewind | **v2 + Rewind** | CRC32C-verified zero-page-compressed `.gstate` v2 (atomic write, v1 compat) + deduplicated Copy-on-Write Time-Travel Rewind Ring Buffer |
| Diagnostics & Stability | **Flight Recorder** | Execution Watchdog, rolling 60-sample frame latency/MIPS profiler & sparkline HUD, unresolved NID stub tracker, `A+`–`F` stability grade |
| Commercial Retail AAA Games | **Not Supported** | Requires decryption, full GCN→SPIR-V compiler, multi-threading, and ARM64 JIT |
