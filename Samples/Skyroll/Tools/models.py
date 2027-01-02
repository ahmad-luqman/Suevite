"""The game's models: what stands on the track, and the scenery of the three worlds."""

import math
import random

from glb import Mesh, material, write

MATERIALS = {
	"Gold": material("ffc814", 0.15, 0.3, "ffa000", 0.7),
	"GoldDark": material("f09a00", 0.15, 0.35, "e07000", 0.5),
	"Sand": material("f6dca0"), "Grass": material("5fc24a"), "GrassDark": material("3c9a3e"), "Rock": material("8a7566"), "RockDark": material("6a5a52"),
	"Trunk": material("9a6a3c"), "Palm": material("3fb04a"), "PalmDark": material("2a8f48"), "Coconut": material("6b4326"),
	"Cloud": material("ffffff", 0, 1.0, "b8d4ee", 0.3),
	"Red": material("ee3d3d", 0, 0.4), "White": material("fff6ec", 0, 0.45), "Steel": material("59637a", 0.6, 0.35), "Yellow": material("ffc928", 0, 0.4),
	"Crate": material("8a4fe0", 0, 0.5), "CrateEdge": material("5f2cb0", 0, 0.5), "CrateStar": material("d9c6ff", 0, 0.5),
	"Pink": material("ff8fc0", 0, 0.4), "Cream": material("fff0cf", 0, 0.5), "Mint": material("8ff0cf", 0, 0.4), "Choc": material("6d3b25", 0, 0.45),
	"Waffle": material("dca05a", 0, 0.7), "Cherry": material("e0203c", 0, 0.2), "Lilac": material("bb9bff", 0, 0.4), "Frost": material("ffd3e8", 0, 0.5),
	"Tower": material("1b1f3f", 0.3, 0.4), "TowerDark": material("12142c", 0.3, 0.4),
	"GlowCyan": material("0b3540", 0, 0.5, "22e6ff", 4.0), "GlowPink": material("401030", 0, 0.5, "ff2fa8", 4.0), "GlowGold": material("403008", 0, 0.5, "ffb52e", 3.5),
	"YellowLit": material("ffc928", 0, 0.4, "ffc928", 0.3), "WhiteLit": material("fff6ec", 0, 0.45, "fff6ec", 0.2), "MintLit": material("50e8b8", 0, 0.4, "50e8b8", 0.3), "RedLit": material("ee3d3d", 0, 0.4, "ee3d3d", 0.35),
	"Boost": material("103a20", 0, 0.4, "35ff7a", 2.2), "Jump": material("3a2a08", 0, 0.4, "ffb020", 2.2), "Pad": material("2b3044", 0.3, 0.5),
}


def star(radius, inner, points=5):
	return [((radius if i % 2 == 0 else inner) * math.sin(math.pi * i / points), (radius if i % 2 == 0 else inner) * math.cos(math.pi * i / points)) for i in range(points * 2)]


def star_face(mesh, name, z, radius, flip=False, center=(0.0, 0.0), axis="z"):
	"""A star in the XY plane at z, fanned from its middle (it is not convex)."""
	outline = star(radius, radius * 0.48)
	for i, a in enumerate(outline):
		b = outline[(i + 1) % len(outline)]
		triangle = [(center[0], center[1]), b, a] if not flip else [(center[0], center[1]), a, b]
		triangle = [triangle[0], *((p[0] + center[0], p[1] + center[1]) for p in triangle[1:])]
		mesh.face(name, [(p[0], p[1], z) for p in triangle])


def coin():
	mesh = Mesh("Coin")
	sides = 20
	ring = lambda radius, z: [(radius * math.cos(2 * math.pi * i / sides), radius * math.sin(2 * math.pi * i / sides), z) for i in range(sides)]
	mesh.rings("Gold", [ring(0.40, -0.05), ring(0.40, -0.09), ring(0.47, -0.09), ring(0.5, -0.06), ring(0.5, 0.06), ring(0.47, 0.09), ring(0.40, 0.09), ring(0.40, 0.05)], caps=(False, False))
	mesh.face("GoldDark", ring(0.40, 0.05))
	mesh.face("GoldDark", ring(0.40, -0.05)[::-1])
	star_face(mesh, "Gold", 0.075, 0.30)
	star_face(mesh, "Gold", -0.075, 0.30, True)
	return [mesh]


