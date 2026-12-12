# SoundSplice

A cross-platform **audio editor** written in C++, in the spirit of Audacity: record, import,
edit and process audio on a multi-track timeline, then export the result.

> SoundSplice started from Looper-Audio, a loop-centric DAW, and has been stripped down to a
> focused audio editor: its MIDI, synth and Session view are gone. Looper-Audio's `.looper`
> project files are not read; [`docs/PLAN.md`](docs/PLAN.md) is its original build plan, kept for reference.

## Features

- **Tracks** — audio tracks holding file-backed clips, and bus tracks that mix what is routed or
  sent to them. Clips can be moved, resized, copied, duplicated and dragged between audio tracks
  on a zoomable timeline.
- **Import and record** — drag audio files onto the timeline or import them from the file browser;
  record from an audio input (with count-in, metronome and input monitoring).
- **Audio editing** — a waveform editor with cut, copy, paste, delete, trim to selection, split,
  silence, fade in/out, reverse, normalize, per-clip gain, speed and pitch changes, noise reduction
  (capture a noise print, then reduce), and applying an effect chain to a selection. Edits write a
  new file, so they are undoable.
- **Effects** — a per-track insert chain of built-in effects (filter, EQ, delay, reverb, drive,
  compressor, gate, tremolo, chorus, wobble) and hosted VST3/AudioUnit plugins, and the same
  chain on the master bus.
- **Mixing** — a mixer strip per track (gain, pan, mute, solo, meter), gain and pan automation
  lanes you can draw or record, and master gain automation.
- **Mastering and analysis** — a master-bus mastering rack (EQ, exciter, widener, reverb,
  maximizer) with presets, and a spectrum analyser for a selection.
- **Export** — WAV, BW64, Wave64, AIFF, FLAC, WavPack, Ogg Vorbis, Opus or MP3 (and M4A on Windows), as a full mix or as per-track stems.
- **Workspace** — dockable panes you can rearrange by dragging tabs, with built-in *Multitrack*
  and *Waveform* layouts, and undo/redo for every document edit.

Projects are saved as `.splice` files.

## Tech stack

- **C++20**, **CMake** (≥ 3.24), dependencies via **CPM.cmake**
- **JUCE 8** for audio I/O, plugin hosting and GUI
- **LAME** (built from source) for MP3 export
- **Catch2 v3** for unit tests
- CI on macOS, Windows and Linux via GitHub Actions

## Prerequisites

- A C++20 compiler: Xcode/AppleClang, MSVC 2022, or GCC/Clang on Linux
- CMake ≥ 3.24 and Git
- **Windows:** Visual Studio 2022 (or its Build Tools) with the C++ workload. It ships its own
  CMake if you don't have one on your `PATH`.
- **Linux only:** the JUCE system dependencies —
  ```bash
  sudo apt-get install -y libasound2-dev libjack-jackd2-dev ladspa-sdk \
    libfreetype-dev libfontconfig1-dev libx11-dev libxcomposite-dev \
    libxcursor-dev libxext-dev libxinerama-dev libxrandr-dev libxrender-dev \
    libglu1-mesa-dev mesa-common-dev
  ```

## Build & run

```bash
# Configure (first run downloads JUCE, Catch2 and LAME via CPM — this takes a while)
cmake -S . -B build

# Build everything
cmake --build build --config Release --parallel

# Run the app — JUCE puts it under SoundSplice_artefacts/, not build/bin/
open build/src/app/SoundSplice_artefacts/Release/SoundSplice.app                          # macOS
# ./build/src/app/SoundSplice_artefacts/Release/SoundSplice.app/Contents/MacOS/SoundSplice  # macOS, attached to terminal
# ./build/src/app/SoundSplice_artefacts/Release/SoundSplice                                # Linux
# .\build\src\app\SoundSplice_artefacts\Release\SoundSplice.exe                            # Windows
```

(Replace `Release` with your build type if you configured a different one.)

CMake options, all `ON` by default:

| Option | Builds |
| --- | --- |
| `SOUNDSPLICE_BUILD_APP` | the application (pulls JUCE) |
| `SOUNDSPLICE_BUILD_TESTS` | the unit and GUI tests (pulls Catch2) |
| `SOUNDSPLICE_BUILD_TOOLS` | `soundsplice-cli` and the headless `soundsplice_bounce` render/smoke-test tool (needs the app) |

And two that only change how long a build takes, also `ON` by default:

| Option | Does |
| --- | --- |
| `SOUNDSPLICE_PCH` | precompiles the JUCE and Catch2 headers once per target, rather than parsing them in every file |
| `SOUNDSPLICE_LTO` | link-time optimisation for a Release build of the app. It makes the final link take minutes even after a one-file change, so turn it off (`-DSOUNDSPLICE_LTO=OFF`) for day-to-day Release builds, or build `RelWithDebInfo`, which never uses it |

On Windows, Ninja (`-G Ninja`) tends to build faster than the Visual Studio generator: it schedules
every file of every target across the cores, where Visual Studio compiles in parallel only within
targets that ask for it (JUCE's do, the headless tests and third-party libraries don't). Run it from
an *x64 Native Tools Command Prompt* so it finds the compiler.

## Command line

`soundsplice-cli` converts, analyzes and processes audio, and renders projects, with no window:

