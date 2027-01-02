#!/usr/bin/env -S uv run
# /// script
# requires-python = ">=3.10"
# dependencies = ["pillow", "numpy"]
# ///
"""Makes the game's assets and writes build_scene.json, the automation batch that builds its scenes.

  uv run Tools/build_game.py [--assets]
  ../../build/bin/suevite --project . batch build_scene.json

--assets makes the models, sounds, skies and pictures again, too; without it, only tracks, scripts' data and the batch."""

import json
import math
import random
import sys
from pathlib import Path

import models
from course import euler
from glb import write
from levels import LEVELS, SKINS, WORLDS, Level

ROOT = Path(__file__).resolve().parent.parent
ASSETS = ROOT / "Assets"
FONT = "Assets/Fonts/LilitaOne-Regular.ttf"
requests = []


def command(command_name, /, **params):
	requests.append({"command": command_name, "params": params})


def entity(name, parent=None, /, **components):
	params = {"name": name, "components": components}
	if parent:
		params["parent"] = parent
	command("entity.create", **params)


def at(place, rotation=None, scale=None):
	transform = {"Translation": [round(value, 3) for value in place]}
	if rotation and any(rotation):
		transform["Rotation"] = [round(value, 3) for value in rotation]
	if scale:
		transform["Scale"] = scale if isinstance(scale, list) else [scale] * 3
	return transform


def model(name): return {"Mesh": f"Assets/Models/{name}.glb"}


def script(name, **properties): return {"Script": f"Assets/Scripts/{name}.lua", "Properties": properties}


# --- Materials -----------------------------------------------------------------------------------------------------------

def write_material(name, **values):
	(ASSETS / "Materials").mkdir(parents=True, exist_ok=True)
	(ASSETS / "Materials" / f"{name}.bmaterial").write_text(json.dumps({"Version": 1, **values}, indent="\t") + "\n")


def write_materials():
	for name, world in WORLDS.items():
		write_material(f"{name}Deck", Roughness=0.42, Shader="Assets/Shaders/Track.bshader", Parameters=world["Deck"])
		write_material(f"{name}Rail", Roughness=0.3, Shader="Assets/Shaders/Rail.bshader", Parameters=world["Rail"])
		write_material(f"{name}Body", **world["Body"])
	write_material("Water", Roughness=0.15, Shader="Assets/Shaders/Water.bshader", Parameters={})
	for name, _, parameters in SKINS:
		write_material(f"Ball{name}", Roughness=0.16, Metallic=0.35 if name == "Crown" else 0.0, Clearcoat=1.0, ClearcoatRoughness=0.05, Shader="Assets/Shaders/Ball.bshader", Parameters=parameters)


def write_lists(levels):
	"""The levels and the balls, for the scripts."""
	rows = [f'\t{{ Name = "{level.name}", Title = "{level.title}", World = "{WORLDS[level.world]["Title"]}" }}' for level in levels]
	(ASSETS / "Scripts/Lib/Levels.lua").write_text("-- The levels in their order. Written by Tools/build_game.py.\nreturn {\n" + ",\n".join(rows) + "\n}\n")
	rows = [f'\t{{ Name = "{name}", Price = {price}, Material = "Assets/Materials/Ball{name}.bmaterial" }}' for name, price, _ in SKINS]
	(ASSETS / "Scripts/Lib/Skins.lua").write_text("-- The balls of the shop, in its order. Written by Tools/build_game.py.\nreturn {\n" + ",\n".join(rows) + "\n}\n")


# --- User interface ------------------------------------------------------------------------------------------------------

def rect(anchor, position, size, pivot=None, **more):
	return {"AnchorMin": list(anchor), "AnchorMax": list(anchor), "Pivot": list(pivot or anchor), "Position": list(position), "Size": list(size), **more}


def text(name, parent, anchor, position, size, font, words="", align="Center", color=(1, 1, 1, 1), pivot=None):
	entity(name, parent, UIRect=rect(anchor, position, size, pivot), UIText={"Text": words, "Font": FONT, "FontSize": font, "Color": list(color),
		"HorizontalAlign": align, "VerticalAlign": "Middle", "Shadow": True})


def panel(color, slice_scale=1.0):
	return {"Texture": "Assets/Textures/Panel.png", "Color": list(color), "Slice": [32, 32, 32, 32], "SliceScale": slice_scale}