def crate():
	mesh = Mesh("Crate")
	half, edge = 0.5, 0.09
	mesh.box("Crate", (0, 0, 0), (half - 0.03,) * 3)
	for a in (-1, 1):
		for b in (-1, 1):
			place = half - edge / 2
			mesh.box("CrateEdge", (a * place, b * place, 0), (edge / 2, edge / 2, half))
			mesh.box("CrateEdge", (a * place, 0, b * place), (edge / 2, half, edge / 2))
			mesh.box("CrateEdge", (0, a * place, b * place), (half, edge / 2, edge / 2))
	star_face(mesh, "CrateStar", half - 0.02, 0.27)
	star_face(mesh, "CrateStar", -half + 0.02, 0.27, True)
	for sign in (-1, 1):
		sided = Mesh("s")
		star_face(sided, "CrateStar", (half - 0.02) * sign, 0.27, sign < 0)
		for position, normal in zip(sided.parts["CrateStar"]["position"], sided.parts["CrateStar"]["normal"]):
			mesh.vertex("CrateStar", (position[2], position[1], -position[0]), (normal[2], normal[1], -normal[0]))
		begin = len(mesh.parts["CrateStar"]["position"]) - len(sided.parts["CrateStar"]["position"])
		mesh.parts["CrateStar"]["index"] += [begin + i for i in sided.parts["CrateStar"]["index"]]
	return [mesh]


def tube(mesh, name, a, b, radius, sides=10, caps=True):
	"""A round bar from a to b."""
	from glb import add, cross, mul, sub, unit
	way = unit(sub(b, a))
	side = unit(cross(way, (0.0, 1.0, 0.0) if abs(way[1]) < 0.9 else (1.0, 0.0, 0.0)))
	other = cross(way, side)
	ring = lambda end: [add(end, add(mul(side, radius * math.cos(2 * math.pi * i / sides)), mul(other, radius * math.sin(2 * math.pi * i / sides)))) for i in range(sides)]
	mesh.rings(name, [ring(a), ring(b)], caps=(caps, caps))


def hammer():
	"""Hangs from its pivot, the origin, and swings across the track."""
	mesh = Mesh("Hammer")
	tube(mesh, "Steel", (0, 0, 0), (0, -5.0, 0), 0.14)
	tube(mesh, "White", (-1.15, -5.7, 0), (1.15, -5.7, 0), 0.78, 14)
	for x in (-1, 1):
		tube(mesh, "Red", (x * 1.15, -5.7, 0), (x * 1.5, -5.7, 0), 0.88, 14)
		tube(mesh, "Red", (x * 0.14, -5.7, 0), (x * 0.42, -5.7, 0), 0.82, 14)
	tube(mesh, "Yellow", (0, 0, -0.5), (0, 0, 0.5), 0.34, 12)
	return [mesh]


def gantry():
	"""Carries a hammer: two posts outside an 8 m track and the beam between them, 7 m up."""
	mesh = Mesh("Gantry")
	for x in (-5.2, 5.2):
		mesh.box("Steel", (x, 3.1, 0), (0.28, 4.2, 0.28))
		mesh.box("Yellow", (x, -0.9, 0), (0.5, 0.3, 0.5))
	mesh.box("Steel", (0, 7.0, 0), (5.5, 0.28, 0.3))
	for x in (-4, -2, 2, 4):
		mesh.box("Yellow", (x, 7.0, 0), (0.35, 0.3, 0.32))
	return [mesh]


def spinner():
	"""A low bar that turns around the post in the middle of the track."""
	mesh = Mesh("Spinner")
	mesh.lathe("Steel", [(0.62, -0.05), (0.62, 0.25), (0.42, 0.45), (0.42, 1.0), (0.3, 1.15)], 14)
	for sign in (-1, 1):
		for i in range(4):
			a, b = 0.35 + i * 0.85, 0.35 + (i + 1) * 0.85
			tube(mesh, "Red" if i % 2 == 0 else "White", (sign * a, 0.5, 0), (sign * b, 0.5, 0), 0.26, 10)
	return [mesh]


