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
| x86-64 GPR & ALU | **Strong** | Full 64-bit integer, stack, branch, `CMPXCHG`, `XADD`, `MOVBE`, `CRC32C`, `TZCNT`/`LZCNT`, string ops |
| SSE / SSE2 / SSE4.1 | **Good** | Scalar & packed float/int arithmetic, conversions, bitwise, shuffles, `PMULLD`, `PMINSD`/`PMAXSD` |
| AVX / AVX2 / FMA | **Planned** | Not yet implemented |
| Dynamic Recompiler (JIT) | **Planned** | Current engine uses a burst-fetch C++20 interpreter |
| Orbis HLE Modules | **12 Modules** | `libkernel`, `libSceVideoOut`, `libSceGnmDriver`, `libScePad`, `libSceAudioOut`, `libSceSysmodule`, `libSceUserService`, `libSceSystemService`, `libSceRtc`, `libSceLibcInternal`, `libSceSaveData`, `libSceAppContent` |
| Liverpool PM4 Command Processor | **Good** | Register writes, `DRAW_INDEX_AUTO`, `DRAW_INDEX_2`, `INDIRECT_BUFFER`, `DMA_DATA`, `EVENT_WRITE_EOP`, `RELEASE_MEM` |
| GCN 1.1 Shaders | **Analyzer + Lifter** | Disassembles 12 encodings and lifts basic `SOP`/`VOP`/`EXP` flows to GLSL 450; no full SPIR-V draw pipeline yet |
| Vulkan 1.1+ Presentation | **Working** | Aspect-preserving swapchain blit, Linear/Nearest filter toggle, `ANativeWindow` fallback |
| AAudio 48 kHz Stereo | **Working** | Lock-free SPSC ring buffer with float & S16 mono/stereo `AudioOut` input |
| Save / Load States | **Working** | Binary `.gstate` full CPU + RAM + LightBar snapshots |
| Commercial Retail AAA Games | **Not Supported** | Requires decryption, full GCN→SPIR-V compiler, multi-threading, and ARM64 JIT |