def button(name, parent, label, anchor, position, size, target, method, color=(0.05, 0.48, 0.95, 1), font=40):
	entity(name, parent, UIRect=rect(anchor, position, size), UIImage=panel(color),
		UIButton={"Target": target, "OnClick": method, "NormalTint": [0.82, 0.82, 0.82, 1], "HighlightTint": [1, 1, 1, 1], "PressedTint": [0.6, 0.6, 0.6, 1], "DisabledTint": [0.5, 0.5, 0.55, 0.75]},
		UIText={"Text": label, "Font": FONT, "FontSize": font, "Color": [1, 1, 1, 1], "HorizontalAlign": "Center", "VerticalAlign": "Middle", "Shadow": True}, UIFocusRing={"Color": [1, 0.85, 0.3, 1], "Thickness": 5})


INK = (0.03, 0.06, 0.2, 0.82)
GRAY = (0.35, 0.4, 0.6, 1)


def write_hud(level):
	entity("Hud", UIRect={"AnchorMin": [0, 0], "AnchorMax": [1, 1], "Size": [-56, -48]})
	entity("CoinPlate", "Hud", UIRect=rect((0, 0), (0, 0), (270, 76)), UIImage=panel(INK))
	entity("CoinIcon", "CoinPlate", UIRect=rect((0, 0.5), (12, 0), (56, 56)), UIImage={"Texture": "Assets/Textures/Coin.png"})
	text("CoinText", "CoinPlate", (0, 0.5), (82, 0), (176, 60), 42, "0", "Left")
	entity("TimePlate", "Hud", UIRect=rect((1, 0), (0, 0), (230, 76)), UIImage=panel(INK))
	text("TimeText", "TimePlate", (0.5, 0.5), (0, 0), (210, 60), 42, "0:00.0")
	text("LevelText", "Hud", (0.5, 0), (0, 0), (900, 44), 32, level.title)
	entity("ProgressBar", "Hud", UIRect=rect((0.5, 0), (0, 50), (620, 18)), UISlider={"Interactable": False, "Value": 0, "Min": 0, "Max": 1, "HandleWidth": 0,
		"TrackColor": [0.03, 0.06, 0.2, 0.7], "FillColor": [1, 0.75, 0.15, 1]})
	text("CountText", "Hud", (0.5, 0.36), (0, 0), (1400, 220), 150, "", pivot=(0.5, 0.5))

	entity("ResultPanel", UIRect=rect((0.5, 0.5), (0, 0), (900, 700), Visible=False), UIImage=panel((0.04, 0.09, 0.3, 0.94), 1.3), UIPanel={})
	text("ResultTitle", "ResultPanel", (0.5, 0), (0, 34), (840, 90), 72, "Level complete!", color=(1, 0.85, 0.3, 1))
	for i, label in enumerate(("Finish", "Coins", "Time")):
		big = 150
		entity(f"ResultStar{i + 1}", "ResultPanel", UIRect=rect((0.5, 0), ((i - 1) * 200, 136), (big, big)), UIImage={"Texture": "Assets/Textures/Star.png", "Color": [0.1, 0.13, 0.25, 0.55]})
		text(f"ResultLabel{i + 1}", "ResultPanel", (0.5, 0), ((i - 1) * 200, 286), (190, 36), 28, label, color=(0.75, 0.85, 1, 1))
	text("ResultTime", "ResultPanel", (0.5, 0), (0, 346), (820, 48), 36)
	text("ResultCoins", "ResultPanel", (0.5, 0), (0, 396), (820, 48), 36)
	text("ResultFalls", "ResultPanel", (0.5, 0), (0, 446), (820, 48), 36)
	button("ResultFirst", "ResultPanel", "Next", (0.5, 1), (-280, -40), (260, 96), "Level", "OnNext")
	button("ResultRetry", "ResultPanel", "Again", (0.5, 1), (0, -40), (260, 96), "Level", "OnRetry", GRAY)
	button("ResultLevels", "ResultPanel", "Levels", (0.5, 1), (280, -40), (260, 96), "Level", "OnLevels", GRAY)

	entity("PausePanel", UIRect=rect((0.5, 0.5), (0, 0), (620, 560), Visible=False), UIImage=panel((0.04, 0.09, 0.3, 0.94), 1.3), UIPanel={})
	text("PauseTitle", "PausePanel", (0.5, 0), (0, 34), (560, 90), 72, "Paused", color=(1, 0.85, 0.3, 1))
	button("PauseFirst", "PausePanel", "Resume", (0.5, 0), (0, 156), (440, 96), "Level", "OnResume")
	button("PauseRetry", "PausePanel", "Start again", (0.5, 0), (0, 276), (440, 96), "Level", "OnRetry")
	button("PauseLevels", "PausePanel", "Levels", (0.5, 0), (0, 396), (440, 96), "Level", "OnLevels", GRAY)

	entity("Veil", UIRect={"AnchorMin": [0, 0], "AnchorMax": [1, 1], "Size": [0, 0]}, UIImage={"Color": [1, 1, 1, 1]})