```bash
soundsplice-cli convert take.wav take.flac --rate 44100 --bits 16
soundsplice-cli analyze mix.wav
soundsplice-cli apply "Podcast clean-up" raw/ --out cleaned/ --loudness -16
soundsplice-cli render show.splice show.wav --stems
soundsplice-cli render show.splice show.mp3 --preset "Podcast MP3" --report
```

`apply` runs a macro saved in the app (Tools > Macros) when it's made of effects; `soundsplice-cli
macros` lists them. `render` runs the app itself with no window, so a project renders exactly as
File > Export Audio would - with a render preset saved there, if you like; it finds the app beside the tool, or say where with `--app`.

## Tests

```bash
ctest --test-dir build -C Release --output-on-failure
```

That runs `soundsplice_tests` (headless: real-time primitives, engine DSP, model, layout
geometry), `soundsplice_gui_tests` (constructs real JUCE components and checks they are parented,
laid out and wired, and renders audio end to end through the engine and measures it) and
`soundsplice_bounce` (renders a demo offline, fails if it's silent, and hosts a real plugin if
there is one).

For a fast test-only loop that doesn't pull JUCE:

```bash
cmake -S . -B build-tests -DSOUNDSPLICE_BUILD_APP=OFF
cmake --build build-tests --parallel
ctest --test-dir build-tests --output-on-failure
```

## CI and releases

[`.github/workflows/ci.yml`](.github/workflows/ci.yml) builds and tests a Release build on
Windows (x64), Linux (x64) and macOS (Apple Silicon) for every push to `dev`/`main` and every pull
request, and uploads a package per platform as a run artifact: for Windows an installer
(`-setup.exe`) and a `.zip`, a `.tar.gz` for Linux and a `.dmg` for macOS, each with the app and
`soundsplice-cli`.

The Windows installer puts SoundSplice in Program Files with a Start Menu entry and a desktop
shortcut, and makes `.splice` project files open in it. To build it locally you need the
[WiX Toolset v3](https://github.com/wixtoolset/wix3/releases) on `PATH`:

```powershell
cmake --build build --config Release --parallel
cpack --config build/CPackConfig.cmake -C Release -B build
powershell -File scripts/build-msi-bundle.ps1 -BuildDir build
```

That leaves `SoundSplice-<version>-win64.msi` and the `.exe` wrapped around it (the one to ship,
since only an `.exe` can carry the installer's icon) in `build/`. See
[`cmake/Packaging.cmake`](cmake/Packaging.cmake).

To cut a release, set `project(VERSION)` in `CMakeLists.txt`, commit, and push a matching tag
beginning with `v`. A tag that doesn't match the version fails the build straight away, since
that version is what the app reports. The same build runs, then a GitHub Release for the tag is
created with all three packages and a `SHA256SUMS.txt` attached. A tag with a hyphen, like
`v0.2.0-beta1` (matching `0.2.0`), is marked as a pre-release.

```bash
git tag v0.1.0
git push origin v0.1.0
```

Builds use Ninja and ccache on every platform, so a push rebuilds only what it changed. Docs-only
changes don't trigger a build.

The macOS app is ad-hoc signed, not notarized, so the first launch needs right-click > Open.
The Windows `.zip` needs the Microsoft Visual C++ 2015–2022 redistributable, which most machines
already have; the installer carries it. The Linux build is made on Ubuntu 22.04, so it runs on distributions with glibc
2.35 or later, and needs ALSA, FreeType, Fontconfig and the X11 libraries installed.

## Troubleshooting

**macOS: `error: Please upgrade to Xcode 15.1 or higher`.** JUCE refuses to build with the
Xcode 15.0 toolchain because of a known linker bug in that exact release. Check your active
toolchain with `clang --version`; if it reports `clang-1500.0.x` you're on 15.0. Fix it by
pointing the build at any newer toolchain — in order of preference:

1. Upgrade `Xcode.app` (or select a newer one) — best for a project you'll ship.
2. If you already have newer **Command Line Tools** installed (check with
   `pkgutil --pkg-info=com.apple.pkg.CLTools_Executables`), use them:
   ```bash
   # one-off, per shell:
   export DEVELOPER_DIR=/Library/Developer/CommandLineTools
   # or make it the default (affects the whole machine):
   sudo xcode-select --switch /Library/Developer/CommandLineTools
   ```
   Re-run CMake from a **fresh** build directory afterwards so it re-detects the compiler.

**Windows: the build fails to write `SoundSplice.exe`.** The app is still running. Close it
and build again.

## Layout

```
src/rt/     Lock-free real-time primitives (no JUCE dependency)
src/engine/ Headless audio engine: transport, tracks, effects, export, recording
src/model/  Project document: Song, Track, Clip, undo history, save/load (no JUCE)
src/app/    Application shell and UI panes
tools/      soundsplice-cli — convert, analyze, apply a macro, render a project;
            soundsplice_bounce — headless offline render and audio smoke test
tests/      Unit tests (rt, engine, model, app) and GUI tests
docs/       PLAN.md — the original Looper-Audio build plan, for reference
cmake/      CPM bootstrap, the LAME, codec, Lua, RNNoise and whisper.cpp builds, and
            ONNX Runtime's prebuilt library
```

## License

MIT — see [`LICENSE`](LICENSE).
