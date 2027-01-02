"""Builds meshes out of flat-shaded faces and writes them as .glb files, with nothing but the standard library."""

import json
import math
import struct


def add(a, b): return (a[0] + b[0], a[1] + b[1], a[2] + b[2])
def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def mul(a, s): return (a[0] * s, a[1] * s, a[2] * s)
def dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def unit(a):
	length = math.sqrt(dot(a, a))
	return mul(a, 1 / length) if length > 1e-9 else (0.0, 1.0, 0.0)


class Mesh:
	"""One glTF mesh: a primitive per material, each a list of triangles."""

	def __init__(self, name):
		self.name = name
		self.parts = {}

	def part(self, material):
		return self.parts.setdefault(material, {"position": [], "normal": [], "uv": [], "index": []})

	def vertex(self, material, position, normal, uv=(0.0, 0.0)):
		part = self.part(material)
		part["position"].append(position)
		part["normal"].append(normal)
		part["uv"].append(uv)
		return len(part["position"]) - 1

	def triangle(self, material, a, b, c):
		self.part(material)["index"] += [a, b, c]

	def face(self, material, points, uvs=None):
		"""A flat convex polygon, counterclockwise seen from its front."""
		normal = (0.0, 0.0, 0.0)
		for i in range(1, len(points) - 1):
			normal = add(normal, cross(sub(points[i], points[0]), sub(points[i + 1], points[0])))
		normal = unit(normal)
		corners = [self.vertex(material, point, normal, uvs[i] if uvs else (0.0, 0.0)) for i, point in enumerate(points)]
		for i in range(1, len(corners) - 1):
			self.triangle(material, corners[0], corners[i], corners[i + 1])

	def box(self, material, center, half, yaw=0.0):
		c, s = math.cos(yaw), math.sin(yaw)

		def corner(x, y, z):
			x, y, z = x * half[0], y * half[1], z * half[2]
			return add(center, (c * x + s * z, y, -s * x + c * z))

		for axes in (((1, -1, 1), (1, -1, -1), (1, 1, -1), (1, 1, 1)), ((-1, -1, -1), (-1, -1, 1), (-1, 1, 1), (-1, 1, -1)),
				((-1, 1, 1), (1, 1, 1), (1, 1, -1), (-1, 1, -1)), ((-1, -1, -1), (1, -1, -1), (1, -1, 1), (-1, -1, 1)),
				((-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)), ((1, -1, -1), (-1, -1, -1), (-1, 1, -1), (1, 1, -1))):
			self.face(material, [corner(*axis) for axis in axes], [(0, 1), (1, 1), (1, 0), (0, 0)])

	def rings(self, material, rings, smooth=False, caps=(True, True)):
		"""A skin over rings of as many points each, which run counterclockwise seen from the last ring."""
		count = len(rings[0])
		if smooth:
			rows = []
			for r, ring in enumerate(rings):
				row = []
				for i, point in enumerate(ring):
					around = sub(ring[(i + 1) % count], ring[i - 1])
					along = sub(rings[min(r + 1, len(rings) - 1)][i], rings[max(r - 1, 0)][i])
					normal = cross(around, along)
					if dot(normal, normal) < 1e-12:
						middle = mul(tuple(sum(p[k] for p in rings[r - 1 if r else 1]) for k in range(3)), 1 / count)
						normal = sub(point, middle)
					row.append(self.vertex(material, point, unit(normal), (i / count, r / (len(rings) - 1))))
				rows.append(row)
			for below, above in zip(rows, rows[1:]):
				for i in range(count):
					j = (i + 1) % count
					self.triangle(material, below[i], below[j], above[j])
					self.triangle(material, below[i], above[j], above[i])
		else:
			for below, above in zip(rings, rings[1:]):
				for i in range(count):
					j = (i + 1) % count
					corners = []
					for point in (below[i], below[j], above[j], above[i]):
						if not any(math.dist(point, other) < 1e-6 for other in corners):
							corners.append(point)
					if len(corners) > 2:
						self.face(material, corners)
		if caps[0]:
			self.face(material, rings[0][::-1])
		if caps[1]:
			self.face(material, rings[-1])

	def lathe(self, material, profile, sides, center=(0.0, 0.0, 0.0), smooth=False, caps=(True, True), twist=0.0, wobble=None):
		"""Turns (radius, height) pairs, from the bottom up, around the Y axis."""
		rings = []
		for r, (radius, height) in enumerate(profile):
			ring = []
			for i in range(sides):
				angle = 2 * math.pi * i / sides + twist * r
				reach = radius * (wobble(r, i) if wobble else 1.0)
				ring.append(add(center, (reach * math.cos(angle), height, -reach * math.sin(angle))))
			rings.append(ring)
		self.rings(material, rings, smooth, caps)

	def ball(self, material, center, radius, sides=12, stretch=(1.0, 1.0, 1.0), wobble=None):
		stacks = max(3, sides // 2)
		rings = []
		for r in range(1, stacks):
			phi = math.pi * r / stacks
			ring = []
			for i in range(sides):
				angle = 2 * math.pi * i / sides
				reach = radius * (wobble(r, i) if wobble else 1.0)
				ring.append(add(center, (reach * math.sin(phi) * math.cos(angle) * stretch[0], -reach * math.cos(phi) * stretch[1],
					-reach * math.sin(phi) * math.sin(angle) * stretch[2])))
			rings.append(ring)
		self.rings(material, rings, caps=(False, False))
		for ring, pole, flip in ((rings[0], -radius, True), (rings[-1], radius, False)):
			tip = add(center, (0.0, pole * stretch[1], 0.0))
			for i in range(sides):
				a, b = ring[i], ring[(i + 1) % sides]
				self.face(material, [b, a, tip] if flip else [a, b, tip])

	def move(self, offset):
		for part in self.parts.values():
			part["position"] = [add(position, offset) for position in part["position"]]
		return self


def material(color, metallic=0.0, roughness=0.7, emissive=None, strength=1.0):
	"""A glTF material of an sRGB color such as "ff8040"."""

	def linear(text):
		channels = [int(text[i:i + 2], 16) / 255 for i in (0, 2, 4)]
		return [round(c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4, 5) for c in channels]

	result = {"pbrMetallicRoughness": {"baseColorFactor": linear(color) + [1.0], "metallicFactor": metallic, "roughnessFactor": roughness}}
	if emissive:
		result["emissiveFactor"] = linear(emissive)
		if strength != 1.0:
			result["extensions"] = {"KHR_materials_emissive_strength": {"emissiveStrength": strength}}
	return result


def write(path, meshes, materials):
	"""Writes the meshes, a node each, with those of the named materials that they use."""
	used = sorted({name for mesh in meshes for name in mesh.parts})
	binary = bytearray()
	views, accessors, documents = [], [], []

	def store(rows, kind, target):
		flat = [value for row in rows for value in row] if kind != "SCALAR" else rows
		floats = kind != "SCALAR"
		while len(binary) % 4:
			binary.append(0)
		views.append({"buffer": 0, "byteOffset": len(binary), "byteLength": len(flat) * 4, "target": target})
		binary.extend(struct.pack(f"<{len(flat)}{'f' if floats else 'I'}", *flat))
		accessor = {"bufferView": len(views) - 1, "componentType": 5126 if floats else 5125, "count": len(rows), "type": kind}
		if kind == "VEC3":
			packed = [struct.unpack("<3f", struct.pack("<3f", *row)) for row in rows]
			accessor["min"] = [min(row[i] for row in packed) for i in range(3)]
			accessor["max"] = [max(row[i] for row in packed) for i in range(3)]
		accessors.append(accessor)
		return len(accessors) - 1

	for mesh in meshes:
		primitives = []
		for name, part in sorted(mesh.parts.items()):
			primitives.append({
				"attributes": {"POSITION": store(part["position"], "VEC3", 34962), "NORMAL": store(part["normal"], "VEC3", 34962),
					"TEXCOORD_0": store(part["uv"], "VEC2", 34962)},
				"indices": store(part["index"], "SCALAR", 34963), "material": used.index(name)})
		documents.append({"name": mesh.name, "primitives": primitives})
	model = {
		"asset": {"version": "2.0", "generator": "Skyroll Tools/glb.py"}, "scene": 0,
		"scenes": [{"nodes": list(range(len(meshes)))}], "nodes": [{"name": mesh.name, "mesh": i} for i, mesh in enumerate(meshes)],
		"meshes": documents, "materials": [{"name": name, **materials[name]} for name in used],
		"buffers": [{"byteLength": len(binary)}], "bufferViews": views, "accessors": accessors}
	if any("extensions" in entry for entry in model["materials"]):
		model["extensionsUsed"] = ["KHR_materials_emissive_strength"]
	text = json.dumps(model, separators=(",", ":")).encode()
	text += b" " * (-len(text) % 4)
	binary.extend(b"\0" * (-len(binary) % 4))
	path.parent.mkdir(parents=True, exist_ok=True)
	path.write_bytes(struct.pack("<III", 0x46546C67, 2, 28 + len(text) + len(binary)) + struct.pack("<II", len(text), 0x4E4F534A) + text
		+ struct.pack("<II", len(binary), 0x004E4942) + bytes(binary))
