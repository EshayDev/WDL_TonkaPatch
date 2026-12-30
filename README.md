# WDL_TonkaPatch

**TonkaPatch** is an ASI plugin for Watch Dogs: Legion (2020) that can:

- Skip the startup videos.
- Prevent the mouse cursor from locking to the centre of the screen during startup.
- Skip the wait for game servers when starting offline.
- Remove black bars from cutscenes.
- Remove the 30 FPS cap in menus and loading screens.
- Enable upscaling or native-resolution anti-aliasing with NVIDIA DLSS, AMD FSR or Intel XeSS.
- Enable frame generation with NVIDIA DLSS, AMD FSR or Intel XeSS on supported GPUs.
- Reduce input latency during frame generation with NVIDIA Reflex, AMD Anti-Lag 2 or Intel XeLL.

## Installation & Config

Place `WDL_TonkaPatch.asi`, `WDL_TonkaPatch.ini` and the included DLLs beside the game's executable.

Configure settings in `WDL_TonkaPatch.ini`.

## Building

Use Visual Studio 2026 with ClangCL, the Windows SDK, CMake 4.2 or newer, and Git.

```powershell
cmake --preset windows-x64-release
cmake --build --preset windows-x64-release
cmake --install build/x64 --config Release --prefix out
```

## Acknowledgements

- [PlayDay](https://github.com/playday3008) for [PatchFix](https://github.com/playday3008/PatchFix).
- [Lyall](https://codeberg.org/Lyall) for [UltrawidePatches](https://codeberg.org/Lyall/UltrawidePatches/src/branch/main/Watch%20Dogs%20Legion).
- [AMD](https://github.com/GPUOpen-LibrariesAndSDKs) for the [FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) and [Anti-Lag 2 SDK](https://github.com/GPUOpen-LibrariesAndSDKs/AntiLag2-SDK).
- [Intel](https://github.com/intel) for the [XeSS SDK](https://github.com/intel/xess).
- [NVIDIA](https://github.com/NVIDIA) for the [DLSS SDK](https://github.com/NVIDIA/DLSS) and [Streamline](https://github.com/NVIDIA-RTX/Streamline).
- [ThirteenAG](https://github.com/ThirteenAG) for [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader).
- [cursey](https://github.com/cursey) for [safetyhook](https://github.com/cursey/safetyhook).
- [metayeti](https://github.com/metayeti) for [mINI](https://github.com/metayeti/mINI).
- [gabime](https://github.com/gabime) for [spdlog](https://github.com/gabime/spdlog).