def mover():
	"""A block that slides from side to side."""
	mesh = Mesh("Mover")
	mesh.box("Steel", (0, 0.12, 0), (1.25, 0.12, 0.75))
	for i in range(4):
		mesh.box("Red" if i % 2 == 0 else "White", (-0.9 + i * 0.6, 0.95, 0), (0.3, 0.75, 0.6))
	mesh.box("Yellow", (0, 1.75, 0), (1.25, 0.08, 0.68))
	return [mesh]


def bumper():
	mesh = Mesh("Bumper")
	mesh.lathe("White", [(0.75, 0.0), (0.75, 0.25)], 16)
	mesh.lathe("Red", [(0.6, 0.25), (0.72, 0.5), (0.72, 0.9), (0.6, 1.15)], 16, caps=(False, False))
	mesh.lathe("Yellow", [(0.6, 1.15), (0.35, 1.3), (0.0001, 1.35)], 16, caps=(False, False))
	return [mesh]


def chevrons(name, glow, reverse=False):
	"""A pad that lies on the track: arrows that lead along it."""
	mesh = Mesh(name)
	mesh.box("Pad", (0, 0.02, 0), (1.3, 0.03, 1.7))
	for z in (1.0, 0.0, -1.0):
		for sign in (-1, 1):
			points = [(0.0, z - 0.45), (0.0, z + 0.05), (sign * 1.05, z + 0.6), (sign * 1.05, z + 0.1)]
			face = [(x, 0.065, along) for x, along in points]
			mesh.face(glow, face if sign > 0 else face[::-1])
	return [mesh]


def jump_pad():
	mesh = Mesh("JumpPad")
	mesh.face("Pad", [(-1.5, 0.02, 1.4), (1.5, 0.02, 1.4), (1.5, 0.4, -1.4), (-1.5, 0.4, -1.4)])
	mesh.face("Pad", [(1.5, 0.02, 1.4), (1.5, 0.0, -1.4), (1.5, 0.4, -1.4)])
	mesh.face("Pad", [(-1.5, 0.02, 1.4), (-1.5, 0.4, -1.4), (-1.5, 0.0, -1.4)])
	mesh.face("Pad", [(-1.5, 0.4, -1.4), (1.5, 0.4, -1.4), (1.5, 0.0, -1.4), (-1.5, 0.0, -1.4)])
	lift = lambda z: 0.02 + (1.4 - z) / 2.8 * 0.38 + 0.02
	for z in (0.75, 0.0, -0.75):
		mesh.face("Jump", [(x, lift(along), along) for x, along in ((-1.2, z + 0.2), (1.2, z + 0.2), (1.2, z - 0.2), (-1.2, z - 0.2))])
	return [mesh]


def arch(name, main, trim):
	"""Over the track at the start, the checkpoints and the finish."""
	mesh = Mesh(name)
	outer, inner, depth = 5.9, 5.2, 0.35
	steps = 18
	for i in range(steps):
		a, b = math.pi * i / steps, math.pi * (i + 1) / steps
		color = main if i % 2 == 0 else trim
		at = lambda reach, angle, z: (reach * math.cos(angle), reach * math.sin(angle) * 1.05 - 0.4, z)
		mesh.face(color, [at(inner, a, depth), at(outer, a, depth), at(outer, b, depth), at(inner, b, depth)])
		mesh.face(color, [at(inner, b, -depth), at(outer, b, -depth), at(outer, a, -depth), at(inner, a, -depth)])
		mesh.face(color, [at(outer, a, depth), at(outer, a, -depth), at(outer, b, -depth), at(outer, b, depth)])
		mesh.face(color, [at(inner, b, depth), at(inner, b, -depth), at(inner, a, -depth), at(inner, a, depth)])
	return [mesh]


def island(seed, top, under, rim):
	"""A floating island: grass over a rock that tapers to a point below. About 10 m across."""
	dice = random.Random(seed)
	sides = 11
	shape = [dice.uniform(0.8, 1.2) for _ in range(sides)]
	mesh = Mesh("Island")
	rough = lambda r, i: shape[i] * (1 + 0.1 * math.sin(r * 2.1 + i * 1.7))
	mesh.lathe(under, [(0.5, -9.0), (1.6, -6.5), (3.1, -3.8), (4.4, -1.6), (4.9, -0.6)], sides, wobble=rough)
	mesh.lathe(rim, [(4.9, -0.6), (5.2, -0.3), (5.1, 0.0)], sides, caps=(False, False), wobble=lambda r, i: shape[i])
	mesh.lathe(top, [(5.1, 0.0), (3.2, 0.35), (1.2, 0.5)], sides, caps=(False, True), wobble=lambda r, i: shape[i])
	return [mesh]


