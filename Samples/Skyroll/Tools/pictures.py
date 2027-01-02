"""Paints the skies (.hdr) and the pictures of the user interface."""

import math
import random

import numpy
from PIL import Image, ImageDraw


def fbm(x, y, z, seed, octaves=5):
	"""Value noise over arrays of places."""
	table = numpy.random.default_rng(seed).random((32, 32, 32))
	total, size, reach = 0.0, 1.0, 0.0
	for _ in range(octaves):
		cells = [numpy.floor(v).astype(int) for v in (x, y, z)]
		parts = [v - c for v, c in zip((x, y, z), cells)]
		parts = [p * p * (3 - 2 * p) for p in parts]
		value = 0.0
		for i in (0, 1):
			for j in (0, 1):
				for k in (0, 1):
					weight = (parts[0] if i else 1 - parts[0]) * (parts[1] if j else 1 - parts[1]) * (parts[2] if k else 1 - parts[2])
					value = value + weight * table[(cells[0] + i) % 32, (cells[1] + j) % 32, (cells[2] + k) % 32]
		total, reach = total + value * size, reach + size
		size *= 0.5
		x, y, z = x * 2.03 + 5.1, y * 2.03 + 1.7, z * 2.03 + 9.2
	return total / reach


def color(text):
	channels = numpy.array([int(text[i:i + 2], 16) / 255 for i in (0, 2, 4)])
	return numpy.where(channels <= 0.04045, channels / 12.92, ((channels + 0.055) / 1.055) ** 2.4)


def sky(path, zenith, middle, horizon, below, clouds=None, cover=0.55, stars=0, glow=None, size=(1024, 512)):
	width, height = size
	v, u = numpy.mgrid[0:height, 0:width]
	theta = (v + 0.5) / height * math.pi
	phi = (u + 0.5) / width * 2 * math.pi
	x, y, z = numpy.sin(theta) * numpy.cos(phi), numpy.cos(theta), numpy.sin(theta) * numpy.sin(phi)
	up = numpy.clip(y, 0, 1)[..., None]
	mix = lambda a, b, t: a + (b - a) * t
	picture = mix(mix(color(horizon), color(middle), numpy.clip(up / 0.28, 0, 1) ** 0.8), color(zenith), numpy.clip((up - 0.2) / 0.8, 0, 1) ** 0.7)
	picture = numpy.where(y[..., None] < 0, mix(color(horizon), color(below), numpy.clip(-y[..., None] / 0.25, 0, 1)), picture)
	if clouds:
		# Clouds lie on a flat layer, so they get smaller towards the horizon.
		far = numpy.maximum(numpy.abs(y), 0.02) + 0.12
		amount = fbm(x / far * 1.3 + 40, z / far * 1.3 + 40, y * 0 + 3.5, 11, 6)
		amount = numpy.clip((amount - cover) / 0.16, 0, 1) * numpy.clip(y / 0.12, 0, 1)
		shade = fbm(x / far * 1.3 + 40.25, z / far * 1.3 + 40.1, y * 0 + 3.5, 11, 4)
		tone = mix(color(clouds[0]), color(clouds[1]), numpy.clip((shade - 0.35) * 2.4, 0, 1)[..., None]) * 1.15
		picture = mix(picture, tone, (amount * 0.92)[..., None])
	if glow:
		# Bands of light over the night.
		band = fbm(x * 2.2 + 20, y * 5 + 20, z * 2.2 + 20, 4, 5)
		for name, center in zip(glow, (0.44, 0.58)):
			picture = picture + color(name) * (numpy.exp(-((band - center) / 0.05) ** 2) * numpy.clip(y * 2.2 + 0.1, 0, 1) * numpy.clip(1.1 - y, 0, 1) * 0.5)[..., None]
	dice = random.Random(3)
	for _ in range(stars):
		row = int(math.acos(dice.uniform(0.03, 1)) / math.pi * height)
		picture[row, dice.randrange(width)] += dice.uniform(0.15, 1) ** 3 * 5
	write_hdr(path, picture)


