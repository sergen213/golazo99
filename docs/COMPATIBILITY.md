# Compatibility

## Requirements

| | |
|---|---|
| CPU | x86-64. The engine is light (≈0.15 ms CPU per frame on the reference machine, `docs/PERFORMANCE.md`) |
| GPU | Vulkan **1.3** with `VK_KHR_dynamic_rendering`/synchronization2 (core 1.3). Mesa RADV (AMD GCN and newer), ANV (Intel Gen 9+), NVIDIA proprietary 525+ and NVK are 1.3 drivers; lavapipe (CPU) works for tests and offscreen rendering, too slow for play |
| Vulkan loader | from the host (`vulkan-icd-loader` / `libvulkan1`); never bundled |
| Display | Wayland or X11 through SDL3 (the bundled launcher has the Qt Wayland, X11 and offscreen platforms) |
| Audio | OpenAL Soft over PipeWire, PulseAudio or ALSA (SDL3/OpenAL pick the host backend at run time) |
| Input | keyboard, mouse; any gamepad SDL3 knows (XInput/DualShock/DualSense/Switch/generic with SDL mappings), hot-plug |
| glibc | the release binaries are built on Arch Linux (glibc 2.44, GCC 16) and need **glibc ≥ 2.44** (the bundled FFmpeg `libavutil` imports `sinh`/`cosh`@GLIBC_2.44; the project's own binaries need 2.43). Older distributions (Debian 12/13, Ubuntu 24.04, RHEL 9): build from source with GCC ≥ 15 or Clang ≥ 20 that supports `-std=c++26` |
| Game data | your FIFA 99 **Europe** CD (1.0), optionally patch 1.1; other editions are reported as unknown variants by Validate and are untested |

## Tested configurations

| Configuration | Result (0.3.0, 2026-11-27) |
|---|---|
| CachyOS (Arch), kernel 7.3.6, KDE Plasma Wayland; AMD Radeon RX 7900 XTX, Mesa RADV 26.3.1, Vulkan loader 1.4.363; SDL 3.4.20, Qt 6.12.1, OpenAL Soft 1.25.2 | full test suite with the original files passes (see `docs/TESTING.md`); front end, matches, launcher; AppImage and portable archive smoke-tested from an empty HOME |
| `archlinux:latest` container (Docker, no GPU), GCC 16 and Clang 23 with ASan/UBSan, lavapipe | the CI jobs (build, tests without game data, clang-format, clang-tidy subset, packaging) pass |

Not yet tested by the project: NVIDIA, Intel and older AMD GPUs; non-Arch distributions; X11
sessions; Steam Deck. Reports with **Copy diagnostics** from the launcher's Troubleshooting page are
welcome.

## Notes

* **Vulkan device choice** — with several GPUs, pick one on the launcher's Graphics page (stored by name
  or `pipelineCacheUUID`); *Automatic* prefers a discrete GPU.
* **Validation layers** (`vulkan-validation-layers`) are only needed for the Graphics page's debugging
  option and the test suite.
* **Present modes** — vsync on = FIFO (always available); off = mailbox, falling back to immediate.
  The game runs its simulation at 30 Hz regardless of the frame rate.
* **Wayland** — the game window is native Wayland through SDL3; set `SDL_VIDEODRIVER=x11` to force
  XWayland. The launcher uses Qt's Wayland platform when `qt6-wayland` is present (bundled in the
  AppImage); `QT_QPA_PLATFORM=xcb` forces X11.
* **AppImage without FUSE** (containers, some immutable distributions) — run with
  `--appimage-extract-and-run` or use the portable archive.
* **Headless / CI** — `fifa99 … --screenshot` renders offscreen without a display (any Vulkan device,
  lavapipe included); `SDL_VIDEODRIVER=offscreen` drives the window path without a window.
* **Network play** — UDP port 1106 by default; open it on the host's firewall. No NAT traversal: on the
  Internet the host needs a reachable address (port forwarding or a VPN).
* **Front-end video** needs FFmpeg's `eamad` decoder (bundled in the packages; from-source builds
  without FFmpeg skip the videos).
* **No OpenGL backend** — the goal lists OpenGL as optional. Every Linux GPU driver that can run the game
  already provides Vulkan 1.3: RADV, ANV, NVK and NVIDIA's own driver, plus lavapipe on the CPU. A
  second backend would double the renderer code. It would also double the pixel-exact checks that
  keep the original mode faithful (`visual_golden`, the Vulkan offscreen tests). That cost buys no
  hardware the Vulkan path cannot already reach. The renderer interface (`docs/RENDERER.md`) does not
  rule out adding one later.
