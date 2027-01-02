#!/usr/bin/env python3
"""Writes the gameplay tests, batches that `suevite batch` runs: test_game.json (the controls and the rules), test_title.json (the
menus, the shop and the saved game), both through real input, one per level that the bot plays
(TestBot.lua), and test_playthrough.json (the whole game in one session).

  python3 Tools/write_tests.py"""

import json
from pathlib import Path

from levels import LEVELS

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


def title():
	"""The menus, the shop, the saved game and the way from one level to the next, with the keys of a player."""
	batch = Batch()
	text = "local function Text(name) return Scene.FindEntityByName(name):GetComponent('UIText').Text end local function Seen(name) return Scene.FindEntityByName(name):GetComponent('UIRect').Visible end local save = require('Assets.Scripts.Lib.Save') "
	start(batch, "Title", "forget")
	batch.lua("forget", "Storage.Clear() assert(Storage.Save())").add("forgotten", "play.stop").add("play", "play.start").step("title", 3)
	batch.add("valid", "project.validate", assertValid=True)
	titled = lambda name, condition, shown="''": batch.lua(name, f"{text} assert({condition}, '{name}: ' .. tostring({shown}))")
	titled("only-the-first-is-open", "Seen('MainPanel') and not Seen('LevelsPanel') and not Seen('LevelLock1') and Seen('LevelLock2') and not Scene.FindEntityByName('Level2'):GetComponent('UIButton').Interactable")
	batch.press("play-button", "Enter").step("level-loads", 10)
	batch.lua("first-level", "assert(Scene.GetName() == 'CoralCoast', Scene.GetName())")
	# To the last meters, with every coin.
	batch.step("countdown", 200).lua("nearly-there", f"{WORLD}level.Collected = 70 ball:PlaceAt(level.Line.Finish - 4)").step("over-the-line", 300)
	batch.check("finished", "level.State == 'Done' and level.Result.Stars == 3", "level.State")
	titled("result", "Seen('ResultPanel')").press("next", "Enter").step("next-loads", 10)
	batch.lua("second-level", "assert(Scene.GetName() == 'PalmSlalom', Scene.GetName())")
	batch.step("second-countdown", 20).press("pause", "Escape").press("down", "Down").press("down-again", "Down").press("to-the-levels", "Enter").step("title-loads", 10)
	titled("levels-page", "Scene.GetName() == 'Title' and Seen('LevelsPanel') and not Seen('MainPanel') and Time.GetScale() == 1")
	titled("second-is-open", "not Seen('LevelLock2') and Seen('LevelLock3') and Text('StarCount') == '3/27' and Text('Purse') == '70'", "Text('Purse')")
	batch.press("back", "Escape")
	titled("main-again", "Seen('MainPanel') and Text('PlayButton') == 'Play level 2'", "Text('PlayButton')")
	batch.press("to-levels", "Down").press("to-balls", "Down").press("balls", "Enter")
	titled("shop", "Seen('BallsPanel') and Text('SkinPrice1') == 'In use' and Text('SkinPrice2') == '60'", "Text('SkinPrice2')")
	batch.press("to-the-melon", "Right").press("buy-the-melon", "Enter")
	titled("bought", "Text('SkinPrice2') == 'In use' and Text('SkinPrice1') == 'Yours' and Text('Purse') == '10'", "Text('Purse')")
	batch.press("to-the-ladybug", "Down").press("too-dear", "Enter")
	titled("not-bought", "Text('Purse') == '10' and save.Get().Skin == 'Melon' and not save.Get().Owned.Ladybug", "save.Get().Skin")
	batch.press("leave-the-shop", "Escape")
	for i in range(3):
		batch.press(f"to-settings-{i}", "Down")
	batch.press("settings", "Enter").lua("music-before", "MusicBefore = Audio.GetBusVolume('Music')").press("quieter", "Left").press("quieter-still", "Left")
	titled("quieter", "Seen('SettingsPanel') and Audio.GetBusVolume('Music') < MusicBefore - 0.05", "Audio.GetBusVolume('Music')")
	batch.press("keep-settings", "Escape").lua("kept", "Storage.Set('Before', Audio.GetBusVolume('Music')) assert(Storage.Save())")
	# Another day.
	batch.add("quit", "play.stop").add("play-again", "play.start").step("title-again", 3)
	titled("remembered", "Text('Purse') == '10' and Text('SkinPrice2') == 'In use' and math.abs(Audio.GetBusVolume('Music') - Storage.Get('Before')) < 0.001", "Text('Purse')")
	batch.press("play-on", "Enter").step("second-again", 10)
	batch.lua("wears-the-melon", "assert(Scene.GetName() == 'PalmSlalom' and Scene.FindEntityByName('BallLook'):GetComponent('Material').Material:find('BallMelon'), Scene.GetName())")
	# The last level leads back to the title.
	batch.lua("to-the-last", "Scene.Load('Assets/Scenes/Skyline.bscene')").step("last-countdown", 220).lua("nearly-done", f"{WORLD}ball:PlaceAt(level.Line.Finish - 4)").step("over-the-last-line", 200)
	titled("all-done", "Text('ResultFirst') == 'To the title'", "Text('ResultFirst')").press("the-end", "Enter").step("the-title", 10)
	batch.lua("back-at-the-title", "assert(Scene.GetName() == 'Title', Scene.GetName())")
	# A saved game that makes no sense is left aside.
	batch.lua("spoil", "Storage.Set('Progress', { Version = 1, Coins = 'many' }) assert(Storage.Save())").add("quit-again", "play.stop").add("play-spoiled", "play.start").step("title-spoiled", 3)
	titled("begins-anew", "Text('Purse') == '0' and Seen('LevelLock2')", "Text('Purse')")
	# Nor is one that is right but for a single level, or that wears a ball nobody bought.
	for name, change in (("half-a-level", "data.Levels = { CoralCoast = { Stars = 1 } }"), ("no-level", "data.Levels = { CoralCoast = 3 }"), ("stolen-ball", "data.Skin = 'Crown'")):
		batch.lua(f"spoil-{name}", f"{text} local data = save.Get() data.Coins = 5 {change} assert(save.Write())")
		batch.add(f"quit-{name}", "play.stop").add(f"play-{name}", "play.start").step(f"title-{name}", 3)
		titled(f"anew-after-{name}", "Text('Purse') == '0' and Seen('LevelLock2') and Text('SkinPrice1') == 'In use'", "Text('Purse')")
	batch.write("test_title.json")


