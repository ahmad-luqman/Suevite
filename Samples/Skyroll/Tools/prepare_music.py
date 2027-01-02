#!/usr/bin/env python3
"""Encodes the music from Juhani Junkala's "5 Chiptunes (Action)" (CC0; see CREDITS.md) into Assets/Music, as Opus at levels that match.

  python3 Tools/prepare_music.py <folder with the unpacked .wav files>      (needs ffmpeg)"""

import subprocess
import sys
from pathlib import Path

TRACKS = {"Title": "Title Screen", "Coast": "Level 1", "Candy": "Level 2", "Night": "Level 3"}
OUTPUT = Path(__file__).resolve().parent.parent / "Assets" / "Music"

OUTPUT.mkdir(parents=True, exist_ok=True)
for name, title in TRACKS.items():
	source = next(Path(sys.argv[1]).rglob(f"*{title}.wav"))
	subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(source), "-map", "0:a", "-map_metadata", "-1", "-fflags", "+bitexact", "-flags:a", "+bitexact",
		"-af", "loudnorm=I=-16:TP=-1.5", "-ar", "48000", "-c:a", "libopus", "-b:a", "96k", str(OUTPUT / f"{name}.opus")], check=True)
