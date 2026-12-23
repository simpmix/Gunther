# Gunther Architecture

## High-Level Layers

Gunther separates emulation logic from platform UI so the core engine compiles identically on desktop hosts (unit/integration testing) and Android NDK (`arm64-v8a` / `x86_64`).

1. **`core/` (Pure C++20, zero Android deps):** CPU, Memory, VFS, Binary Loaders, NID Linker, HLE Runtime, Liverpool PM4 GPU, GCN Analyzer/Lifter, AudioMixer, PadState, Save/Load State.
2. **`app/src/main/cpp/` (Android NDK / JNI):** Vulkan 1.1+ swapchain presenter (`vulkan_renderer.cpp`), AAudio 48 kHz low-latency output (`aaudio_sink.cpp`), JNI bridge (`jni_bridge.cpp`).
3. **`app/src/main/java/com/gunther/ps4emu/` (Kotlin + Jetpack Compose):** Library, Emulator runtime screen with immersive fullscreen + DualShock 4 overlay + live HUD, Inspector, and Settings.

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

Memory is backed sparsely by 4 KiB pages stored in `std::unordered_map<u64, Page>`. `MemoryManager::readUpTo` fetches up to 15 instruction bytes under a single lock acquisition.

---

## Orbis Dynamic Linking & NIDs

Gunther computes standard Orbis NIDs inside `core/src/loader/nid.cpp`:
1. Append the 16-byte Orbis dynlib suffix to the ASCII symbol name.
2. Compute RFC 3174 SHA-1 digest.
3. Reverse the first 8 digest bytes and encode with Base64 (replacing `/` with `-`, stripping `=`) to produce the 11-character NID.

Both standard SysV `PT_DYNAMIC` tables and Orbis `PT_SCE_DYNLIBDATA` tables are supported. Imported slots (`R_X86_64_JUMP_SLOT`, `R_X86_64_GLOB_DAT`, `R_X86_64_64`) are patched to HLE trampoline addresses in `0xF000_xxxx`. Unresolved imports receive logging stubs returning `SCE_OK` so execution remains observable.

---

## Liverpool PM4 GPU & GCN 1.1 → GLSL 450 Lifter

`LiverpoolGpu` decodes AMD GCN 1.1 PM4 Type-3 packets from guest RAM:
- **Register banks:** Config (`0x0000`), Context (`0xA000`), SH (`0x2C00`), UConfig (`0xC000`)
- **Command chaining:** `IT_INDIRECT_BUFFER` (bounded recursion depth ≤ 8)
- **Fast clear:** Writing `CB_COLOR0_CLEAR_WORD0` clears color and depth buffers
- **Drawing:** `IT_DRAW_INDEX_AUTO` and `IT_DRAW_INDEX_2` (16/32-bit indices, `DI_PT_TRILIST`, `TRISTRIP`, `LINELIST`, `LINESTRIP`) reading `GpuVertex` streams pointed to by `SPI_SHADER_USER_DATA_VS0/1`
- **Sync & DMA:** `IT_DMA_DATA`, `IT_EVENT_WRITE_EOP`, `IT_RELEASE_MEM`

`gcn_decoder.cpp` disassembles Sea Islands / Liverpool instructions (`SOP2`, `SOP1`, `SOPK`, `SOPP`, `SMRD`, `VOP2`, `VOP1`, `VOPC`, `VOP3`, `EXP`, `MUBUF`, `DS`). `translateGcnToGlsl()` lifts decoded `SOP*`/`VOP*`/`EXP` flows into readable `#version 450` GLSL fragment shader IR.

---

## Binary Save-State Format (`.gstate`)

| Field | Size |
| :--- | :--- |
| Magic `"GNST"` (`0x54534E47`) | 4 bytes |
| Format version (`1`) | 4 bytes |
| GPRs (`RAX`–`R15`), `RIP`, `RFLAGS`, `FS_BASE`, `GS_BASE`, `XMM0`–`XMM15`, `MXCSR`, counters | 436 bytes |
| Heap / direct / flexible cursors + `pageCount` | 28 bytes |
| Array of `(u64 pageIdx, u8[4096] data)` | `pageCount × 4104` bytes |
| DualShock 4 LightBar RGB | 3 bytes |

---

## Android Rendering & Audio

- **Vulkan 1.1+ (`vulkan_renderer.cpp`):** Uploads the emulator's RGBA8888 front buffer via a host-visible coherent staging buffer to a `DEVICE_LOCAL` image, clears the swapchain image to dark obsidian for letterboxing, and blits aspect-ratio-preserved with selectable `VK_FILTER_LINEAR` or `VK_FILTER_NEAREST`. Falls back to `ANativeWindow_lock` blitting if Vulkan initialization fails.
- **AAudio (`aaudio_sink.cpp`):** Pulls interleaved stereo float PCM at 48 kHz from the lock-free SPSC `AudioMixer` ring buffer in low-latency callback mode.