def level(name):
	"""The bot plays a level through, at 30 frames per second, for all three stars and without a fall."""
	batch = Batch()
	start(batch, name.name)
	batch.lua("bot", "Bot = require('TestBot') Bot.Start()")
	for i in range(int((name.par + 6) / 5) + 1):
		batch.add(f"play-{i + 1}", "play.step", frames=150, dt=1 / 30, assertNoErrors=True).lua(f"progress-{i + 1}", "return Bot.Progress()")
	batch.check("finished", "Bot.Done", "Bot.Progress()")
	batch.check("stars", "Bot.Done.Stars == 3 and Bot.Done.Falls == 0", "'stars ' .. Bot.Done.Stars .. ', time ' .. Bot.Done.Time .. ', coins ' .. Bot.Done.Coins .. ', ' .. Bot.Progress()")
	batch.check("result-shows", "Scene.FindEntityByName('ResultPanel'):GetComponent('UIRect').Visible and ball.Frozen and ball.Speed < 1", "ball.Speed")
	batch.write(f"test_{name.name.lower()}.json")


def playthrough(levels):
	"""A whole game in one session: from a new one through the menus and all nine levels to the title with every star, and a ball bought
	with what the bot collected."""
	batch = Batch()
	start(batch, "Title", "forget")
	batch.lua("forget", "Storage.Clear() assert(Storage.Save())").add("forgotten", "play.stop").add("play", "play.start").step("title", 3).press("play-button", "Enter")
	for number, made in enumerate(levels, 1):
		name = made.name
		batch.step(f"{name}-loads", 10).lua(f"{name}-open", f"assert(Scene.GetName() == '{name}', Scene.GetName())")
		batch.lua(f"{name}-bot", "Bot = Bot or require('TestBot') Bot.Log = {} Bot.Start()")
		for i in range(int((made.par + 6) / 5) + 1):
			batch.add(f"{name}-play-{i + 1}", "play.step", frames=150, dt=1 / 30, assertNoErrors=True).lua(f"{name}-progress-{i + 1}", "return Bot.Progress()")
		batch.check(f"{name}-finished", "Bot.Done and Bot.Done.Stars == 3", "Bot.Progress()")
		batch.lua(f"{name}-saved", f"local save = require('Assets.Scripts.Lib.Save') assert(save.Stars() == {number * 3}, save.Stars())")
		batch.press(f"{name}-next", "Enter")
	text = "local function Text(name) return Scene.FindEntityByName(name):GetComponent('UIText').Text end local save = require('Assets.Scripts.Lib.Save') "
	batch.step("the-title", 10).lua("every-star", text + "assert(Scene.GetName() == 'Title' and Text('StarCount') == '27/27', Scene.GetName())")
	batch.lua("purse", text + "Purse = save.Get().Coins assert(Purse >= 450 and Text('Purse') == tostring(Purse), Purse)")
	batch.press("to-levels", "Down").press("to-balls", "Down").press("balls", "Enter")
	for i in range(3):
		batch.press(f"down-{i + 1}", "Down")
	batch.press("buy-the-neon", "Enter")
	batch.lua("bought", text + "assert(save.Get().Skin == 'Neon' and save.Get().Coins == Purse - 450, save.Get().Skin .. ' ' .. save.Get().Coins)")
	batch.write("test_playthrough.json")


game()
title()
playthrough([make() for make in LEVELS])
for make in LEVELS:
	level(make())
