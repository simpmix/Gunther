# Writing Orbis Homebrew ELFs for Gunther

You can write and run your own unencrypted x86-64 Orbis ELF64 binaries inside Gunther without needing a commercial SDK.

## Reference Example

Inspect [tools/build_sample_homebrew.py](../tools/build_sample_homebrew.py) for a complete, working ELF64 + `PT_DYNAMIC` + Orbis SHA-1 NID + PLT/GOT emitter producing four runnable demos:
- `orbis_cube.elf` — PM4 `IT_DRAW_INDEX_AUTO` + SSE2 3D transform + `scePadReadState` + `scePadSetLightBar` + `sceAudioOutOutput`
- `orbis_plasma.elf` — Direct `VideoOut` RGBA8888 pixel buffer rendering + stereo audio synthesis
- `orbis_selftest.elf` — Live CPU/SSE2/CPUID/TLS/DirectMem/Libc diagnostics
- `orbis_starfield.elf` — PM4 `IT_INDIRECT_BUFFER` chaining + `IT_INDEX_TYPE` + `IT_DRAW_INDEX_2` + `IT_EVENT_WRITE_EOP` fence writeback

## Calling Orbis HLE Functions

Use standard SysV AMD64 calling conventions (`RDI`, `RSI`, `RDX`, `RCX`, `R8`, `R9`, then stack; `XMM0`–`XMM7` for floats; return in `RAX` / `XMM0`). Symbols in `.dynsym` may use either:
- Exact plain function names (e.g., `scePadReadState`), **or**
- Authentic 11-character Orbis SHA-1 NIDs (computed by `core/src/loader/nid.cpp` or the app's Inspector tab!).

## Gunther PM4 Vertex Convention

For fast software/Vulkan rendering via `IT_DRAW_INDEX_AUTO` / `IT_DRAW_INDEX_2`:
1. Place an array of 16-byte vertices `{ float x, y, z; uint32_t colorABGR; }` in guest memory (`x, y` in NDC `[-1, 1]`, `z` in `[0, 1]`).
2. Write the 64-bit guest pointer into `SPI_SHADER_USER_DATA_VS0` (`0x4C`) and `VS1` (`0x4D`) via `IT_SET_SH_REG` (`0x76`).
3. Set clear color via `IT_SET_CONTEXT_REG` (`0x69`) writing `CB_COLOR0_CLEAR_WORD0` (`0x31F`).
4. Set primitive type via `IT_SET_UCONFIG_REG` (`0x79`) writing `VGT_PRIMITIVE_TYPE_UC` (`0x242`): `2` = line list, `3` = line strip, `4` = triangle list, `6` = triangle strip.
5. Issue `IT_DRAW_INDEX_AUTO` (`0x2D`) or `IT_DRAW_INDEX_2` (`0x27`).
6. Submit via `sceGnmSubmitAndFlipCommandBuffers`.

## Testing Locally Before Sideloading

```bash
./build-host/gunther_tests path/to/your_homebrew_dir
```
Or open the `.elf` directly inside Gunther on Android using **Load ELF / SELF / PKG**.