def write_hdr(path, picture):
	"""Radiance RGBE, run-length encoded."""
	height, width, _ = picture.shape
	peak = numpy.maximum(picture.max(axis=2), 1e-9)
	mantissa, exponent = numpy.frexp(peak)
	pixels = numpy.zeros((height, width, 4), numpy.uint8)
	pixels[..., :3] = numpy.clip(picture * (mantissa * 256 / peak)[..., None], 0, 255)
	pixels[..., 3] = numpy.clip(exponent + 128, 0, 255)
	data = bytearray(f"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {height} +X {width}\n".encode())
	for row in pixels:
		data += bytes((2, 2, width >> 8, width & 255))
		for channel in range(4):
			values = row[:, channel].tolist()
			i = 0
			while i < width:
				run = 1
				while i + run < width and run < 127 and values[i + run] == values[i]:
					run += 1
				if run > 2:
					data += bytes((128 + run, values[i]))
					i += run
				else:
					begin = i
					while i < width and i - begin < 128 and not (i + 2 < width and values[i] == values[i + 1] == values[i + 2]):
						i += 1
					data += bytes((i - begin,)) + bytes(values[begin:i])
	path.parent.mkdir(parents=True, exist_ok=True)
	path.write_bytes(data)


def skies(folder):
	sky(folder / "Day.hdr", "1668d8", "4fb0f2", "cdeefb", "2f9fd0", ("b9d6ef", "ffffff"), 0.52)
	sky(folder / "Candy.hdr", "8a7bf0", "f7a8dc", "ffe6cf", "f9b8d8", ("ffc4e2", "fffaf2"), 0.5)
	sky(folder / "Night.hdr", "070822", "1a1250", "5a1f78", "0c0a26", stars=1600, size=(2048, 1024), glow=("1a66ff", "d020c0"))


# --- User interface ------------------------------------------------------------------------------------------------------

def draw(path, size, paint, scale=4):
	"""Paints at four times the size and scales down, for smooth edges. All white: the components tint it."""
	picture = Image.new("L", (size[0] * scale, size[1] * scale), 0)
	paint(ImageDraw.Draw(picture), scale)
	alpha = picture.resize(size, Image.LANCZOS)
	result = Image.new("RGBA", size, (255, 255, 255, 0))
	result.putalpha(alpha)
	path.parent.mkdir(parents=True, exist_ok=True)
	result.save(path, optimize=True)


def star_outline(center, radius, inner=0.5):
	return [(center + math.sin(math.pi * i / 5) * radius * (1 if i % 2 == 0 else inner), center - math.cos(math.pi * i / 5) * radius * (1 if i % 2 == 0 else inner)) for i in range(10)]


def interface(folder):
	draw(folder / "Panel.png", (96, 96), lambda d, s: d.rounded_rectangle([0, 0, 96 * s - 1, 96 * s - 1], 30 * s, fill=255))
	draw(folder / "Pill.png", (64, 64), lambda d, s: d.ellipse([0, 0, 64 * s - 1, 64 * s - 1], fill=255))

	def star(d, s):
		points = star_outline(64 * s, 56 * s)
		d.polygon(points, fill=255)
		d.line(points + points[:2], fill=255, width=10 * s, joint="curve")
	draw(folder / "Star.png", (128, 128), star)

	def lock(d, s):
		d.arc([38 * s, 14 * s, 90 * s, 80 * s], 180, 360, fill=255, width=12 * s)
		d.rectangle([38 * s, 46 * s, 50 * s - 1, 64 * s], fill=255)
		d.rectangle([78 * s + 1, 46 * s, 90 * s, 64 * s], fill=255)
		d.rounded_rectangle([24 * s, 58 * s, 104 * s, 116 * s], 12 * s, fill=255)
		d.ellipse([56 * s, 74 * s, 72 * s, 90 * s], fill=0)
		d.rectangle([61 * s, 84 * s, 67 * s, 102 * s], fill=0)
	draw(folder / "Lock.png", (128, 128), lock)

	# The coin keeps its own colors.
	s = 4
	coin = Image.new("RGBA", (128 * s, 128 * s), (255, 190, 30, 0))
	d = ImageDraw.Draw(coin)
	d.ellipse([4 * s, 4 * s, 124 * s, 124 * s], fill=(214, 128, 10, 255))
	d.ellipse([8 * s, 6 * s, 120 * s, 118 * s], fill=(255, 196, 36, 255))
	d.ellipse([20 * s, 18 * s, 108 * s, 106 * s], fill=(240, 160, 20, 255))
	d.polygon([(x, y - 1 * s) for x, y in star_outline(64 * s, 38 * s)], fill=(255, 226, 110, 255))
	coin.resize((128, 128), Image.LANCZOS).save(folder / "Coin.png", optimize=True)
