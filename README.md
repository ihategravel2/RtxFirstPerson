# RtxFirstPerson

See your full character in ray-traced reflections and shadows while keeping the usual first-person hands and held items in Minecraft Bedrock.

This is a native **LeviLamina client mod** for **Windows x64, Bedrock GDK 1.26.60.05**. Version 0.1.0 was tested with LeviLamina 26.60.14 and BetterRTX 1.4.4. You need ray tracing enabled and an RTX resource pack with reflective materials.

## Download

[Download RtxFirstPerson 0.1.0 for Bedrock 1.26.60.05 (Windows x64)](https://github.com/ihategravel2/RtxFirstPerson/releases/download/v0.1.0/RtxFirstPerson-0.1.0-1.26.60.05.zip)

Extract the ZIP and follow the [installation steps](#install-and-check). The source archives on GitHub are for building the mod yourself.

## Build from source

Use PowerShell with Visual Studio 2022 C++ x64 build tools, LLVM `clang-cl`, and the Xmake header packages pinned in [build.ps1](build.ps1). The tested build uses the LeviLamina **26.60.9** client SDK. Supply an SDK directory containing these paths.

```text
sdk/
  imports-client/LeviLamina.lib
  LeviLamina-26.60.9/src/
  LeviLamina-26.60.9/src-client/
```

Run this from the repository root, adjusting the SDK path as needed.

```powershell
.\build.ps1 -SdkRoot 'C:\path\to\sdk'
```

The script checks the bundled SafetyHook 0.8.0 and Zydis archive against its SHA-256 hash before extracting it. Pass `-Packages` if your Xmake packages live outside `%LOCALAPPDATA%\.xmake\packages`. See the [third-party notices](vendor/ThirdPartyNotices.txt).

## Install and check

1. Close Minecraft. Copy the extracted `RtxFirstPerson` folder into your LeviLamina instance's `mods` directory. If you built the mod yourself, copy `bin\RtxFirstPerson`.
2. Check that `mods\RtxFirstPerson` contains `RtxFirstPerson.dll`, `manifest.json` and `ThirdPartyNotices.txt`.
3. Open a ray-traced world and face a reflective surface in first person. Try changing held items, pausing and cycling cameras with F5.

The mod writes `reflection.log` beside the DLL. Add an empty `disabled.flag` there to compare with the original rendering, then remove the flag to resume. To uninstall, close the game and move the mod folder out of `mods`.

## How it works

The mod keeps the local player's full model in the ray tracing scene. It changes the body's DXR visibility mask from `0x03` to `0x02` so reflection and shadow rays can hit it while the first-person camera sees the normal arm and item. It also preserves the last gameplay pose during pause and handles transitions between held items.

Renderer hooks are specific to this game build. The mod checks the game version and renderer signatures before enabling them. Avoid running other controllers that patch the same renderer functions.

## Tests and limits

The [offline replay tests](tests/README.md) cover 81 scenes, pause and resume, item changes, and camera transforms. They run without Minecraft or LeviLamina.

Custom player geometry and multiplayer are unverified. A nearby object with the same geometry as a held item can be mistaken for it. The hand lighting adjustment can slightly change brightness. During testing, one camera transform went unrestored while switching to third person, with no visible artifact. The first-person view returned normally.
