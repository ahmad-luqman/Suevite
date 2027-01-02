"""The levels: their tracks, what stands on them, and the worlds they belong to."""

import math

from course import Course

WORLDS = {
	"Coast": {
		"Title": "The Coast", "Sky": "Day", "Music": "Coast",
		"Sun": {"Rotation": [-48, 35, 0], "Color": [1.0, 0.95, 0.85], "Intensity": 3.4}, "SkyLight": 0.85,
		"Fog": {"Color": [0.62, 0.84, 0.95], "Density": 0.0012, "Height": -20, "HeightFalloff": 0.02, "StartDistance": 90, "MaxOpacity": 0.6, "SkyAmount": 0.0},
		"Post": {"Exposure": 1.0, "BloomThreshold": 1.4, "BloomIntensity": 0.06},
		"Deck": {"Style": 0, "ColorA": [0.90, 0.12, 0.05, 1], "ColorB": [1.0, 0.27, 0.13, 1], "LineColor": [1, 0.95, 0.85, 1]},
		"Rail": {"ColorA": [0.0, 0.42, 0.75, 1], "ColorB": [0.95, 0.95, 0.95, 1], "Length": 6.0, "Share": 0.2},
		"Body": {"AlbedoColor": [0.03, 0.12, 0.42, 1], "Roughness": 0.45},
	},
	"Candy": {
		"Title": "Sugar Skies", "Sky": "Candy", "Music": "Candy",
		"Sun": {"Rotation": [-42, -30, 0], "Color": [1.0, 0.9, 0.8], "Intensity": 3.0}, "SkyLight": 0.8,
		"Fog": {"Color": [1.0, 0.72, 0.85], "Density": 0.0014, "Height": -30, "HeightFalloff": 0.015, "StartDistance": 90, "MaxOpacity": 0.6, "SkyAmount": 0.0},
		"Post": {"Exposure": 1.05, "BloomThreshold": 1.4, "BloomIntensity": 0.06},
		"Deck": {"Style": 1, "ColorA": [0.86, 0.06, 0.13, 1], "ColorB": [1.0, 0.86, 0.66, 1], "LineColor": [1, 0.95, 0.9, 1]},
		"Rail": {"ColorA": [1.0, 0.9, 0.85, 1], "ColorB": [0.9, 0.05, 0.25, 1], "Length": 2.4, "Share": 0.5, "Twist": 1.0},
		"Body": {"AlbedoColor": [0.62, 0.27, 0.09, 1], "Roughness": 0.5},
	},
	"Night": {
		"Title": "Night Circuit", "Sky": "Night", "Music": "Night",
		"Sun": {"Rotation": [-50, 60, 0], "Color": [0.6, 0.68, 1.0], "Intensity": 1.5}, "SkyLight": 1.5,
		"Fog": {"Color": [0.16, 0.06, 0.3], "Density": 0.004, "Height": -40, "HeightFalloff": 0.03, "StartDistance": 70, "MaxOpacity": 0.85, "SkyAmount": 0.0},
		"Post": {"Exposure": 1.1, "BloomThreshold": 1.0, "BloomIntensity": 0.14},
		"Deck": {"Style": 2, "ColorA": [0.02, 0.025, 0.07, 1], "ColorB": [0.1, 0.5, 1.0, 1], "LineColor": [0.1, 0.9, 1.0, 1], "Glow": 1.6},
		"Rail": {"ColorA": [1.0, 0.05, 0.5, 1], "ColorB": [0.15, 0.02, 0.1, 1], "Length": 4.0, "Share": 0.18, "Glow": 1.3},
		"Body": {"AlbedoColor": [0.03, 0.03, 0.09, 1], "Roughness": 0.35, "Metallic": 0.4},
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
		if length > self.cruise * 0.85:
			raise SystemExit(f"{self.name}: a jump does not reach across {length} m")
		begin = self.here
		self.course.gap(length, drop)
		# Coins over the gap, where a jump from its edge leads.
		for i in range(4):
			share = (i + 0.7) / 4.4
			self.things.append(("Coin", begin + 10 + length * share, 0.0, {"Height": 1.1 + 5.0 * share * (1 - share)}))
		return self

	def leap(self, length, drop=1.5):
		"""A gap too wide for a jump, with a jump pad at its edge that throws the ball just across (gravity is 20)."""
		flight = (length + 6.5) / self.cruise
		lift = round(10 * flight - drop / flight, 2)
		self.straight(8)
		self.put("JumpPad", 2.0, Lift=lift)
		begin = self.here
		self.course.piece(length, 0.0, -math.degrees(math.atan(drop / length)), rails=False, deck=False)
		for i in range(5):
			share = (i + 0.6) / 5.2
			time = (length * share + 2.5) / self.cruise
			self.things.append(("Coin", begin + length * share, 0.0, {"Height": round(0.5 + lift * time - 10 * time * time + drop * share, 2)}))
		self.course.straight(22, -2)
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


def palm_slalom():
	"""One curve into the next, with things to slip past in between."""
	level = Level("PalmSlalom", "Palm Slalom", "Coast", 60.0, seed=7)
	level.straight(36).coins(4, 16)
	for turn, side in ((70, 1), (-110, -1), (110, 1), (-80, -1)):
		level.curve(turn, 34, -2).coins(6, 34, side * -2, side * 2)
		level.straight(14)
	level.straight(24).put("Bumper", 26, 0).put("Bumper", 14, -2.4).put("Bumper", 14, 2.4).coins(3, 20, 2, 0)
	level.checkpoint()
	level.curve(-100, 32, 3).coins(7, 46, 2, -2)
	level.straight(40).put("Mover", 30).put("Mover", 16, Phase=0.5).coins(4, 11)
	level.curve(130, 34, -4).coins(8, 62, -1, 2)
	level.checkpoint()
	level.straight(30).put("BoostPad", 24)
	level.gap(11)
	level.curve(-90, 38).coins(7, 48, 1, -2)
	level.straight(34).put("Crates", 22, -2, Columns=3, Rows=3).put("Crates", 10, 2, Columns=3, Rows=3)
	level.checkpoint()
	level.curve(-60, 40, -4).curve(100, 32, -3).coins(8, 50, -2, 2)
	level.straight(30).put("Mover", 14, Period=2.6).coins(3, 8)
	return level.finish()


def cliffhanger():
	"""The rails end, the track gets narrow, and hammers come into it."""
	level = Level("Cliffhanger", "Cliffhanger", "Coast", 54.0, seed=11)
	level.straight(40, 3).coins(4, 20)
	level.gap(8)
	level.curve(80, 40).coins(7, 44, -1.5, 1.5)
	level.straight(20)
	level.straight(36, width=5.5, rails=False).coins(6, 26)
	level.straight(16)
	level.checkpoint()
	level.straight(44).put("Hammer", 30).put("Hammer", 12, Phase=0.35).coins(4, 24)
	level.curve(-130, 36, -4).coins(9, 66, 0, -2)
	level.straight(20)
	level.leap(15, 2)
	level.straight(10)
	level.checkpoint()
	level.curve(70, 40, rails=False).coins(6, 36, 1)
	level.curve(-70, 40, rails=False).coins(6, 36, -1)
	level.straight(40, 2).put("Hammer", 24, Period=2.2).put("Bumper", 10)
	level.checkpoint()
	level.curve(110, 34, -5).coins(8, 54, 0, 2)
	level.straight(24)
	level.gap(9)
	level.gap(9)
	level.straight(20, width=5.5, rails=False).coins(4, 16)
	return level.finish()


def sugar_rush():
	"""Fast: one boost after another, and the first bar to jump over."""
	level = Level("SugarRush", "Sugar Rush", "Candy", 53.0, seed=3)
	level.straight(44).put("BoostPad", 24).coins(5, 18)
	level.curve(-70, 52, -2).coins(8, 54, 2, -2)
	level.straight(40).put("Spinner", 14).coins(3, 30)
	level.curve(100, 44, 3).coins(7, 54, -2, 1)
	level.checkpoint()
	level.straight(46).put("BoostPad", 34, -2).put("BoostPad", 14, 2).coins(6, 30, -2, 2)
	level.curve(80, 60, -4).coins(8, 64, 0, 2)
	level.straight(30)
	level.gap(12)
	level.straight(30).put("Crates", 14, Columns=5, Rows=3)
	level.checkpoint()
	level.curve(-140, 42, 3).coins(10, 84, -1, -2)
	level.straight(44).put("Spinner", 24, Turns=-0.4).coins(4, 12)
	level.curve(-60, 50, -4).coins(6, 40, 0, -2)
	level.straight(36).put("BoostPad", 26)
	level.leap(22, 3)
	return level.finish()


def lollipop_lane():
	"""Blocks, bars and bumpers, closer together."""
	level = Level("LollipopLane", "Lollipop Lane", "Candy", 49.0, seed=5)
	level.straight(40).coins(4, 20)
	level.curve(50, 40).coins(5, 28, 0, 1.5)
	level.straight(56).put("Mover", 44).put("Mover", 30, Phase=0.3).put("Mover", 16, Phase=0.6).coins(4, 11)
	level.curve(-120, 34, -3).coins(8, 62, 1, -2)
	level.checkpoint()
	level.straight(40).put("Spinner", 16).coins(3, 34)
	level.curve(90, 36, 3).coins(6, 44, -1.5, 1.5)
	level.straight(40).put("Bumper", 32, -1.6).put("Bumper", 32, 1.6).put("Bumper", 20).put("Bumper", 8, -2).put("Bumper", 8, 2).coins(3, 16, 2.4)
	level.checkpoint()
	level.straight(30, width=5.0, rails=False).coins(6, 24)
	level.curve(-90, 38, width=6.0, rails=False).coins(7, 48, -0.5)
	level.straight(24)
	level.gap(10)
	level.checkpoint()
	level.straight(30).put("Crates", 14, 0, Columns=6, Rows=2)
	level.curve(110, 34, -4).coins(8, 54, 1, 2)
	level.straight(46).put("Spinner", 30, Turns=0.5).put("Mover", 10, Period=2.4).coins(3, 22)
	return level.finish()


def donut_drop():
	"""Down a spiral, and over what is left of the track below it."""
	level = Level("DonutDrop", "Donut Drop", "Candy", 67.0, seed=9)
	level.straight(40, 5).coins(4, 20)
	level.curve(540, 30, -4.5)
	for i in range(5):
		level.coins(6, 262 - i * 50, -2 + i, 2 - i)
	level.straight(30)
	level.checkpoint()
	level.leap(18, 3)
	level.leap(18, 3)
	level.straight(20)
	level.checkpoint()
	level.curve(-120, 38).coins(8, 66, 1, -2)
	level.straight(44).put("Hammer", 28, Period=2.3).put("Spinner", 8).coins(3, 20)
	level.curve(-80, 36, 3, rails=False).coins(6, 40, -0.8)
	level.straight(26)
	level.checkpoint()
	level.gap(10)
	level.straight(28).put("Mover", 12)
	level.curve(-90, 40, -3).coins(7, 50, 0, -2)
	level.straight(36).put("BoostPad", 28)
	level.leap(24, 4)
	return level.finish()


def neon_dash():
	"""The night begins with room to be fast."""
	level = Level("NeonDash", "Neon Dash", "Night", 51.0, 17.0, seed=4)
	level.straight(50).put("BoostPad", 30).coins(5, 24)
	level.curve(-80, 56).coins(8, 62, 2, -2)
	level.straight(46).put("Hammer", 30, Period=2.4).put("Hammer", 12, Phase=0.5, Period=2.4).coins(3, 22)
	level.curve(150, 46, -3).coins(10, 104, -1, 2)
	level.checkpoint()
	level.straight(30)
	level.gap(12)
	level.straight(40).put("Spinner", 16, Turns=0.5)
	level.curve(-60, 50, 4).coins(6, 40, 1, -1)
	level.checkpoint()
	level.straight(50).put("Mover", 38, Period=2.4).put("Mover", 24, Phase=0.5, Period=2.4).put("BoostPad", 10)
	level.curve(-120, 54, -3).coins(10, 96, 0, -2)
	level.straight(30)
	level.leap(20, 3)
	level.curve(70, 46).coins(6, 44, -1, 2)
	return level.finish()


def power_line():
	"""Hardly any rails at all."""
	level = Level("PowerLine", "Power Line", "Night", 51.0, 16.0, seed=6)
	level.straight(36).coins(4, 18)
	level.straight(50, width=5.0, rails=False).coins(8, 40, -0.8, 0.8)
	level.curve(90, 40, rails=False).coins(7, 48, 1)
	level.straight(20)
	level.checkpoint()
	level.curve(-60, 34, 4, width=5.5, rails=False).coins(5, 28, -0.8)
	level.curve(120, 34, -3, width=5.5, rails=False).coins(7, 54, 0.8)
	level.straight(20)
	level.gap(10)
	level.checkpoint()
	level.straight(44, rails=False).put("Mover", 30, Travel=2.0).put("Mover", 14, Phase=0.4, Travel=2.0)
	level.curve(-100, 38, rails=False).coins(8, 56, -1)
	level.straight(36, width=4.0, rails=False).coins(6, 28)
	level.straight(24)
	level.checkpoint()
	level.straight(44, rails=False).put("Hammer", 28, Period=2.2).put("Spinner", 8, Turns=0.45)
	level.curve(80, 40, -4, rails=False).coins(7, 44, 1)
	level.straight(24)
	level.leap(20, 3)
	level.straight(30, width=5.0, rails=False).coins(5, 22)
	return level.finish()


def skyline():
	"""The last one: everything, and more of it."""
	level = Level("Skyline", "Skyline", "Night", 75.0, 17.0, seed=8)
	level.straight(44).put("BoostPad", 26).coins(4, 20)
	level.curve(100, 48, 3).coins(8, 70, -2, 2)
	level.straight(56).put("Hammer", 44, Period=2.2).put("Hammer", 28, Phase=0.35, Period=2.2).put("Hammer", 12, Phase=0.7, Period=2.2).coins(3, 36)
	level.curve(-90, 44).coins(7, 58, 1, -2)
	level.checkpoint()
	level.straight(24)
	level.gap(12)
	level.gap(12)
	level.straight(36, width=5.0, rails=False).coins(6, 28)
	level.curve(-150, 42, -4).coins(10, 92, 0, -2)
	level.checkpoint()
	level.straight(60).put("Spinner", 46, Turns=0.45).put("Spinner", 14, Turns=-0.5).coins(4, 34)
	level.curve(70, 44, rails=False).coins(6, 42, 1)
	level.straight(24)
	level.leap(22, 3)
	level.checkpoint()
	level.curve(-360, 36, -4)
	for i in range(4):
		level.coins(6, 210 - i * 50, 1 - i, -2 + i)
	level.straight(56).put("Mover", 44, Period=2.2).put("Bumper", 30, -1.8).put("Bumper", 30, 1.8).put("Mover", 14, Period=2.2, Phase=0.5)
	level.checkpoint()
	level.curve(110, 44, 3, rails=False).coins(8, 74, 1)
	level.straight(40).put("BoostPad", 30)
	level.leap(28, 5)
	return level.finish()


LEVELS = [coral_coast, palm_slalom, cliffhanger, sugar_rush, lollipop_lane, donut_drop, neon_dash, power_line, skyline]

# The balls of the shop: a price, and the parameters of Ball.bshader (Pattern: chevrons, stars, dots, bars, checks, waves).
SKINS = [
	("Comet", 0, {"Pattern": 0, "Base": [0.03, 0.03, 0.11, 1], "Mark": [1.0, 0.5, 0.03, 1], "Cap": [0.02, 0.5, 0.75, 1], "Trim": [0.9, 0.93, 1.0, 1]}),
	("Melon", 60, {"Pattern": 3, "Base": [0.25, 0.72, 0.15, 1], "Mark": [0.03, 0.25, 0.06, 1], "Cap": [0.95, 0.1, 0.13, 1], "Trim": [0.9, 1.0, 0.8, 1]}),
	("Star", 120, {"Pattern": 1, "Base": [0.45, 0.02, 0.5, 1], "Mark": [1.0, 0.75, 0.1, 1], "Cap": [0.9, 0.1, 0.45, 1], "Trim": [1.0, 0.85, 0.4, 1]}),
	("Ladybug", 180, {"Pattern": 2, "Base": [0.85, 0.02, 0.02, 1], "Mark": [0.02, 0.02, 0.02, 1], "Cap": [0.02, 0.02, 0.02, 1], "Trim": [1.0, 1.0, 1.0, 1]}),
	("Racer", 250, {"Pattern": 4, "Base": [0.9, 0.9, 0.9, 1], "Mark": [0.01, 0.01, 0.01, 1], "Cap": [0.85, 0.02, 0.02, 1], "Trim": [0.9, 0.9, 0.9, 1]}),
	("Lagoon", 320, {"Pattern": 5, "Base": [0.0, 0.16, 0.45, 1], "Mark": [0.2, 0.95, 0.9, 1], "Cap": [0.95, 0.85, 0.6, 1], "Trim": [1.0, 1.0, 1.0, 1]}),
	("Neon", 450, {"Pattern": 0, "Base": [0.01, 0.01, 0.03, 1], "Mark": [1.0, 0.05, 0.6, 1], "Cap": [0.02, 0.02, 0.06, 1], "Trim": [0.05, 0.9, 1.0, 1], "Glow": 2.5}),
	("Crown", 700, {"Pattern": 1, "Base": [1.0, 0.5, 0.02, 1], "Mark": [1.0, 1.0, 0.9, 1], "Cap": [0.75, 0.02, 0.06, 1], "Trim": [1.0, 0.9, 0.5, 1], "Glow": 0.15}),
]
