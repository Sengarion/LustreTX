# Lustre TX

A mastering saturation plugin for macOS (VST3 and CLAP), built with [JUCE](https://juce.com). It adds subtle, dense harmonics rather than obvious distortion.

![Lustre TX](docs/screenshot.png)

## What it does

- **Red** saturates the high-mids and highs: presence and air. It also lifts the air gently (up to 1.5 dB).
- **Blue** saturates the lows and low-mids: warmth and weight. It also lifts the low end gently (up to 1.5 dB).
- **Cashmere In** steps through off, Red, Blue and both together (purple).
- **Drive** adds harmonics to the colours and sets how hard Crystal Drive works.
- **Crystal Drive** is a gentle, slightly asymmetric soft clip at the end of the chain.
- **Depth** keeps Red's colour in quiet passages and adds air to the highs (works while Red is on).
- **Bias Memory** lets loud bass hold back the 2nd harmonic for about a second.
- **Tolerance** gives left and right small, fixed differences, like two real channels.
- **Auto Gain** and **Match** keep the level steady, so you judge the colour and not the volume.
- **Calibration**, **Blend**, **Mono** and 2x / 4x / 8x **oversampling** (4x by default).

Latency is 3749 samples at 48 kHz (78 ms) and is reported to the host. It is meant for mixing and mastering, not for playing live through it.

## Build

You need macOS 11 or later, Xcode, CMake 3.22 or later and Ninja. CMake downloads JUCE 9.0.5 and clap-juce-extensions the first time.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The plugins end up in `build/LustreTX_artefacts/Release/VST3` and `.../CLAP`. Copy them to `~/Library/Audio/Plug-Ins/VST3` and `~/Library/Audio/Plug-Ins/CLAP`. Nothing is installed automatically.

If your host refuses the VST3, sign it again after building, because the build adds a file after signing:

```bash
codesign --force --deep --sign - "build/LustreTX_artefacts/Release/VST3/Lustre TX.vst3"
```

It has only been built and tested on macOS (Apple silicon and Intel code). Windows and Linux are untested.

### Tests

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DLUSTRE_BUILD_TOOLS=ON
cmake --build build
ctest --test-dir build -j 4
```

## Graphics

The knobs, buttons and panel were rendered with Blender from `Tools/ui/render_assets.py`.

## Licence

Copyright (C) 2026 Holtackers Audio

Lustre TX is free software under the [GNU Affero General Public License, version 3](LICENSE). It comes without any warranty. JUCE is used under the same licence. The other libraries and their licences are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Trademarks

Lustre TX is an independent project. It is not affiliated with, endorsed by or connected to Rupert Neve Designs or any other maker of audio equipment or plugins. All trademarks belong to their owners. VST is a registered trademark of Steinberg Media Technologies GmbH.