# --- Levels --------------------------------------------------------------------------------------------------------------

def write_sky(world):
	sun = world["Sun"]
	entity("Sun", Transform={"Rotation": sun["Rotation"]}, DirectionalLight={"Color": sun["Color"], "Intensity": sun["Intensity"], "CastShadows": True, "ShadowSoftness": 1.2})
	entity("Sky", SkyLight={"EnvironmentMap": f"Assets/Textures/{world['Sky']}.hdr", "Intensity": world["SkyLight"], "ShowBackground": True})
	entity("PostProcessing", PostProcess={"Tonemapper": "ACES", "SSAOEnabled": True, "BloomEnabled": True, "FXAAEnabled": True, **world["Post"]})
	entity("Haze", Fog=world["Fog"])


def write_ball(night=False, material="BallComet"):
	entity("Ball", RigidBody={"Type": "Dynamic", "Mass": 1.0, "LinearDamping": 0.0, "Friction": 0.0, "FrictionCombine": "Min", "Restitution": 0.0, "RestitutionCombine": "Min",
		"FixedRotation": True, "Continuous": True, "AllowSleeping": False}, SphereCollider={"Radius": 0.5}, Script=script("Ball"))
	entity("BallLook", Mesh={"Mesh": "builtin://Sphere"}, Material={"Material": f"Assets/Materials/{material}.bmaterial"},
		AudioSource={"Clip": "Assets/Audio/Roll.wav", "Volume": 0, "Loop": True, "PlayOnStart": True, "Bus": "SFX"})
	if night:
		entity("BallLight", PointLight={"Color": [0.8, 0.88, 1.0], "Intensity": 16, "Radius": 10, "CastShadows": False})
	entity("Trail", ParticleEmitter={"PlayOnStart": False, "MaxParticles": 240, "Rate": 130, "Shape": "Sphere", "ShapeRadius": 0.3, "LifetimeMin": 0.25, "LifetimeMax": 0.5,
		"SpeedMin": 0.2, "SpeedMax": 1, "GravityScale": 0, "StartColor": [1.0, 0.75, 0.2, 0.8], "EndColor": [1.0, 0.15, 0.05, 0], "StartSize": 0.5, "EndSize": 0.05})


def write_bursts():
	def burst(name, colors, size, life, speed, gravity, most):
		entity(name, ParticleEmitter={"PlayOnStart": False, "Looping": False, "Rate": 0, "BurstCount": 0, "MaxParticles": most, "Shape": "Sphere", "ShapeRadius": 0.25,
			"LifetimeMin": life * 0.6, "LifetimeMax": life, "SpeedMin": speed * 0.4, "SpeedMax": speed, "GravityScale": gravity, "StartColorMin": colors[0], "StartColorMax": colors[1],
			"EndColor": [*colors[1][:3], 0], "StartSize": size, "EndSize": size * 0.3, "RotationMax": 360, "AngularVelocityMax": 360})
	burst("Glitter", ([1, 0.6, 0.05, 1], [1, 0.95, 0.4, 1]), 0.16, 0.5, 4, 0.2, 160)
	burst("Sparks", ([1, 0.5, 0.1, 1], [1, 1, 0.7, 1]), 0.14, 0.45, 7, 0.6, 120)
	burst("Confetti", ([0.1, 0.1, 0.2, 1], [1, 1, 1, 1]), 0.2, 1.6, 8, 0.5, 400)


