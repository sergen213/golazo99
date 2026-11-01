# Development environment (inspected 2026-10-31)

| Item | Value |
|---|---|
| OS / kernel | CachyOS, Linux 7.3.0-4-cachyos, x86_64 |
| GPU | AMD Radeon RX 7900 (Navi 31), Vulkan 1.4.363 headers/loader + validation layers |
| Compilers | GCC 16.2.1, Clang 23.1.4 |
| Build | CMake 4.4.5, Ninja 1.13.2 |
| Python | 3.14.8 |
| RE | Ghidra 12.1.2, objdump, 7z, bsdtar, tesseract (manual OCR) |
| Libraries | SDL3 3.4.18, OpenAL-soft 1.25.2, libpng 1.6.59, zlib-ng, glm 1.0.3, shaderc/glslc |
| Disk | /mnt/2nd4TB: 2.8 TB free |

C++ standard: `CMAKE_CXX_STANDARD 26` (C++26 DIS approved March 2026, supported by GCC 16 /
Clang 23). Code restricts itself to features both compilers implement.

## Existing project audit
All eight paths were accessible; both `CitroenC4Robot` entries resolve to the same directory.
| Path | Relevance |
|---|---|
| `/mnt/1st4TB/etiyami` | Native SDL3 + Vulkan/OpenGL port; `embed_spirv.py` SPIR-V embedding pattern and Vulkan renderer structure are a reference |
| `/mnt/1st4TB/Kabus 22` | Native port with AppImage/installer packaging scripts (`build-appimage`, `packaging/`) — reference for packaging |
| `/mnt/1st4TB/Pusu: Uyanış`, `/mnt/2nd4TB/IKV`, `/mnt/2nd4TB/CitroenC4Robot`, `/mnt/2nd4TB/SuperCan`, `/mnt/1st4TB/BugsBunny` | Other ports/RE projects; no FIFA/EA-specific code. Not modified, not used as output. |
No prior FIFA 99 research existed on the machine.

## Original files
User-supplied archives in `/mnt/2nd4TB/FIFA99/` were extracted read-only to
`/mnt/2nd4TB/FIFA99/original/{iso/extracted,rip/FIFA_99,patch_official,patch_d3d}` (outside the
repository). Generated output: `/mnt/2nd4TB/FIFA99/generated/`.
