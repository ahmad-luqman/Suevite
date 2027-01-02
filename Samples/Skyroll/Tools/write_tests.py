#!/usr/bin/env python3
"""Writes the gameplay tests, batches that `suevite batch` runs: test_game.json (the controls and the rules, through real input) and
one per level that the bot plays (TestBot.lua).

  python3 Tools/write_tests.py"""

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WORLD = "local w = require('Assets.Scripts.Lib.World') local ball, level = w.Ball, w.Level "


class Batch:
	def __init__(self): self.requests = []

	def add(self, name, command, /, **params):
		self.requests.append({"id": name, "command": command, "params": params})
		return self

	def step(self, name, frames): return self.add(name, "play.step", frames=frames, assertNoErrors=True)

	def lua(self, name, code): return self.add(name, "lua.exec", code=code)

	def check(self, name, condition, shown="''", before=""):
		"""Fails, saying what `shown` was, unless the condition holds."""
		return self.lua(name, f"{WORLD}{before} assert({condition}, '{name}: ' .. tostring({shown}))")

	def key(self, name, key, down): return self.add(name, "input.key", key=key, down=down)

	def press(self, name, key, frames=2):
		return self.key(f"{name}-down", key, True).step(name, frames).key(f"{name}-up", key, False).step(f"{name}-after", 1)

	def write(self, name):
		(ROOT / name).write_text("[\n" + ",\n".join("\t" + json.dumps(request) for request in self.requests) + "\n]\n")


def start(batch, level, tag="start"):
	batch.add(f"{tag}-open", "scene.open", path=f"Assets/Scenes/{level}.bscene").add(f"{tag}-play", "play.start").step(f"{tag}-first-frame", 1)


