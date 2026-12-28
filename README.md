# RexOS v0.3.0 / rexkernel

A bare-metal, multi-architecture operating system and Windows 11-grade compositing desktop environment (`RexDE v2`) built from scratch in C23 and hand-tuned GAS assembly for **`x86_64`** and **`aarch64`** (with an extensible `riscv64` HAL porting contract).

![RexOS v0.3.0 Desktop](screenshots/rexos-desktop.png)
![RexOS v0.3.0 Frosted-Glass Start Menu](screenshots/rexos-startmenu.png)

## Highlights (v0.3.0)

### Windows 11-Grade Desktop Environment (`RexDE v2`)
- **Anti-Aliased TrueType Fonts**: Build-time baked 8-bit alpha glyph atlases (`tools/bake_fonts.py`) using **Selawik** (metric-compatible Segoe UI at 12px/14px/14px-Semibold/18px-Semibold) and **DejaVuSansMono** (13px).
- **Procedural Bloom Wallpaper**: Smooth, FPU-free integer fixed-point Windows 11 Bloom folded-silk wallpaper at `1280×800×32bpp` (plus *Midnight Slate* and *Warm Sunset* themes switchable live in Settings).
- **Real Frosted Glass (Acrylic/Mica) & Soft Shadows**: Fast 2-pass separable box blur (`gfx_blur_rect`), translucent tint overlays, luminous 1px top/outer rims, anti-aliased rounded corners, and multi-pass drop shadows.
- **Desktop Shell**: Left-column desktop shortcut icons, centered 48px frosted-glass taskbar with Search pill, active app indicators, live system tray + hardware RTC clock, and a working frosted-glass **Start Menu** (toggled via Start button or `Tab`/`Super`).
- **7 Working Interactive Apps** backed by real kernel state:
  1. **File Explorer**: Sidebar navigation, breadcrumb bar, `Up` / `+ File`, live VFS browsing, click-to-open in Notepad.
  2. **Notepad**: Multi-line editable text editor with PS/2 keyboard typing, caret, and `Save` directly to VFS.
  3. **Calculator**: Windows 11 Calculator with expression line, 18px bold display, full 5×4 keypad, and keyboard support.
  4. **Task Manager**: Live emerald CPU telemetry sparkline, PMM + 1 EB RAM architecture card, 8-class Slab cache bars, and active scheduler thread table.
  5. **Windows Terminal (`rexsh`)**: Tabbed terminal running real kernel shell commands (`uname`, `date`, `ls`, `cat`, `write`, `mkdir`, `rm`, `ps`, `mem`, `uptime`, `bench`, `hexdump`, `clear`).
  6. **Paint**: 2D drawing canvas with 8-color swatch bar, S/M/L brush sizes, `Clear`, and click-and-drag mouse painting.
  7. **Settings**: Live **Dark / Light Mode** switcher, Wallpaper picker, **16K Display Profiles** viewer, and **1 EB RAM** / system info.

### Core Kernel & OS Internals
- **1 EB (`2^60` bytes / 1024 PB) RAM Architecture**: O(1) 2-level hierarchical bitmap boot PMM + sparse 60-bit multi-zone physical memory manager (`pmm_zone_t`) supporting `4 KiB`, `2 MiB`, and `1 GiB` huge-page descriptors up to `0x1000000000000000ULL`, paired with 5-level `LA57` VMM metadata (`vmm_caps_t`, `vmm_va_indices_5lvl`).
- **16K Display (`15360×8640`) & DPI Scaling**: Resolution-independent 64-bit stride/offset framebuffer engine (`(uint64_t)y * pitch_bytes + x * 4`), DPI scale factor (`scale_x100`, 1x–8x), and display profiles from `1280×800` up to `15360×8640` (530,841,600 bytes/frame) with zero 32-bit overflow.
- **Native ELF64 Loader (`kernel/elf.c`)**: Validates ELF64 headers and `PT_LOAD` segments, allocates PMM frames, copies code/zeroes `.bss`, syncs instruction cache on `aarch64`, executes loaded entry points, and unloads with zero leaks.
- **Real Hardware RTC & Uptime**: CMOS RTC (`0x70`/`0x71`) on `x86_64` and PL031 RTC (`0x09010000`) on `aarch64`, plus monotonic `hal_uptime_ms()` backed by `RDTSC` / `CNTVCT_EL0`.
- **Concurrency & Scheduling**: 64-byte cache-line-aligned ticket spinlocks, lock-free SPSC & Vyukov MPSC ring buffers, 8-class 64B-aligned Slab allocator, O(1) 64-level priority-bitmap scheduler with callee-saved GAS context switching, and fast `SYSCALL` / `SVC #0` dispatch.

## Building & Running

Requires `clang`, `ld.lld`, `llvm-objcopy`, `make`, `qemu-system-x86_64`, `qemu-system-aarch64`, and `python3` (with Pillow for font baking / screenshots).

```bash
make clean && make test   # Build & run all 15 self-tests + microbenchmarks on x86_64 and aarch64
make run-gui-x86_64       # Boot RexOS v0.3.0 / RexDE v2 interactively at 1280x800 in QEMU
make screenshot-x86_64    # Capture live QEMU desktop + Start Menu PNGs
```
