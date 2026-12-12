# Compatibility

## Requirements

| | |
|---|---|
| CPU | x86-64. Distribution libraries may require newer CPU features than the engine itself; locally built CachyOS packages can target x86-64-v3. |
| GPU | Vulkan **1.3** with `VK_KHR_dynamic_rendering`/synchronization2 (core 1.3). Mesa RADV (AMD GCN and newer), ANV (Intel Gen 9+), NVIDIA proprietary 525+ and NVK are 1.3 drivers; lavapipe (CPU) works for tests and offscreen rendering, too slow for play |
| Vulkan loader | from the host (`vulkan-icd-loader` / `libvulkan1`); never bundled |
| Display | Wayland or X11 through SDL3 (the bundled launcher has the Qt Wayland, X11 and offscreen platforms) |
| Audio | OpenAL Soft over PipeWire, PulseAudio or ALSA (SDL3/OpenAL pick the host backend at run time) |
| Input | keyboard, mouse; any gamepad SDL3 knows (XInput/DualShock/DualSense/Switch/generic with SDL mappings), hot-plug |
| Linux runtime | The AppImage and portable archive use host glibc. The 0.3.0 Arch packages required glibc 2.44 via FFmpeg; this is not a verified minimum for newer builds. On older distributions build locally with a compiler supporting `-std=c++26`. |
| Windows runtime | x64 Windows 10 (1903+) or 11, with the system `vulkan-1.dll` and a Vulkan 1.3 driver. A Windows cross-build or Wine run does not establish native driver compatibility. |
| Game data | your FIFA 99 **Europe** CD (1.0), optionally patch 1.1; other editions are reported as unknown variants by Validate and are untested |

## Tested configurations (historical, not 0.11.0 validation)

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
* **Network play** — UDP port 1106 by default. Internet hosting tries UPnP, PCP or NAT-PMP and
  uses STUN for address discovery. If automatic mapping fails, a reachable address and manual
  forwarding or a VPN may be needed; see [NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md).
* **Optional models** — 0.11.0 does not package replacement models. User imports are independent
  of the installed version. See [INSTALL.md](INSTALL.md#updating-an-installed-copy) before upgrading.
* **Front-end video** needs FFmpeg's `eamad` decoder (bundled in the packages; from-source builds
  without FFmpeg skip the videos).
* **No OpenGL backend** — the goal lists OpenGL as optional. Every Linux GPU driver that can run the game
  already provides Vulkan 1.3: RADV, ANV, NVK and NVIDIA's own driver, plus lavapipe on the CPU. A
  second backend would double the renderer code. It would also double the pixel-exact checks that
  keep the original mode faithful (`visual_golden`, the Vulkan offscreen tests). That cost buys no
  hardware the Vulkan path cannot already reach. The renderer interface (`docs/RENDERER.md`) does not
  rule out adding one later.
