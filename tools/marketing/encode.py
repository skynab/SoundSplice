"""Finishes what the "[.marketing]" app test writes: GIFs and MP4s from its
frames, and web-sized copies of its stills.

    python encode.py <folder the test wrote into>

    frames/<name>/0000.png ...  ->  animations/<name>.gif, animations/<name>.mp4
    framed/, clean/, social/    ->  web/<same>/ at half size (1920 wide)

A frames folder may hold fps.txt (default 30) and gif-width.txt (default
1200). Needs ffmpeg on PATH; it runs as a separate program and is not
linked into anything.
"""

import shutil
import subprocess
import sys
from pathlib import Path

MP4_MAX_WIDTH = 1920


def run(args):
    print(" ".join(str(a) for a in args[-1:]))
    subprocess.run(args, check=True)


def setting(frames: Path, name: str, default: str) -> str:
    f = frames / name
    return f.read_text().strip() if f.exists() else default


def encode(frames: Path, out: Path):
    fps = setting(frames, "fps.txt", "30")
    gif_width = setting(frames, "gif-width.txt", "1200")
    pattern = str(frames / "%04d.png")
    out.parent.mkdir(parents=True, exist_ok=True)

    # One palette for the whole clip, weighted to what moves; dithered only
    # where it must be, so the flat panes stay flat.
    run([
        "ffmpeg", "-y", "-v", "error", "-framerate", fps, "-i", pattern,
        "-vf",
        f"scale={gif_width}:-1:flags=lanczos,split[a][b];"
        "[a]palettegen=max_colors=256:stats_mode=diff[p];"
        "[b][p]paletteuse=dither=sierra2_4a:diff_mode=rectangle",
        "-loop", "0", str(out.with_suffix(".gif")),
    ])
    run([
        "ffmpeg", "-y", "-v", "error", "-framerate", fps, "-i", pattern,
        "-vf", f"scale='min({MP4_MAX_WIDTH},iw)':-2:flags=lanczos,format=yuv420p",
        "-c:v", "libx264", "-crf", "16", "-preset", "slow", "-tune", "animation",
        "-movflags", "+faststart", str(out.with_suffix(".mp4")),
    ])


def halve(still: Path, out: Path):
    out.parent.mkdir(parents=True, exist_ok=True)
    run([
        "ffmpeg", "-y", "-v", "error", "-i", str(still),
        "-vf", "scale=iw/2:-1:flags=lanczos", str(out),
    ])


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    if shutil.which("ffmpeg") is None:
        sys.exit("ffmpeg isn't on PATH")
    root = Path(sys.argv[1])

    frames_root = root / "frames"
    if frames_root.is_dir():
        for frames in sorted(p for p in frames_root.iterdir() if p.is_dir()):
            if (frames / "0000.png").exists():
                encode(frames, root / "animations" / frames.name)

    for kind in ("framed", "clean", "social"):
        for still in sorted((root / kind).glob("*.png")):
            halve(still, root / "web" / kind / still.name)


if __name__ == "__main__":
    main()
