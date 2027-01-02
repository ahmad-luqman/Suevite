"""Lays out a track from pieces (straights, curves, gaps) and builds its mesh and the samples that the scripts follow."""

import math

from glb import Mesh, add, cross, mul, sub, unit

STEP = 1.0
# Over how many meters a curve, a slope or a bank comes in, so that no joint between two pieces is felt.
BLEND = 9
RAIL = 0.34


class Course:
	"""Pieces are given one after another; Build then walks along them. The track starts at the origin, heading for -Z."""

	def __init__(self, width=8.0):
		self.width = width
		self.targets = []
		self.marks = {}

	def piece(self, length, turn=0.0, slope=0.0, bank=None, width=None, rails=True, deck=True):
		"""length in meters; turn in degrees to the right over the piece; slope and bank in degrees (bank: right side down)."""
		count = max(1, round(length / STEP))
		rate = turn / count
		if bank is None:
			# What takes about half of the push out of a curve at the speed of the game.
			bank = max(-24.0, min(24.0, rate * 7.5))
		for _ in range(count):
			self.targets.append((rate, slope, bank, width or self.width, rails and deck, deck))
		return self

	def straight(self, length, slope=0.0, **options): return self.piece(length, 0.0, slope, **options)

	def curve(self, turn, radius, slope=0.0, **options):
		return self.piece(abs(math.radians(turn)) * radius, turn, slope, **options)

	def gap(self, length, drop=1.0):
		"""A kicker, nothing for `length` meters, and a landing a little lower."""
		self.straight(10, 7)
		self.mark("gap")
		# The line goes on rising past the edge: blending it down before would round the ramp off, and a fast ball would leave the
		# track too early to jump.
		rise = min(6, length // 2)
		self.piece(rise, 0.0, 7, rails=False, deck=False)
		self.piece(length - rise, 0.0, -math.degrees(math.atan((drop + rise * 0.12) / (length - rise))), rails=False, deck=False)
		return self.straight(14, -3)

	def mark(self, name):
		self.marks.setdefault(name, []).append(len(self.targets) * STEP)
		return self

	@property
	def length(self): return len(self.targets) * STEP

	def build(self):
		def smooth(values):
			for _ in range(2):
				padded = [values[0]] * (BLEND // 2) + values + [values[-1]] * (BLEND // 2)
				values = [sum(padded[i:i + BLEND]) / BLEND for i in range(len(values))]
			return values

		rates, slopes, banks, widths = (smooth([target[i] for target in self.targets]) for i in range(4))
		self.samples = []
		position, yaw = (0.0, 0.0, 0.0), 0.0
		for i, target in enumerate(self.targets + [self.targets[-1]]):
			k = min(i, len(rates) - 1)
			slope, bank = math.radians(slopes[k]), math.radians(banks[k])
			tangent = (math.sin(yaw) * math.cos(slope), math.sin(slope), -math.cos(yaw) * math.cos(slope))
			flat = (math.cos(yaw), 0.0, math.sin(yaw))
			level = cross(flat, tangent)
			right = add(mul(flat, math.cos(bank)), mul(level, -math.sin(bank)))
			self.samples.append({"p": position, "t": tangent, "r": right, "u": cross(right, tangent), "w": widths[k], "rails": target[4], "deck": target[5]})
			position = add(position, mul(tangent, STEP))
			yaw += math.radians(rates[k])
		self.check()
		return self

	def check(self):
		"""Fails when the track runs through itself."""
		cells = {}
		for i, sample in enumerate(self.samples):
			x, y, z = sample["p"]
			for dx in (-1, 0, 1):
				for dz in (-1, 0, 1):
					for j in cells.get((int(x // 12) + dx, int(z // 12) + dz), ()):
						other = self.samples[j]["p"]
						if i - j > 40 and math.hypot(x - other[0], z - other[2]) < 11 and abs(y - other[1]) < 8:
							raise SystemExit(f"the track meets itself at {j} m and {i} m: {y - other[1]:.1f} m apart")
			cells.setdefault((int(x // 12), int(z // 12)), []).append(i)

	def at(self, distance):
		"""The frame at a distance along the track."""
		place = max(0.0, min(distance / STEP, len(self.samples) - 1.001))
		i, share = int(place), place - int(place)
		a, b = self.samples[i], self.samples[i + 1]
		mix = lambda key: add(mul(a[key], 1 - share), mul(b[key], share))
		return {"p": mix("p"), "t": unit(mix("t")), "r": unit(mix("r")), "u": unit(mix("u")), "w": a["w"], "deck": a["deck"]}

	def point(self, distance, side=0.0, height=0.0):
		frame = self.at(distance)
		return add(frame["p"], add(mul(frame["r"], side), mul(frame["u"], height)))

	def rotation(self, distance):
		"""Euler degrees (the engine's X, then Y, then Z axis) that turn -Z along the track and +Y to its up."""
		frame = self.at(distance)
		x, y, z = frame["r"], frame["u"], mul(frame["t"], -1)
		return euler(x, y, z)

	def stretches(self, key):
		"""Runs of samples [first, last] where the key holds."""
		runs, first = [], None
		for i, sample in enumerate(self.samples):
			if sample[key] and first is None:
				first = i
			if first is not None and (not sample[key] or i == len(self.samples) - 1):
				runs.append((first, i))
				first = None
		return runs

	def meshes(self, chunk=48):
		"""The deck, the rails and the body below, in chunks short enough to cull. UV: meters across and along."""
		decks, rails, bodies = [], [], []
		for first, last in self.stretches("deck"):
			for begin in range(first, last, chunk):
				end = min(begin + chunk, last)
				if last - end < chunk // 3:
					end = last
				if begin >= end or (begin > first and last - begin < chunk // 3):
					continue
				decks.append(self.sweep(f"Deck{len(decks)}", "Deck", begin, end, self.deck_profile, False, False))
				bodies.append(self.sweep(f"Body{len(bodies)}", "Body", begin, end, self.body_profile, begin == first, end == last))
		for first, last in self.stretches("rails"):
			for begin in range(first, last, chunk):
				end = min(begin + chunk, last)
				for side in (-1, 1):
					rails.append(self.sweep(f"Rail{len(rails)}", "Rail", begin, end, lambda s, side=side: self.rail_profile(s, side), begin == first, end == last, True))
		return decks, rails, bodies

	def deck_profile(self, sample):
		half = sample["w"] / 2
		return [(half * share, 0.0) for share in (-1, -0.5, 0, 0.5, 1)], False

	def body_profile(self, sample):
		half = sample["w"] / 2
		return [(half, 0.0), (half + 0.25, -0.12), (half + 0.25, -0.5), (half * 0.55, -1.0), (-half * 0.55, -1.0), (-half - 0.25, -0.5), (-half - 0.25, -0.12), (-half, 0.0)], False

	def rail_profile(self, sample, side):
		center = side * (sample["w"] / 2 + 0.05)
		sides = 10
		return [(center + RAIL * math.cos(2 * math.pi * i / sides), 0.32 + RAIL * math.sin(2 * math.pi * i / sides)) for i in range(sides)], True

	def sweep(self, name, material, begin, end, profile, cap_start, cap_end, round_shape=False):
		mesh = Mesh(name)
		rows = []
		for i in range(begin, end + 1):
			sample = self.samples[i]
			points, closed = profile(sample)
			rows.append([(add(sample["p"], add(mul(sample["r"], x), mul(sample["u"], y))), x, i * STEP) for x, y in points])
		count = len(rows[0])
		spans = count if closed else count - 1
		if round_shape:
			indices = []
			for row in rows:
				middle = mul(tuple(sum(point[0][k] for point in row) for k in range(3)), 1 / count)
				indices.append([mesh.vertex(material, point, unit(sub(point, middle)), (i / count, along)) for i, (point, _, along) in enumerate(row)])
			for a, b in zip(indices, indices[1:]):
				for i in range(spans):
					j = (i + 1) % count
					# The ring runs counterclockwise seen from behind, and the track leads away from there.
					mesh.triangle(material, a[i], b[i], b[j])
					mesh.triangle(material, a[i], b[j], a[j])
		elif material == "Deck":
			# Across, the texture is as wide as an 8 m track, whatever this one is, so that the lines stay at the edges.
			indices = [[mesh.vertex(material, point, self.samples[begin + r]["u"], (across / self.samples[begin + r]["w"] * 8, along)) for point, across, along in row] for r, row in enumerate(rows)]
			for a, b in zip(indices, indices[1:]):
				for i in range(spans):
					mesh.triangle(material, a[i], a[i + 1], b[i + 1])
					mesh.triangle(material, a[i], b[i + 1], b[i])
		else:
			for i in range(spans):
				# A strip with normals of its own per side, smooth along the track.
				strip = []
				for r, row in enumerate(rows):
					tangent = self.samples[begin + r]["t"]
					normal = unit(cross(sub(row[i + 1][0], row[i][0]), tangent))
					strip.append([mesh.vertex(material, row[i + k][0], normal, (row[i + k][1], row[i + k][2])) for k in (0, 1)])
				for a, b in zip(strip, strip[1:]):
					mesh.triangle(material, a[0], a[1], b[1])
					mesh.triangle(material, a[0], b[1], b[0])
		if cap_start:
			mesh.face(material, [point[0] for point in rows[0]])
		if cap_end:
			mesh.face(material, [point[0] for point in rows[-1]][::-1])
		return mesh

	def lua(self, spacing=2):
		"""The samples as a Lua module."""
		lines = ["-- Written by Tools/build_game.py: the middle of the track, every two meters. Do not edit.",
			"-- { place x, y, z, ahead x, y, z, to the right x, y, z, width, whether there is a deck }", "return {"]
		for sample in self.samples[::spacing]:
			values = [*sample["p"], *sample["t"], *sample["r"], sample["w"]]
			lines.append("\t{ " + ", ".join(f"{value:.3f}".rstrip("0").rstrip(".").replace("-0", "0", 1) if abs(value) < 0.0005 else f"{value:.3f}" for value in values)
				+ (", true" if sample["deck"] else ", false") + " },")
		return "\n".join(lines + ["}", ""])


def euler(x, y, z):
	"""Euler degrees of the rotation with these columns, as the engine's Transform.Rotation takes them (R = Rz Ry Rx)."""
	pitch = math.asin(max(-1.0, min(1.0, -x[2])))
	if abs(x[2]) < 0.99999:
		angles = (math.atan2(y[2], z[2]), pitch, math.atan2(x[1], x[0]))
	else:
		angles = (math.atan2(-z[1], y[1]), pitch, 0.0)
	return [round(math.degrees(angle), 3) for angle in angles]