def beach(seed):
	"""An island in the sea, about 24 m across; its waterline is at height 0."""
	dice = random.Random(seed)
	sides = 14
	shape = [dice.uniform(0.8, 1.2) for _ in range(sides)]
	mesh = Mesh("Beach")
	wobble = lambda r, i: shape[i]
	mesh.lathe("Sand", [(14.0, -2.5), (11.5, 0.2), (9.0, 1.1)], sides, caps=(False, False), wobble=wobble)
	mesh.lathe("Grass", [(9.0, 1.1), (7.2, 1.9), (4.0, 2.5), (1.0, 2.7)], sides, caps=(False, True), wobble=wobble)
	for _ in range(3):
		angle, reach = dice.uniform(0, 6.28), dice.uniform(7, 10)
		size = dice.uniform(0.7, 1.8)
		mesh.ball("Rock", (reach * math.cos(angle), 1.0, reach * math.sin(angle)), size, 7, (1.2, 0.8, 1.0), lambda r, i, s=size: 1 + 0.12 * math.sin(i * 2.3 + s * 9 + r))
	return [mesh]


def cliff(seed):
	"""A tall rock in the sea with grass on top, about 30 m high."""
	dice = random.Random(seed)
	sides = 9
	shape = [dice.uniform(0.75, 1.25) for _ in range(sides)]
	mesh = Mesh("Cliff")
	wobble = lambda r, i: shape[i] * (1 + 0.09 * math.sin(r * 2.7 + i * 2.1))
	mesh.lathe("Rock", [(10.5, -3.0), (9.0, 3.0), (9.3, 8.0), (7.6, 14.0), (8.0, 20.0), (7.2, 26.0)], sides, caps=(False, False), wobble=wobble)
	mesh.lathe("GrassDark", [(7.2, 26.0), (7.9, 26.6), (7.5, 27.4)], sides, caps=(False, False), wobble=lambda r, i: shape[i] * (1 + 0.09 * math.sin(5 * 2.7 + i * 2.1)))
	mesh.lathe("Grass", [(7.5, 27.4), (4.0, 28.6), (1.0, 29.0)], sides, caps=(False, True), wobble=lambda r, i: shape[i] * (1 + 0.09 * math.sin(5 * 2.7 + i * 2.1)))
	return [mesh]


def palm(seed):
	dice = random.Random(seed)
	mesh = Mesh("Palm")
	lean, height = dice.uniform(0.8, 2.0), dice.uniform(6.0, 8.0)
	rings = []
	for r in range(9):
		share = r / 8
		x, y = lean * share * share, height * share
		radius = 0.34 - 0.16 * share + (0.05 if r % 2 else 0)
		rings.append([(x + radius * math.cos(2 * math.pi * i / 7), y, -radius * math.sin(2 * math.pi * i / 7)) for i in range(7)])
	mesh.rings("Trunk", rings)
	top = (lean, height, 0.0)
	leaves = 9
	for leaf in range(leaves):
		angle = 2 * math.pi * leaf / leaves + dice.uniform(-0.2, 0.2)
		reach, droop = dice.uniform(3.0, 3.9), dice.uniform(1.6, 2.6)
		c, s = math.cos(angle), math.sin(angle)
		spine = []
		for i in range(6):
			share = i / 5
			spine.append((top[0] + c * reach * share, top[1] + 0.15 + 1.1 * math.sin(share * 1.9) - droop * share * share, top[2] + s * reach * share))
		for i in range(5):
			wide = [0.12, 0.62, 0.72, 0.58, 0.32, 0.02]
			a, b = spine[i], spine[i + 1]
			for sign, color in ((1, "Palm"), (-1, "PalmDark")):
				left = lambda p, w: (p[0] - s * w * sign, p[1] - w * 0.45, p[2] + c * w * sign)
				face = [a, b, left(b, wide[i + 1]), left(a, wide[i])]
				mesh.face(color, face)
				mesh.face(color, face[::-1])
	for i in range(3):
		mesh.ball("Coconut", (top[0] + 0.32 * math.cos(i * 2.1), top[1] - 0.2, 0.32 * math.sin(i * 2.1)), 0.24, 6)
	return [mesh]