def write_track(level, scripted=True):
	course = level.course
	decks, rails, bodies = course.meshes()
	write(ASSETS / "Models" / "Tracks" / f"{level.name}.glb", decks + rails + bodies, {name: models.material("ffffff") for name in ("Deck", "Rail", "Body")})
	path = f"Assets/Models/Tracks/{level.name}.glb"
	entity("Track")
	index = 0
	for kind, parts, body in (("Deck", decks, {"Friction": 0.5}), ("Rail", rails, {"Friction": 0.0, "Restitution": 0.1}), ("Body", bodies, None)):
		for part in parts:
			components = {"Mesh": {"Mesh": path, "MeshIndex": index}, "Material": {"Material": f"Assets/Materials/{level.world}{kind}.bmaterial"}}
			if body:
				components.update(RigidBody={"Type": "Static", **body}, MeshCollider={})
			entity(part.name, "Track", **components)
			index += 1

	if not scripted:
		return
	lines = course.lua().splitlines()
	numbers = lambda values: ", ".join(f"{value:g}" for value in values)
	(ASSETS / "Scripts" / "Tracks").mkdir(parents=True, exist_ok=True)
	(ASSETS / "Scripts" / "Tracks" / f"{level.name}.lua").write_text("\n".join(
		lines[:2] + ["return {", f"\tFinish = {level.end:g},", f"\tCheckpoints = {{ {numbers(level.checkpoints)} }},", "\tPoints = {"] + ["\t" + line for line in lines[3:-1]] + ["\t}", "}", ""]))


def write_things(level):
	course = level.course
	entity("Coins")
	entity("Things")
	half = lambda x, y, z: {"HalfExtents": [x, y, z]}
	kinematic = {"Type": "Kinematic", "Friction": 0.0}
	for kind, distance, side, options in level.things:
		rotation = course.rotation(distance)
		place = lambda height=0.0, sideways=side, d=distance: course.point(d, sideways, height)
		if kind == "Coin":
			entity("Coin", "Coins", Transform=at(place(options.get("Height", 0.85)), rotation), Mesh={**model("Coin"), "CastShadows": True})
		elif kind == "Crates":
			columns, rows, size = options.get("Columns", 3), options.get("Rows", 2), 1.0
			for row in range(rows):
				for column in range(columns):
					entity("Crate", "Things", Transform=at(place(size * (row + 0.5) + 0.02, side + (column - (columns - 1) / 2) * size * 1.02), rotation), Mesh=model("Crate"),
						RigidBody={"Type": "Dynamic", "Mass": 0.12, "Friction": 0.5, "LinearDamping": 0.1, "AngularDamping": 0.2}, BoxCollider=half(0.5, 0.5, 0.5))
		elif kind == "Hammer":
			entity("Gantry", "Things", Transform=at(place(), rotation), Mesh=model("Gantry"))
			entity("Hammer", "Things", Transform=at(place(7.0), rotation), Mesh=model("Hammer"), RigidBody=kinematic, BoxCollider={**half(1.5, 0.78, 0.78), "Offset": [0, -5.7, 0]},
				Script=script("Hammer", Distance=distance, Phase=options.get("Phase", 0.0), Period=options.get("Period", 2.6)))
		elif kind == "Spinner":
			entity("Spinner", "Things", Transform=at(place(), rotation), Mesh=model("Spinner"), RigidBody=kinematic, BoxCollider={**half(3.75, 0.25, 0.25), "Offset": [0, 0.5, 0]},
				CapsuleCollider={"Radius": 0.45, "HalfHeight": 0.2, "Offset": [0, 0.55, 0]}, Script=script("Spinner", Distance=distance, Phase=options.get("Phase", 0.0), Turns=options.get("Turns", 0.35)))
		elif kind == "Mover":
			entity("Mover", "Things", Transform=at(place(), rotation), Mesh=model("Mover"), RigidBody=kinematic, BoxCollider={**half(1.25, 0.9, 0.7), "Offset": [0, 0.9, 0]},
				Script=script("Mover", Distance=distance, Phase=options.get("Phase", 0.0), Period=options.get("Period", 3.2), Travel=options.get("Travel", 2.4)))
		elif kind == "Bumper":
			name = f"Bumper{round(distance)}{'R' if side > 0 else 'L'}"
			entity(name, "Things", Transform=at(place(), rotation), RigidBody={"Type": "Static", "Friction": 0.0}, BoxCollider={**half(0.5, 0.65, 0.5), "Offset": [0, 0.65, 0]},
				CapsuleCollider={"Radius": 0.72, "HalfHeight": 0.1, "Offset": [0, 0.72, 0]}, Script=script("Bumper", Distance=distance, Side=side))
			entity("Look", name, Mesh=model("Bumper"))
		elif kind in ("BoostPad", "JumpPad"):
			# A jump pad is the only way across, so it is as wide as the deck.
			entity(kind, "Things", Transform=at(place(0.01), rotation, [round(course.at(distance)["w"] / 3.2, 2), 1, 1] if kind == "JumpPad" else None), Mesh=model(kind), RigidBody={"Type": "Static", "IsTrigger": True}, BoxCollider={**half(1.4, 0.5, 1.2), "Offset": [0, 0.5, 0]},
				Script=script("Pad", Lift=options.get("Lift", 13.0) if kind == "JumpPad" else 0.0))
		else:
			raise SystemExit(f"{level.name}: nothing is called {kind}")
	for name, distance in [("ArchStart", 4), *(("ArchCheckpoint", d) for d in level.checkpoints), ("ArchFinish", level.end)]:
		entity(name, "Things", Transform=at(course.point(distance), course.rotation(distance)), Mesh=model(name))


