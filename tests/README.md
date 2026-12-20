# Offline reflection replay

From the project root, open a Visual Studio 2022 x64 Native Tools prompt and run

```bat
cl /nologo /W4 /WX /permissive- /std:c++20 /O2 /EHsc /DNDEBUG tests\replay.cpp
replay.exe
```

You can also pass the full path to `scenes.bin` as the first argument. The test runs without a game client or launcher. It checks the C++ scene logic, leaving hook placement, startup and visible rendering for a live game test.

## Fixture provenance

The fixture contains records from the RTX-Pix-Lab 1.26.60.05 test world. Addresses are replaced with opaque identities that preserve equality within each scene. The file contains no executable, textures or shaders.

| Input | Check |
| --- | --- |
| 48 stock scene builds, 8,541 descriptors | No false local-body selection in these unmodified perspectives |
| 27 reconstructed first-person scenes | Match the four retained meshes and any corresponding held item after shifting recorded third-person bodies by the measured terrain displacement |
| 6 frames recorded with the earlier controller | Recover the same selected records after undoing its visibility change and restore all camera transforms byte for byte |
| 12 observed pose entries | Match four live meshes through two pause frames, reject a different actor or cache slot, then resume |
| Synthetic cases | Exercise item transitions, ambiguous candidates, invalid input and bounded history |

One geometric ambiguity remains. A unique nearby object that happens to share the hand's geometry can be mistaken for the matching world item. Duplicate candidates are skipped.
