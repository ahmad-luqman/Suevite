"""The levels: their tracks, what stands on them, and the worlds they belong to."""

import math

from course import Course

WORLDS = {
	"Coast": {
		"Title": "Coral Coast", "Sky": "Day", "Music": "Coast",
		"Sun": {"Rotation": [-48, 35, 0], "Color": [1.0, 0.95, 0.85], "Intensity": 3.4}, "SkyLight": 0.85,
		"Fog": {"Color": [0.62, 0.84, 0.95], "Density": 0.0012, "Height": -20, "HeightFalloff": 0.02, "StartDistance": 90, "MaxOpacity": 0.6, "SkyAmount": 0.0},
		"Post": {"Exposure": 1.0, "BloomThreshold": 1.4, "BloomIntensity": 0.06},
		"Deck": {"Style": 0, "ColorA": [0.90, 0.12, 0.05, 1], "ColorB": [1.0, 0.27, 0.13, 1], "LineColor": [1, 0.95, 0.85, 1]},
		"Rail": {"ColorA": [0.0, 0.42, 0.75, 1], "ColorB": [0.95, 0.95, 0.95, 1], "Length": 6.0, "Share": 0.2},
		"Body": {"AlbedoColor": [0.03, 0.12, 0.42, 1], "Roughness": 0.45},
	},
}


class Level:
	"""A track under construction with the things on it. Places are meters along the track, sides meters to the right."""

	def __init__(self, name, title, world, par, cruise=15.0, seed=1, width=8.0):
		self.name, self.title, self.world, self.par, self.cruise, self.seed = name, title, world, par, cruise, seed
		self.course = Course(width)
		self.things, self.checkpoints = [], []

	@property
	def here(self): return self.course.length

	def straight(self, *args, **options):
		self.course.straight(*args, **options)
		return self

	def curve(self, *args, **options):
		self.course.curve(*args, **options)
		return self

	def gap(self, length, drop=1.0):
		begin = self.here
		self.course.gap(length, drop)
		# Coins over the gap, where a jump from its edge leads.
		for i in range(4):
			share = (i + 0.7) / 4.4
			self.things.append(("Coin", begin + 10 + length * share, 0.0, {"Height": 1.2 + 6.4 * share * (1 - share)}))
		return self

	def leap(self, length, drop=1.5, lift=13.0):
		"""A gap too wide for a jump, with a jump pad at its edge."""
		self.straight(8)
		self.put("JumpPad", 2.0, Lift=lift)
		begin = self.here
		self.course.piece(length, 0.0, -math.degrees(math.atan(drop / length)), rails=False, deck=False)
		for i in range(5):
			share = (i + 0.6) / 5.2
			self.things.append(("Coin", begin + length * share, 0.0, {"Height": 1.6 + 11.5 * share * (1 - share)}))
		self.course.straight(16, -2)
		return self

	def put(self, kind, back=0.0, side=0.0, **options):
		"""Puts something `back` meters before the end of the track so far."""
		self.things.append((kind, self.here - back, side, options))
		return self

	def coins(self, count, back, side=0.0, to=None, spacing=2.5):
		"""A row of coins, from one side to another."""
		for i in range(count):
			share = i / max(1, count - 1)
			self.put("Coin", back - i * spacing, side + ((to if to is not None else side) - side) * share)
		return self

	def checkpoint(self, back=0.0):
		self.checkpoints.append(self.here - back)
		return self

	def finish(self):
		self.end = self.here + 6
		self.course.straight(34)
		self.course.build()
		return self


def coral_coast():
	"""Teaches one thing after another: steering, jumping, pads, crates, then what moves."""
	level = Level("CoralCoast", "Coral Coast", "Coast", 58.0)
	level.straight(46).coins(5, 22)
	level.curve(60, 42, -3).coins(6, 30, -1.5, 1.5)
	level.straight(20, -3)
	level.curve(-95, 38, -2).coins(8, 44, 1.5, -2)
	level.straight(36).put("Crates", 12, Columns=3, Rows=2).coins(4, 26)
	level.checkpoint()
	level.straight(26).put("BoostPad", 16)
	level.curve(80, 46, 4).coins(6, 40, 2)
	level.straight(22)
	level.gap(8)
	level.straight(16)
	level.checkpoint()
	level.curve(-70, 40, -5).coins(6, 34, -2)
	level.straight(44).put("Mover", 24, Phase=0.1).coins(4, 12)
	level.curve(120, 36, -3).coins(8, 56, 0, 2)
	level.straight(30).put("Bumper", 16, -1.8).put("Bumper", 8, 1.8).coins(3, 18, 1.8)
	level.checkpoint()
	level.straight(40, 3).put("Hammer", 18).coins(4, 34)
	level.curve(-90, 44).coins(7, 48, -2, 2)
	level.straight(26)
	level.leap(14, 2)
	level.straight(20)
	return level.finish()


LEVELS = [coral_coast]