def game():
	batch = Batch()
	start(batch, "CoralCoast")
	batch.add("valid", "project.validate", assertValid=True)
	batch.step("countdown", 100).check("waits-for-the-start", "level.State == 'Ready' and ball.Distance < 5", "ball.Distance")
	batch.step("go", 110).check("rolls-by-itself", "level.State == 'Run' and ball.Speed > 12 and ball.Speed < 16", "ball.Speed")
	batch.key("right", "D", True).step("steering", 14).key("right-up", "D", False).check("steers-right", "ball.Side > 0.8", "ball.Side")
	batch.key("left", "Left", True).step("steering-back", 40).key("left-up", "Left", False).check("steers-left", "ball.Side < -0.4", "ball.Side")
	batch.press("jump", "Space").step("rising", 22).check("jumps", "ball.Height > 1.5 and ball.Airborne > 0.2", "ball.Height")
	batch.press("jump-in-the-air", "Space").step("falling", 52).check("lands", "ball.Airborne == 0 and ball.Height < 0.1", "ball.Height")
	batch.key("brake", "S", True).step("braking", 60).check("brakes", "ball.Speed < 9", "ball.Speed").key("brake-up", "S", False)
	batch.key("faster", "W", True).step("speeding", 90).check("speeds-up", "ball.Speed > 17", "ball.Speed").key("faster-up", "W", False)
	batch.check("counts-coins", "level.Collected > 0 and level.Collected + #level.Coins == level.CoinCount", "level.Collected")
	# A gamepad and a dragged mouse do the same.
	batch.lua("to-a-straight", f"{WORLD}ball:PlaceAt(6)").add("pad", "input.gamepad", connected=True, axis="LeftX", value=1).step("pad-steering", 20).check("pad-steers", "ball.Side > 0.8", "ball.Side")
	batch.add("pad-gone", "input.gamepad", connected=False)
	batch.lua("back-to-the-straight", f"{WORLD}ball:PlaceAt(6)").add("mouse-rests", "input.mouse", position=[900, 500]).step("mouse-seen", 1).add("mouse-held", "input.mouse", button="Left", down=True).step("mouse-grips", 1)
	batch.add("mouse-dragged", "input.mouse", position=[780, 500]).step("dragging", 20).check("mouse-steers", "ball.Side < -0.8", "ball.Side").add("mouse-let-go", "input.mouse", button="Left", down=False)
	# Over the edge, and back at the start.
	batch.lua("over-the-edge", f"{WORLD}Before = level.Time local p, _, r = ball.Track:Frame(ball.Distance) ball.Entity.WorldPosition = p + r * 9")
	batch.step("lost", 75).check("falls", "level.Falls == 1 and ball.Lost", "level.Falls").step("returned", 45)
	batch.check("returns-to-the-start", "not ball.Lost and ball.Distance < 20 and level.Time > Before", "ball.Distance")
	# A checkpoint moves the place to return to.
	batch.lua("before-the-checkpoint", f"{WORLD}ball:PlaceAt(level.Line.Checkpoints[1] - 5)").step("through-the-checkpoint", 70).check("checkpoint", "level.Checkpoint == 1", "level.Checkpoint")
	batch.lua("over-the-edge-again", f"{WORLD}local p, _, r = ball.Track:Frame(ball.Distance) ball.Entity.WorldPosition = p - r * 9").step("lost-again", 120)
	batch.check("returns-to-the-checkpoint", "level.Falls == 2 and ball.Distance > level.Line.Checkpoints[1] - 1 and ball.Distance < level.Line.Checkpoints[1] + 25", "ball.Distance")
	# What stands on the track.
	find = "local function Find(name) for _, e in ipairs(Scene.GetEntitiesWith('Mesh')) do if e.Name == name then return e, ball.Track:Locate(e.WorldPosition) end end end "
	batch.lua("before-the-crates", f"{WORLD}{find}local crate, d = Find('Crate') Crate, CrateFrom = crate, crate.WorldPosition ball:PlaceAt(d - 8)").step("through-the-crates", 90)
	batch.check("crates-fly", "Crate.WorldPosition:Distance(CrateFrom) > 1.5 and ball.Speed > 8", "ball.Speed")
	batch.lua("before-the-boost", f"{WORLD}{find}local _, d = Find('BoostPad') ball:PlaceAt(d - 6)").step("over-the-boost", 70).check("boost", "ball.Speed > 21", "ball.Speed")
	batch.lua("before-the-jump-pad", f"{WORLD}{find}local _, d = Find('JumpPad') ball:PlaceAt(d - 6) Highest = 0").step("onto-the-jump-pad", 75)
	batch.check("jump-pad", "ball.Airborne > 0.1 and ball.Height > 1", "ball.Height").step("across", 75).check("leap-lands", "ball.Airborne < 0.1 and not ball.Lost", "ball.Distance")
	batch.lua("before-the-bumper", f"{WORLD}for _, h in pairs(w.Hazards) do if h.Kick and h.Side < 0 then ball:PlaceAt(h.Distance - 5) local _, _, r = ball.Track:Frame(h.Distance - 5) ball.Entity.WorldPosition = ball.Entity.WorldPosition + r * h.Side Bumped = h end end")
	batch.step("into-the-bumper", 45).lua("bumped", f"{WORLD}assert(Bumped.Squash or ball.Distance > Bumped.Distance - 4, 'the bumper did nothing')")
	batch.check("hammer-swings", "true", before="for _, h in pairs(w.Hazards) do if h.Swing then Hammer, HammerAt = h, h:Blocks(w.Clock) end end").step("hammer-time", 30)
	batch.check("hammer-swung", "math.abs(Hammer:Blocks(w.Clock) - HammerAt) > 0.5", "HammerAt")
	# The pause menu holds everything, and Enter goes on.
	batch.press("pause", "Escape").check("paused", "level.Paused and Time.GetScale() == 0 and Scene.FindEntityByName('PausePanel'):GetComponent('UIRect').Visible", "level.Paused", "Before = level.Time")
	batch.step("holding", 30).check("held", "level.Time == Before", "level.Time").press("resume", "Enter").check("resumed", "not level.Paused and Time.GetScale() == 1", "level.Paused")
	batch.press("pause-again", "Escape").press("to-start-again", "Down").press("start-again", "Enter").step("starting-again", 5)
	batch.check("starts-again", "level.State == 'Ready' and level.Falls == 0 and level.Collected == 0 and Time.GetScale() == 1", "level.State")
	batch.write("test_game.json")


def level(name, file, seconds, stars, falls):
	"""The bot plays a level through; seconds: how long it may take."""
	batch = Batch()
	start(batch, name)
	batch.lua("bot", "Bot = require('TestBot') Bot.Start()")
	for i in range(int(seconds / 5) + 1):
		batch.step(f"play-{i + 1}", 300).lua(f"progress-{i + 1}", "return Bot.Progress()")
	batch.check("finished", "Bot.Done", "Bot.Progress()")
	batch.check("stars", f"Bot.Done.Stars >= {stars} and Bot.Done.Falls <= {falls}", "'stars ' .. Bot.Done.Stars .. ', time ' .. Bot.Done.Time .. ', coins ' .. Bot.Done.Coins .. ', ' .. Bot.Progress()")
	batch.check("result-shows", "Scene.FindEntityByName('ResultPanel'):GetComponent('UIRect').Visible and ball.Frozen and ball.Speed < 1", "ball.Speed")
	batch.write(file)


game()
level("CoralCoast", "test_coral_coast.json", 60, 3, 0)
