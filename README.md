# SoundSplice

A cross-platform **audio editor** written in C++, in the spirit of Audacity: record, import,
edit and process audio on a multi-track timeline, then export the result.

![SoundSplice's Multitrack workspace playing a podcast episode: five coloured tracks with clip fades and a music bed dipping under the voices, the mixer, the host's EQ curve and live loudness meters](docs/images/multitrack.png)

> SoundSplice started from Looper-Audio, a loop-centric DAW, and has been stripped down to a
> focused audio editor: its MIDI, synth and Session view are gone. Looper-Audio's `.looper`
> project files are not read; [`docs/PLAN.md`](docs/PLAN.md) is its original build plan, kept for reference.

## Download

SoundSplice is free. The [latest release](https://github.com/skynab/SoundSplice/releases/latest) has
a package for each system, with `SHA256SUMS.txt` to check a download against:

| System | Package | Needs |
|---|---|---|
| Windows, x64 | `SoundSplice-v<version>-windows-x64-setup.exe`, an installer; or the `.zip`, to run without installing | The `.zip` needs the [Microsoft Visual C++ 2015–2022 redistributable](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist), which most machines already have; the installer carries it |
| macOS 12 or later, Apple Silicon | `SoundSplice-v<version>-macos-arm64.dmg`: open it and drag SoundSplice to Applications | — |
| Linux, x64 | `SoundSplice-v<version>-linux-x64.tar.gz`: unpack it and run `SoundSplice` in its folder | glibc 2.35 or later (Ubuntu 22.04 and later, or a distribution as recent), with ALSA, FreeType, Fontconfig and the X11 libraries installed |

Each package also has `soundsplice-cli`, the [command line](#command-line) tool.

**The first launch.** The packages aren't code-signed yet, so Windows and macOS ask once before they
run SoundSplice:

- **Windows**: if SmartScreen says it protected your PC, click *More info*, then *Run anyway*.
- **macOS 15 or later**: open SoundSplice once and close the message that it couldn't be checked.
  Then, in System Settings > Privacy & Security, click *Open Anyway* beside SoundSplice and confirm.
- **macOS 12 to 14**: right-click SoundSplice in Applications, choose *Open*, then *Open* again.

After that it opens as any other app does. SoundSplice is free software under the AGPLv3; see
[License](#license).

## Features

- **Two workspaces** — *Waveform* edits and plays one file at a time, as Audition does, and saves
  it back where it came from; *Multitrack* arranges clips on tracks and plays the mix. Panes float
  and dock, with layouts you can save.
- **Tracks** — up to 32 audio and bus tracks, with folders and edit groups. Clips are trimmed,
  split, slipped, faded and crossfaded without touching their files, and Ctrl-click (Cmd on a
  Mac) selects several to move or delete together.
- **Editing** — sample-accurate time selections across tracks, razor areas, ripple delete,
  markers and ranges, snapping (grid, markers, clip edges, zero crossings), join, close gaps,
  duplicate, detach at silences, clip volume curves, redrawing samples, scrubbing, varispeed and looped
  playback. An edit writes only the samples it changed, so long recordings edit quickly and undo
  costs almost nothing; a saved project keeps its audio in a folder beside it.
- **Spectral editing** — spectrogram views (log, linear or mel), box, lasso and harmonic-brush
  selections, spectral delete, gain, EQ and repair, a healing brush, and spectral edits kept on
  the clip.
- **Repair** — noise reduction from a noise print or adaptive, click and crackle removal,
  declipping, hum removal, dereverb, AI speech enhancement (RNNoise), and a Diagnostics pane that
  finds clicks, clipping, silence and DC offset and fixes them. Every repair previews before it's
  applied, with the original and what was removed to compare.
- **Effects** — parametric, graphic and match EQ, filters, compressor, multiband, expander, gate,
  limiter, de-esser and a drawable dynamics curve, delay, echo, reverb and convolution reverb,
  chorus, flanger, phaser, tremolo, wah, ring modulator, vocoder, drive, stereo tools and a channel
  mixer, with presets. They run live on a track, a clip or the master, or offline on a selection;
  VST3, AU, LV2 and CLAP plugins too, with a crash-safe plugin manager.
- **Time and pitch** — speed, pitch (keeping a voice's character), tempo, sliding stretch,
  Paulstretch and pitch correction, by Signalsmith Stretch.
- **Generators** — tone, chirp, noise, DTMF, rhythm track, pluck, and room tone from a room you
  captured.
- **Mixing** — sends, sidechains, automation of any effect or plugin parameter (read, touch,
  latch, write), plugin delay compensation, tempo changes, warped clips, takes with swipe comping,
  and a mastering rack.
- **Surround and ambisonics** — files of more than two channels edited and saved with their
  speakers; Multitrack mixes from quad to 7.1, or first- to third-order AmbiX, with a surround
  panner; binaural listening on headphones; BW64 export with ADM metadata.
- **Recording** — count-in, metronome and monitoring, several inputs to several tracks, punch
  in/out, loop recording into takes, append, sound-activated and timer recording, latency
  compensation, and Keep Recent Input, which saves what you played before you pressed Record.
- **Speech and podcasts** — local transcription (whisper.cpp) to a word-timed transcript; cut the
  audio by deleting words; find filler words and long pauses; captions as SubRip or WebVTT. Stem
  separation (HTDemucs on ONNX Runtime), the Essential Sound pane, loudness matching, auto ducking,
  delivery checks for ACX, Spotify, Apple Podcasts, YouTube and EBU R128, a loudness-matched A/B
  against a reference track, and a video pane to work to picture.
- **Analysis** — spectrum, loudness (LUFS, true peak, LRA) live and over a selection, vectorscope,
  phase correlation and oscilloscope, amplitude statistics, contrast, and finders for clipping,
  silence, beats and pitch.
- **Import** — WAV, RF64, BW64, Wave64, AIFF, CAF, FLAC, Ogg Vorbis, Opus, WavPack, MP3 and raw PCM;
  M4A/AAC and the sound of video files through the system's own decoders on Windows and macOS.
- **Export** — WAV, BW64, Wave64, AIFF, FLAC, WavPack, Ogg Vorbis, Opus, MP3, M4A and CD
  images: a mix, stems, or a file per marker range, with tags, cover art and
  chapters, loudness normalization, noise-shaped dither, render presets, a render queue and an
  HTML render report.
- **Workflow** — macros, Lua scripting, a command palette, your own keyboard shortcuts, Favorites,
  batch processing, project templates, a History pane that keeps undone steps as branches,
  auto-save and crash recovery, crash reports kept on your computer, themes including High Contrast, full keyboard and
  screen-reader operation, and Help > Check for Updates, which asks GitHub only when you choose it.

![Noise reduction sweeping across a noisy interview in the Waveform editor: the hiss and mains hum vanish from the waveform and the spectrogram below it](docs/images/noise-reduction.gif)

Projects are saved as `.splice` files. [`docs/ROADMAP.md`](docs/ROADMAP.md) has the detail on
every feature, and what's still to come; [`CHANGELOG.md`](CHANGELOG.md) what changed in each version.

## Tech stack

- **C++20**, **CMake** (≥ 3.24), dependencies via **CPM.cmake**
- **JUCE 8** for audio I/O, plugin hosting and GUI, and **CLAP**'s headers for a CLAP host of our own
- **LAME** for MP3 export; **libopus/opusfile** and **WavPack** for Opus and WavPack; VisualOn's
  **vo-aacenc** (Apache-2.0) for M4A on Linux, where the system has no AAC encoder
- **Signalsmith Stretch** for time and pitch, **Lua 5.4** for scripting
- **MIT's KEMAR measurements** (Bill Gardner and Keith Martin, MIT Media Lab, 1994) for the ears
  binaural listening hears with
- **whisper.cpp** for transcription, **RNNoise** for speech enhancement, and Microsoft's prebuilt
  **ONNX Runtime** for stem separation (opened at run time; no models are bundled, you pick them in
  Preferences)
- **Catch2 v3** for unit tests
- CI on macOS, Windows and Linux via GitHub Actions

Their licences are under [License](#license).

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
# Configure (first run downloads JUCE, Catch2 and the other libraries via CPM — this takes a while)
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
| `SOUNDSPLICE_STEMS` | stem separation, with ONNX Runtime's prebuilt library (Windows x64, Linux x64 and Apple Silicon; elsewhere the app builds without it) |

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
laid out and wired, and renders audio end to end through the engine and measures it),
`soundsplice_app_tests` (runs the whole app with no window or audio device, and drives its
commands and workflows) and `soundsplice_bounce` (renders a demo offline, fails if it's silent,
and hosts a real plugin if there is one).

The pictures in this README come from a hidden app test, `soundsplice_app_tests "[.marketing]"`,
which renders the app with demo audio of its own; `tools/marketing/encode.py` turns its frames
into GIFs and MP4s.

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

To cut a release, set `project(VERSION)` in `CMakeLists.txt`, rename
[`CHANGELOG.md`](CHANGELOG.md)'s *Unreleased* section to that version and date (`## [0.9.0] -
2027-01-15`), commit, and push a matching tag beginning with `v`. A tag that doesn't match the version fails the build straight away, since
that version is what the app reports. The same build runs, then a GitHub Release for the tag is
created with all three packages and a `SHA256SUMS.txt` attached, and the version's changelog
section as its notes (GitHub's list of merged pull requests if it has none). A tag with a hyphen, like
`v0.2.0-beta1` (matching `0.2.0`), is marked as a pre-release.

```bash
git tag v0.1.0
git push origin v0.1.0
```

A release's Windows build also keeps its debug symbols. `SoundSplice.pdb` and `soundsplice-cli.pdb`,
with the programs they belong to, are attached to the release as `…-windows-x64-symbols.zip`, which
its notes say isn't needed to run SoundSplice. To read a crash report's minidump, unzip it and open
the `.dmp` in Visual Studio or WinDbg with its symbol path set to that folder. The offsets in a
report's text (`SoundSplice + 0x1a2b3c`) resolve against the same `.pdb` (`ln SoundSplice+0x1a2b3c`
in WinDbg). Set `-DSOUNDSPLICE_RELEASE_SYMBOLS=OFF` to build without them.

Builds use Ninja and ccache on every platform, so a push rebuilds only what it changed. Docs-only
changes don't trigger a build.

The packages aren't code-signed yet: the Windows installer is unsigned, and the macOS app is ad-hoc
signed, not notarized, so each system asks once on the first launch. [Download](#download) says what
to click, and what each package needs. The Linux build is made on Ubuntu 22.04, which is why it needs
glibc 2.35 or later.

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
            soundsplice_bounce — headless offline render and audio smoke test;
            marketing/encode.py — GIFs and MP4s from the "[.marketing]" test's frames
tests/      Unit tests (rt, engine, model, app), GUI tests and whole-app tests
docs/       ROADMAP.md — the feature roadmap; PLAN.md — the original Looper-Audio build plan;
            images/ — the screenshots in this README
cmake/      CPM bootstrap, the LAME, codec, Lua, RNNoise and whisper.cpp builds,
            ONNX Runtime's prebuilt library, and the third-party notices
resources/  The app's branding, and licence texts no dependency carries (the AGPLv3)
```

## License

SoundSplice's own code is MIT — see [`LICENSE`](LICENSE). It's built on JUCE 8, which it uses under the
[GNU AGPLv3](https://www.gnu.org/licenses/agpl-3.0.html), so the program as distributed — a download, or a
build of your own — is covered by the AGPLv3 as a whole.

Every library and data set it's built with is listed, with its version and its licence in full, in
**Help > Third-Party Licences** and in `THIRD-PARTY-NOTICES.txt`, which comes with each download.
[`cmake/notices.cmake`](cmake/notices.cmake) writes it from the libraries' own licence files.