def cloud(seed):
	dice = random.Random(seed)
	mesh = Mesh("Cloud")
	for i in range(6):
		x = (i - 2.5) * 2.3
		size = 2.7 - abs(i - 2.5) * 0.55 + dice.uniform(-0.3, 0.3)
		mesh.ball("Cloud", (x, size * 0.35, dice.uniform(-0.9, 0.9)), size, 12, (1.15, 0.8, 1.0))
	return [mesh]


def lollipop(color, other):
	mesh = Mesh("Lollipop")
	tube(mesh, "White", (0, 0, 0), (0, 5.2, 0), 0.16, 8)
	sides, turns = 24, 5
	center = (0.0, 6.9, 0.0)
	for sign in (-1, 1):
		for r in range(turns):
			a, b = 1.9 * r / turns, 1.9 * (r + 1) / turns
			bulge = lambda reach: sign * (0.15 + 0.25 * math.sqrt(max(0.0, 1 - (reach / 1.9) ** 2)))
			for i in range(sides):
				at = lambda reach, k: (center[0] + reach * math.cos(2 * math.pi * k / sides), center[1] + reach * math.sin(2 * math.pi * k / sides), bulge(reach))
				# The stripes run outwards in a swirl.
				name = color if ((i + r * 2) // 4) % 2 == 0 else other
				face = [at(a, i), at(b, i), at(b, i + 1), at(a, i + 1)] if r else [at(0, i), at(b, i), at(b, i + 1)]
				mesh.face(name, face if sign > 0 else face[::-1])
	ring = lambda z: [(center[0] + 1.9 * math.cos(2 * math.pi * i / sides), center[1] + 1.9 * math.sin(2 * math.pi * i / sides), z) for i in range(sides)]
	mesh.rings("White", [ring(-0.15), ring(0.15)], caps=(False, False))
	return [mesh]


def donut():
	mesh = Mesh("Donut")
	around, sides = 24, 10
	for name, lift, low, high in (("Waffle", 0.0, 0, sides), ("Pink", 0.08, 0, sides // 2)):
		for i in range(around):
			for j in range(low, high):
				def at(u, v):
					angle, turn = 2 * math.pi * u / around, 2 * math.pi * v / sides
					edge = 0.12 * math.sin(u * 2.1) if name == "Pink" and v % (sides // 2) == 0 else 0
					reach = 2.6 + (1.15 + lift) * math.cos(turn)
					return (reach * math.cos(angle), (1.0 + lift) * math.sin(turn) - edge, -reach * math.sin(angle))
				mesh.face(name, [at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)])
	dice = random.Random(4)
	for i in range(40):
		angle, turn = dice.uniform(0, 6.28), dice.uniform(0.7, 2.4)
		reach = 2.6 + 1.22 * math.cos(turn)
		mesh.box(dice.choice(["Mint", "White", "Yellow", "Lilac"]), (reach * math.cos(angle), 1.1 * math.sin(turn), -reach * math.sin(angle)), (0.16, 0.06, 0.06), dice.uniform(0, 3))
	return [mesh]


def cupcake():
	mesh = Mesh("Cupcake")
	mesh.lathe("Mint", [(1.5, 0.0), (2.1, 2.0)], 16, wobble=lambda r, i: 1.06 if i % 2 else 0.96)
	mesh.lathe("Frost", [(2.1, 2.0), (2.45, 2.35), (2.2, 2.9), (1.75, 3.0), (1.85, 3.4), (1.5, 3.9), (1.1, 4.0), (1.1, 4.4), (0.5, 5.0)], 16, twist=0.12, caps=(False, True))
	mesh.ball("Cherry", (0, 5.3, 0), 0.55, 12)
	return [mesh]


def cane():
	mesh = Mesh("Cane")
	path = [(0.0, i * 0.5, 0.0) for i in range(14)] + [(1.2 - 1.2 * math.cos(a), 6.5 + 1.2 * math.sin(a), 0.0) for a in (math.pi * i / 8 for i in range(1, 9))] + [(2.4, 6.1, 0.0)]
	for i, (a, b) in enumerate(zip(path, path[1:])):
		tube(mesh, "Red" if i % 2 == 0 else "White", a, b, 0.32, 10, i in (0, len(path) - 2))
	return [mesh]


def tower(seed):
	"""A skyscraper with rows of lit windows, 60 m tall; its top is at height 0, as the street is never seen."""
	dice = random.Random(seed)
	mesh = Mesh("Tower")
	half, top = dice.uniform(4, 6), 0.0
	mesh.box("Tower", (0, -40, 0), (half, 40, half))
	glow = dice.choice(["GlowCyan", "GlowPink", "GlowGold"])
	for side in range(4):
		c, s = [(1, 0), (0, 1), (-1, 0), (0, -1)][side]
		for row in range(16):
			y = top - 2.2 - row * 3.2
			for column in range(5):
				if dice.random() < 0.45:
					continue
				across = (column - 2) * half * 0.36
				name = glow if dice.random() < 0.8 else "GlowGold"
				points = [(across - 0.5, y - 0.7), (across + 0.5, y - 0.7), (across + 0.5, y + 0.7), (across - 0.5, y + 0.7)]
				mesh.face(name, [(c * u + s * (half + 0.03), v, -s * u + c * (half + 0.03)) for u, v in points])
		edge = [(-half, 0.0), (half, 0.0), (half, 0.35), (-half, 0.35)]
		mesh.face(glow, [(c * u + s * (half + 0.05), v, -s * u + c * (half + 0.05)) for u, v in edge])
	mesh.box("TowerDark", (0, 0.4, 0), (half * 0.96, 0.4, half * 0.96))
	tube(mesh, "TowerDark", (half * 0.4, 0.8, 0), (half * 0.4, 7.0, 0), 0.12, 6)
	mesh.ball("GlowPink", (half * 0.4, 7.1, 0), 0.3, 8)
	return [mesh]


def ring_gate():
	"""A glowing hoop that floats beside the night track."""
	mesh = Mesh("Hoop")
	around, sides = 32, 6
	for i in range(around):
		for j in range(sides):
			at = lambda u, v: ((5 + 0.22 * math.cos(2 * math.pi * v / sides)) * math.cos(2 * math.pi * u / around), (5 + 0.22 * math.cos(2 * math.pi * v / sides)) * math.sin(2 * math.pi * u / around), 0.22 * math.sin(2 * math.pi * v / sides))
			mesh.face("GlowCyan" if (i // 4) % 2 else "GlowPink", [at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)])
	return [mesh]


MODELS = {
	"Coin": coin, "Crate": crate, "Hammer": hammer, "Gantry": gantry, "Spinner": spinner, "Mover": mover, "Bumper": bumper,
	"BoostPad": lambda: chevrons("BoostPad", "Boost"), "JumpPad": jump_pad,
	"ArchStart": lambda: arch("ArchStart", "YellowLit", "WhiteLit"), "ArchCheckpoint": lambda: arch("ArchCheckpoint", "MintLit", "WhiteLit"), "ArchFinish": lambda: arch("ArchFinish", "RedLit", "WhiteLit"),
	"Island1": lambda: island(3, "Grass", "Rock", "GrassDark"), "Island2": lambda: island(8, "Grass", "RockDark", "GrassDark"),
	"Beach1": lambda: beach(5), "Beach2": lambda: beach(12), "Cliff1": lambda: cliff(2), "Cliff2": lambda: cliff(9),
	"Palm1": lambda: palm(1), "Palm2": lambda: palm(2), "Cloud1": lambda: cloud(1), "Cloud2": lambda: cloud(6),
	"CandyIsland1": lambda: island(4, "Frost", "Choc", "Cream"), "CandyIsland2": lambda: island(15, "Mint", "Waffle", "White"),
	"Lollipop1": lambda: lollipop("Pink", "White"), "Lollipop2": lambda: lollipop("Lilac", "Cream"), "Donut": donut, "Cupcake": cupcake, "Cane": cane,
	"Tower1": lambda: tower(1), "Tower2": lambda: tower(2), "Tower3": lambda: tower(7), "Hoop": ring_gate,
}


def build(folder, names=None):
	for name, make in MODELS.items():
		if names is None or name in names:
			write(folder / f"{name}.glb", make(), MATERIALS)
