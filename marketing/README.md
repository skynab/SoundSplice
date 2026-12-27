# SoundSplice marketing images

Everything in `out/` is rendered from the real app, headless, by the hidden app test
`[.marketing]` (tests/app_integration/MarketingShots.cpp). The audio in the pictures is
synthesised by that test, so nothing in them belongs to anyone.

| Folder | What's in it |
| --- | --- |
| `out/framed/` | Each still on the brand backdrop with its headline, 3840 x 2560 |
| `out/clean/` | The same without words, for pages that set their own, 3840 x 2400 |
| `out/raw/` | The window alone, as a 2x display draws it, 3200 x 2000 |
| `out/social/og-card.png` | Link preview (Open Graph, X, LinkedIn), 2400 x 1260 |
| `out/web/` | Half-size copies of framed, clean and social (1920 wide; the card at 1200 x 630) |
| `out/animations/` | GIF and MP4 of each animation |
| `out/captions.txt` | Each still's headline and line of explanation |

Stills: 01 Multitrack (playing, meters live), 02 Waveform editor, 03 spectral editing,
04 Diagnostics, 05 noise reduction, 06 command palette.

Animations: multitrack-playback, select-and-normalize, noise-reduction (swept across the
file), command-palette.

## Regenerating

Build `soundsplice_app_tests`, then (PowerShell, from the repository):

```powershell
New-Item -ItemType Directory -Force marketing\out | Out-Null; $env:SOUNDSPLICE_MARKETING = "$PWD\marketing\out"; build\bin\RelWithDebInfo\soundsplice_app_tests.exe "[.marketing]"
```

```powershell
python tools\marketing\encode.py marketing\out
```

The encoder needs `ffmpeg` on PATH; it runs it as a separate program and links nothing.