SEA = -26.0


def write_scenery(level):
	"""Islands, palms and clouds beside and below the track, never in its way."""
	dice, course = random.Random(level.seed), level.course
	entity("Scenery")
	places = [sample["p"] for sample in course.samples[::6]]
	middle = [(min(p[i] for p in places) + max(p[i] for p in places)) / 2 for i in range(3)]
	lowest = min(p[1] for p in places)
	sea = lowest + SEA
	taken = []

	def clear(x, z, reach, top):
		"""Whether something this wide and high stays away from the track and from its neighbors."""
		near = min((math.hypot(x - p[0], z - p[2]) for p in places if p[1] - 4 < top), default=1e9)
		return near > reach + 9 and all(math.hypot(x - a, z - b) > reach + r for a, b, r in taken)

	def scatter(count, reach, top, low, high):
		found, tries = [], 0
		while len(found) < count and tries < count * 60:
			tries += 1
			p, angle, away = dice.choice(places), dice.uniform(0, 2 * math.pi), dice.uniform(low, high)
			x, z = p[0] + away * math.cos(angle), p[2] + away * math.sin(angle)
			if clear(x, z, reach, top(p) if callable(top) else top):
				taken.append((x, z, reach))
				found.append((x, z, p))
		return found

	def prop(name, x, y, z, scale=1.0, yaw=None, tilt=0.0):
		entity(name.rstrip("0123456789"), "Scenery", Transform=at((x, y, z), [tilt, dice.uniform(0, 360) if yaw is None else yaw, 0], round(scale, 2)), Mesh=model(name))

	def grove(x, y, z, count, reach):
		for _ in range(count):
			angle, away = dice.uniform(0, 6.28), dice.uniform(0.15, 1) * reach
			prop(dice.choice(["Palm1", "Palm2"]), x + away * math.cos(angle), y, z + away * math.sin(angle), dice.uniform(0.8, 1.25))

	if level.world == "Coast":
		entity("Sea", "Scenery", Transform=at((middle[0], sea, middle[2]), None, [2400, 1, 2400]), Mesh={"Mesh": "builtin://Plane", "CastShadows": False}, Material={"Material": "Assets/Materials/Water.bmaterial"})
		for x, z, _ in scatter(9, 12, sea + 30, 22, 90):
			scale = dice.uniform(0.9, 1.25)
			prop(dice.choice(["Cliff1", "Cliff2"]), x, sea, z, scale)
			grove(x, sea + 28.3 * scale, z, 3, 3.5)
		for x, z, _ in scatter(20, 16, sea + 12, 0, 80):
			scale = dice.uniform(0.9, 1.5)
			prop(dice.choice(["Beach1", "Beach2"]), x, sea, z, scale)
			grove(x, sea + 2.0 * scale, z, 5, 6 * scale)
		for x, z, p in scatter(12, 8, lambda p: p[1] + 2, 16, 42):
			y, scale = p[1] + dice.uniform(-7, 1), dice.uniform(0.7, 1.2)
			prop(dice.choice(["Island1", "Island2"]), x, y, z, scale)
			grove(x, y + 0.25, z, 3, 2.6 * scale)
	elif level.world == "Candy":
		for x, z, p in scatter(26, 8, lambda p: p[1] + 8, 15, 60):
			y, scale = p[1] + dice.uniform(-10, 1), dice.uniform(0.8, 1.5)
			prop(dice.choice(["CandyIsland1", "CandyIsland2"]), x, y, z, scale)
			for i in range(dice.choice([1, 2, 3])):
				angle = dice.uniform(0, 6.28)
				prop(dice.choice(["Lollipop1", "Lollipop2", "Cane", "Cupcake", "Lollipop1"]), x + 2.6 * scale * math.cos(angle + i * 2.1), y + 0.3, z + 2.6 * scale * math.sin(angle + i * 2.1), dice.uniform(0.7, 1.2))
		for x, z, p in scatter(10, 6, lambda p: p[1] + 12, 16, 50):
			prop("Donut", x, p[1] + dice.uniform(-2, 9), z, dice.uniform(1.0, 2.4), tilt=dice.uniform(30, 80))
		# A floor of clouds, far below.
		for _ in range(60):
			p = dice.choice(places)
			prop(dice.choice(["Cloud1", "Cloud2"]), p[0] + dice.uniform(-140, 140), lowest - dice.uniform(38, 50), p[2] + dice.uniform(-140, 140), dice.uniform(3.5, 6.0))
	else:
		for x, z, p in scatter(70, 9, lambda p: p[1] + 30, 12, 130):
			away = min(math.hypot(x - q[0], z - q[2]) for q in places)
			# Far from the track, the towers rise above it.
			prop(dice.choice(["Tower1", "Tower2", "Tower3"]), x, p[1] + dice.uniform(-26, -6) + max(0, away - 35) * dice.uniform(0.1, 0.5), z, dice.uniform(0.9, 1.5), dice.choice([0, 90, 180, 270]))
		for distance in range(70, int(level.end) - 20, 90):
			if all(course.at(distance + d)["deck"] for d in (-4, 4)) and not any(kind in ("Hammer", "JumpPad") and abs(d - distance) < 12 for kind, d, _, _ in level.things):
				entity("Hoop", "Scenery", Transform=at(course.point(distance, 0, 1.0), course.rotation(distance), 1.12), Mesh=model("Hoop"))
	if level.world != "Night":
		for x, z, p in scatter(16, 7, lambda p: p[1] + 40, 30, 130):
			prop(dice.choice(["Cloud1", "Cloud2"]), x, p[1] + dice.uniform(-8, 24), z, dice.uniform(0.9, 2.0))


