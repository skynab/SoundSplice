# Changelog

What changed in each version of SoundSplice. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the versions
[Semantic Versioning](https://semver.org/). When a version is tagged, CI posts its section here as the
GitHub Release's notes, so write it for the people downloading it, with links in full.

## [Unreleased]

### Removed

- **The Windows `.zip`**, to run SoundSplice without installing it, isn't built for now. The installer
  is the Windows download.

## [0.9.0] - 2026-12-26

Packages for Windows (x64; an installer and a `.zip`), macOS 12 or later (Apple Silicon) and Linux (x64;
a `.tar.gz`). They aren't code-signed yet, so the first launch asks once: on Windows, SmartScreen's
*More info* > *Run anyway*; on macOS 15 or later, open it once, then System Settings > Privacy &
Security > *Open Anyway* (on macOS 12 to 14, right-click the app > *Open*). The
[README](https://github.com/skynab/SoundSplice#download) has the details.

### Added

- **CLAP plugins**, alongside VST3, AU and LV2: scanned crash-safely by the plugin manager, used as
  effects on a track, a clip or the master, automated, saved with the project, and shown in their own
  editors. They're found in CLAP's standard folders and in `CLAP_PATH`.
- **Tracks of their own channel count**: a track's settings menu > Channels makes it mono, stereo or any
  of the mix formats instead of as wide as the mix. Its clips, effects and plugins run at that width, it
  reaches the mix speaker by speaker, and a stem of it is exported as wide as it is.
- **ADM objects in BW64**: Export Audio > Tracks panned around > *As ADM objects after the mix (BW64)*
  writes each track panned around a surround or ambisonic mix as an ADM object after the bed, its
  movement kept, instead of panning it into the bed. Importing such a file into the Multitrack puts the bed
  on one track and each object on a track of its own, panned where it is and automated as it moves.
- **Reading a BW64's ADM XML**: channels that aren't one of ITU-R BS.2094's common definitions are
  followed through the file's `axml` to the speaker, ambisonic component or object they carry.
- **A measured head for headphones**: Listen on Headphones now hears a surround or ambisonic mix through
  MIT's KEMAR dummy-head measurements, for a better sense of height and of in front and behind.
- **M4A export on Linux**, by VisualOn's AAC encoder (Apache-2.0). Windows and macOS still use the
  system's own encoder.
- **Crash reports**: if SoundSplice crashes, a report of what happened and where is saved beside its
  settings, with a minidump for a debugger on Windows. The next launch says so and offers to show it or
  report the problem, and Help > Crash Reports finds them later. Nothing is sent anywhere. Each release's
  Windows debug symbols are attached to it, so its reports and minidumps can be read.
- **A Help menu**: Release Notes, Report a Problem, Crash Reports, Check for Updates and About SoundSplice. Check for
  Updates asks GitHub whether there's a newer release only when you choose it; nothing is checked on its
  own. On Linux it opens the latest release's page instead.
- **Close Gaps** (Edit menu): the empty time between clips is taken out, so each follows the one
  before it, on the selected tracks or within the time selection. Clips keep their order, and
  overlapping clips keep their overlap
  ([#4](https://github.com/skynab/SoundSplice/issues/4)).
- **Several clips selected at once**: Ctrl-click (Cmd on a Mac) a clip in the Multitrack to add it
  to the selection, or to take it out again. Dragging any of them moves them all, along the
  timeline and across tracks; Delete Clip and the nudge keys work on all of them, each as one undo
  step ([#4](https://github.com/skynab/SoundSplice/issues/4)).
- **Third-Party Licences** (Help menu, and a button in About SoundSplice): every library and data set
  SoundSplice is built with, its version, its licence and what SoundSplice uses it for, with the licence
  in full.

### Changed

- **A warped clip follows every tempo change it spans**, ramps included, not only the tempo where it
  starts.
- **Headphone listening defaults to the measured head.** Preferences > Devices > Headphones > *A modelled
  head (Brown and Duda's)* gives the earlier sound back.

### Fixed

- **A clip being dragged is drawn where it will land.** Moved, its fades now go with it instead of
  staying where it was; trimmed at its right edge, its audio is cut where the edge is instead of
  squeezed into the shorter clip ([#4](https://github.com/skynab/SoundSplice/issues/4)).
- **The downloads carry the licences of what SoundSplice is built with**, as `THIRD-PARTY-NOTICES.txt`
  beside the program. Until now only SoundSplice's own and ONNX Runtime's came with it. About SoundSplice
  and the README now say which licence the program comes under: its own code is MIT, and the program as
  distributed is under the AGPLv3, which it uses JUCE under.

### Security

- The build's CPM.cmake bootstrap script is checked against the SHA-256 its release publishes on every
  configure, and the configure stops if it doesn't match.

## [0.8.0] - 2026-12-20

The first release: an audio editor with a *Waveform* workspace for one file at a time and a *Multitrack*
one for arranging and mixing, with spectral editing, repair, effects and plugins, surround and ambisonic
mixing, recording, speech tools and export to most formats. The
[README](https://github.com/skynab/SoundSplice#features) lists what it does.

Packages for Windows (x64; an installer and a `.zip`), macOS (Apple Silicon) and Linux (x64; a
`.tar.gz`). Not yet code-signed: Windows SmartScreen may warn on the installer, and the macOS app is
ad-hoc signed, so its first launch needs right-click > Open (on macOS 15 or later, System Settings >
Privacy & Security > Open Anyway).

[Unreleased]: https://github.com/skynab/SoundSplice/compare/v0.9.0...dev
[0.9.0]: https://github.com/skynab/SoundSplice/releases/tag/v0.9.0
[0.8.0]: https://github.com/skynab/SoundSplice/releases/tag/v0.8.0
