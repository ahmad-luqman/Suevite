#!/usr/bin/env python3
# /// script
# requires-python = ">=3.10"
# dependencies = ["pillow"]
# ///
"""Renders the game's icon, Assets/Textures/Icon.png: the ball on the coast's track, from the title screen's scene.

  uv run Tools/make_icon.py <suevite>      (needs a GPU; <suevite> is the CLI, such as ../../build/bin/suevite)

The render differs a little between GPUs, so the icon is committed and made again only to change it."""

import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image, ImageDraw

PROJECT = Path(__file__).resolve().parent.parent
SIZE = 1024

with tempfile.TemporaryDirectory() as folder:
	shot, batch = Path(folder) / "shot.png", Path(folder) / "batch.json"
	hide = "for _, name in ipairs({ 'Status', 'MainPanel' }) do Scene.FindEntityByName(name):SetComponent('UIRect', { Visible = false }) end"
	batch.write_text(json.dumps([{"command": command, "params": params} for command, params in (
		("scene.open", {"path": "Assets/Scenes/Title.bscene"}),
		("component.set", {"entity": "Camera", "component": "Transform", "data": {"Translation": [-0.15, 1.15, 0.2], "Rotation": [-13, -4, 0]}}),
		("component.set", {"entity": "Camera", "component": "Camera", "data": {"FOV": 38}}),
		("play.start", {}),
		("lua.exec", {"code": hide}),
		("play.step", {"frames": 30}),
		("render.screenshot", {"path": str(shot), "width": SIZE, "height": SIZE}),
	)]))
	# With a saved game of its own, so that the ball is the first one, whoever runs this.
	environment = {**os.environ, "SUEVITE_USER_DATA_DIR": folder}
	subprocess.run([sys.argv[1], "--project", str(PROJECT), "--no-save", "batch", str(batch)], check=True, stdout=subprocess.DEVNULL, env=environment)
	picture = Image.open(shot).convert("RGB")

# A rounded plate with a margin, as desktop icons have, drawn large and scaled down for smooth edges.
margin, radius, rim = 84, 190, 14
mask, inner = Image.new("L", (SIZE * 4, SIZE * 4)), Image.new("L", (SIZE * 4, SIZE * 4))
for image, edge in ((mask, margin), (inner, margin + rim)):
	ImageDraw.Draw(image).rounded_rectangle([edge * 4, edge * 4, (SIZE - edge) * 4, (SIZE - edge) * 4], (radius - edge + margin) * 4, fill=255)
mask, inner = (image.resize((SIZE, SIZE), Image.LANCZOS) for image in (mask, inner))
plate = SIZE - 2 * margin
icon, scene = Image.new("RGB", (SIZE, SIZE), (255, 205, 60)), Image.new("RGB", (SIZE, SIZE))
scene.paste(picture.resize((plate, plate), Image.LANCZOS), (margin, margin))
icon.paste(scene, mask=inner)
icon.putalpha(mask)
icon.resize((512, 512), Image.LANCZOS).save(PROJECT / "Assets/Textures/Icon.png", optimize=True)