def write_level(level):
	world = WORLDS[level.world]
	command("scene.new", name=level.name, empty=True)
	command("scene.settings", Physics={"Gravity": [0, -20, 0]}, Renderer={"ShadowDistance": 90})
	# First, so that its OnUpdate runs before those of the things it keeps the time for.
	entity("Level", Script=script("Level", Track=level.name, Par=level.par, Cruise=level.cruise))
	write_sky(world)
	entity("Camera", Transform={"Translation": [0, 4.5, 8]}, Camera={"FOV": 62, "Near": 0.2, "Far": 900}, AudioListener={}, Script=script("FollowCamera"))
	write_ball(level.world == "Night")
	write_bursts()
	write_track(level)
	write_things(level)
	write_scenery(level)
	write_hud(level)
	entity("Music", AudioSource={"Clip": f"Assets/Music/{world['Music']}.opus", "Volume": 0.45, "Loop": True, "PlayOnStart": True, "Stream": True, "Bus": "Music"})
	command("scene.save", path=f"Assets/Scenes/{level.name}.bscene")


# --- Title ---------------------------------------------------------------------------------------------------------------

def write_title(levels):
	world = WORLDS["Coast"]
	stage = Level("Title", "Skyroll", "Coast", 0, seed=21)
	stage.straight(46).curve(100, 44, -2).coins(8, 70, 0, 2)
	stage.curve(-120, 40, 2).coins(8, 80, 1, -2)
	stage.finish()
	command("scene.new", name="Title", empty=True)
	command("scene.settings", Renderer={"ShadowDistance": 90})
	entity("Title", Script=script("Title"))
	write_sky(world)
	# The ball is to the right of the menu, with the track leading away behind it.
	entity("Camera", Transform=at((-1.3, 1.35, 1.4), (-4, -14, 0)), Camera={"FOV": 46, "Near": 0.1, "Far": 900}, AudioListener={})
	entity("BallLook", Transform=at((0.05, 0.5, -2.2)), Mesh={"Mesh": "builtin://Sphere"}, Material={"Material": "Assets/Materials/BallComet.bmaterial"})
	write_track(stage, False)
	entity("Coins")
	for kind, distance, side, _ in stage.things:
		entity("Coin", "Coins", Transform=at(stage.course.point(distance, side, 0.85), stage.course.rotation(distance)), Mesh=model("Coin"))
	write_scenery(stage)
	entity("Music", AudioSource={"Clip": "Assets/Music/Title.opus", "Volume": 0.5, "Loop": True, "PlayOnStart": True, "Bus": "Music"})

	entity("Status", UIRect={"AnchorMin": [0, 0], "AnchorMax": [1, 1], "Size": [-56, -48]})
	entity("PursePlate", "Status", UIRect=rect((1, 0), (0, 0), (230, 76)), UIImage=panel(INK))
	entity("PurseIcon", "PursePlate", UIRect=rect((0, 0.5), (12, 0), (56, 56)), UIImage={"Texture": "Assets/Textures/Coin.png"})
	text("Purse", "PursePlate", (0, 0.5), (82, 0), (136, 60), 42, "0", "Left")
	entity("StarPlate", "Status", UIRect=rect((1, 0), (-250, 0), (230, 76)), UIImage=panel(INK))
	entity("StarIcon", "StarPlate", UIRect=rect((0, 0.5), (12, 0), (56, 56)), UIImage={"Texture": "Assets/Textures/Star.png", "Color": [1, 0.78, 0.16, 1]})
	text("StarCount", "StarPlate", (0, 0.5), (82, 0), (140, 60), 42, "0", "Left")

	entity("MainPanel", UIRect=rect((0, 0.5), (110, 0), (640, 900)))
	text("Logo", "MainPanel", (0, 0), (0, 30), (760, 190), 168, "Skyroll", "Left", (1, 0.85, 0.3, 1))
	text("Subtitle", "MainPanel", (0, 0), (8, 206), (640, 50), 38, "Keep it rolling!", "Left")
	for i, (name, label, method, color) in enumerate((("PlayButton", "Play", "OnPlay", (0.05, 0.48, 0.95, 1)), ("LevelsButton", "Levels", "OnLevels", (0.95, 0.35, 0.12, 1)),
			("BallsButton", "Balls", "OnBalls", (0.55, 0.25, 0.9, 1)), ("SettingsButton", "Settings", "OnSettings", GRAY), ("QuitButton", "Quit", "OnQuit", GRAY))):
		button(name, "MainPanel", label, (0, 0), (0, 300 + i * 112), (440, 94), "Title", method, color, 44)

	def page(name, title, width, height=900, anchor=(0, 0.5), x=70):
		entity(f"{name}Panel", UIRect=rect(anchor, (x, 20), (width, height), Visible=False), UIImage=panel((0.04, 0.09, 0.3, 0.9), 1.3))
		text(f"{name}Title", f"{name}Panel", (0, 0), (44, 22), (700, 84), 64, title, "Left", (1, 0.85, 0.3, 1))
		button(f"{name}Back", f"{name}Panel", "Back", (1, 0), (-36, 26), (190, 76), "Title", "OnBack", GRAY, 36)

	page("Levels", "Levels", 1180)
	colors = {"Coast": (0.9, 0.3, 0.13, 1), "Candy": (0.93, 0.3, 0.55, 1), "Night": (0.42, 0.45, 1.0, 1)}
	for i, level in enumerate(levels):
		row, column, n = i // 3, i % 3, i + 1
		if column == 0:
			text(f"World{row + 1}", "LevelsPanel", (0, 0), (46, 120 + row * 258), (700, 44), 34, WORLDS[level.world]["Title"], "Left", (0.75, 0.87, 1, 1))
		card = f"Level{n}"
		button(card, "LevelsPanel", "", (0, 0), (40 + column * 370, 166 + row * 258), (356, 196), "Title", "OnLevel", colors[level.world])
		text(f"LevelNumber{n}", card, (0, 0), (22, 12), (90, 76), 64, str(n), "Left")
		entity(f"LevelLock{n}", card, UIRect=rect((0, 0), (16, 14), (72, 72)), UIImage={"Texture": "Assets/Textures/Lock.png", "Color": [1, 1, 1, 0.85]})
		text(f"LevelName{n}", card, (0, 1), (22, -14), (320, 46), 34, level.title, "Left")
		text(f"LevelTime{n}", card, (1, 0), (-20, 76), (160, 40), 30, "", "Right", (1, 0.95, 0.8, 1))
		for star in range(3):
			entity(f"LevelStar{n}_{star + 1}", card, UIRect=rect((1, 0), (-16 - (2 - star) * 62, 14), (58, 58)), UIImage={"Texture": "Assets/Textures/Star.png", "Color": [0.08, 0.1, 0.22, 0.6]})

	page("Balls", "Balls", 820)
	for i, (name, price, _) in enumerate(SKINS):
		n, card = i + 1, f"Skin{i + 1}"
		button(card, "BallsPanel", "", (0, 0), (40 + i % 2 * 378, 140 + i // 2 * 182), (362, 164), "Title", "OnSkin", (0.2, 0.28, 0.72, 1))
		text(f"SkinName{n}", card, (0, 0), (26, 20), (310, 60), 46, name, "Left")
		entity(f"SkinCoin{n}", card, UIRect=rect((0, 1), (24, -20), (48, 48)), UIImage={"Texture": "Assets/Textures/Coin.png"})
		text(f"SkinPrice{n}", card, (1, 1), (-26, -18), (230, 52), 38, str(price), "Right")

	page("Settings", "Settings", 760, 480)
	for i, (name, label, method) in enumerate((("MusicSlider", "Music", "OnMusic"), ("SoundSlider", "Sound", "OnSound"))):
		text(f"{name}Label", "SettingsPanel", (0, 0), (48, 160 + i * 140), (300, 50), 40, label, "Left")
		entity(name, "SettingsPanel", UIRect=rect((0, 0), (48, 216 + i * 140), (660, 36)), UISlider={"Value": 0.7, "Min": 0, "Max": 1, "Step": 0.05, "HandleWidth": 30, "TrackColor": [0.02, 0.04, 0.14, 1],
			"FillColor": [1, 0.75, 0.15, 1], "HandleColor": [1, 1, 1, 1], "Target": "Title", "OnValueChanged": method}, UIFocusRing={"Color": [1, 0.85, 0.3, 1], "Thickness": 5})
	command("scene.save", path="Assets/Scenes/Title.bscene")


def main():
	if "--assets" in sys.argv:
		import pictures
		import sounds
		models.build(ASSETS / "Models")
		sounds.build(ASSETS / "Audio")
		pictures.skies(ASSETS / "Textures")
		pictures.interface(ASSETS / "Textures")
	write_materials()
	command("project.set", inputActions={"Actions": [
		{"Name": "Steer", "Type": "Axis", "Bindings": [{"Key": "D"}, {"Key": "A", "Scale": -1}, {"Key": "Right"}, {"Key": "Left", "Scale": -1}, {"GamepadAxis": "LeftX", "DeadZone": 0.12}]},
		{"Name": "Throttle", "Type": "Axis", "Bindings": [{"Key": "W"}, {"Key": "S", "Scale": -1}, {"Key": "Up"}, {"Key": "Down", "Scale": -1}, {"GamepadAxis": "RightTrigger"}, {"GamepadAxis": "LeftTrigger", "Scale": -1}]},
		{"Name": "Jump", "Type": "Button", "Bindings": [{"Key": "Space"}, {"MouseButton": "Right"}, {"GamepadButton": "A"}]},
		{"Name": "Pause", "Type": "Button", "Bindings": [{"Key": "Escape"}, {"GamepadButton": "Start"}]}]})
	command("project.set", fixedTimestep=1 / 120, interpolatePhysics=True, version="1.0.0")
	levels = [make() for make in LEVELS]
	write_lists(levels)
	write_title(levels)
	for level in levels:
		print(f"{level.name}: {level.end:.0f} m, {sum(thing[0] == 'Coin' for thing in level.things)} coins")
		write_level(level)
	command("project.set", startScene="Assets/Scenes/Title.bscene", icon="Assets/Textures/Icon.png")
	(ROOT / "build_scene.json").write_text("[\n" + ",\n".join("\t" + json.dumps(request) for request in requests) + "\n]\n")


if __name__ == "__main__":
	main()
