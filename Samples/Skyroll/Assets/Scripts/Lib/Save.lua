-- What the game remembers: coins, balls, the best of every level, and the settings. Kept across scenes, and on disk.
local Levels = require("Assets.Scripts.Lib.Levels")
local Skins = require("Assets.Scripts.Lib.Skins")
local Save = {}

local Version = 1

local function Fresh()
	return { Version = Version, Coins = 0, Skin = Skins[1].Name, Owned = { [Skins[1].Name] = true }, Levels = {}, Music = 0.7, Sound = 0.9 }
end

-- Checks all that the game reads, down to each level: one bad value would stop the title screen at every start.
local function Valid(data)
	if type(data) ~= "table" or data.Version ~= Version or type(data.Owned) ~= "table" or type(data.Levels) ~= "table" then return false end
	for _, name in ipairs({ "Coins", "Music", "Sound" }) do
		if type(data[name]) ~= "number" then return false end
	end
	for _, best in pairs(data.Levels) do
		if type(best) ~= "table" or type(best.Stars) ~= "number" or type(best.Time) ~= "number" or type(best.Coins) ~= "number" then return false end
	end
	return Save.FindSkin(data.Skin) ~= nil and data.Owned[data.Skin] == true
end

function Save.FindSkin(name)
	for _, skin in ipairs(Skins) do if skin.Name == name then return skin end end
end

function Save.Get()
	if not Save.Data then
		local stored = Storage.Get("Progress")
		if stored ~= nil and not Valid(stored) then Log.Warn("Skyroll: the saved game cannot be read, so a new one begins") end
		Save.Data = Valid(stored) and stored or Fresh()
	end
	return Save.Data
end

function Save.Write()
	Storage.Set("Progress", Save.Get())
	local ok, reason = Storage.Save()
	if not ok then Log.Warn("Skyroll: progress was not saved: " .. tostring(reason)) end
	return ok
end

function Save.Forget()
	Save.Data = Fresh()
	return Save.Write()
end

function Save.ApplySound()
	local data = Save.Get()
	Audio.SetBusVolume("Music", data.Music)
	Audio.SetBusVolume("SFX", data.Sound)
	Audio.SetBusVolume("UI", data.Sound)
end

-- The number of the level whose scene this is, or nil.
function Save.LevelNumber(name)
	for i, level in ipairs(Levels) do if level.Name == name then return i end end
end

-- A level opens when the one before it is finished.
function Save.IsOpen(number)
	return number == 1 or (Levels[number] ~= nil and Save.Get().Levels[Levels[number - 1].Name] ~= nil)
end

-- The first open level that is not finished yet, or else the first one.
function Save.NextLevel()
	for i, level in ipairs(Levels) do if not Save.Get().Levels[level.Name] then return i end end
	return 1
end

function Save.Stars()
	local stars = 0
	for _, level in ipairs(Levels) do stars = stars + ((Save.Get().Levels[level.Name] or {}).Stars or 0) end
	return stars
end

-- Keeps the best stars, time and coins, each on its own, and puts the coins into the purse. Tells whether the time is a new best.
function Save.Finished(name, result)
	local data = Save.Get()
	local best = data.Levels[name]
	local record = best ~= nil and result.Time < best.Time
	best = best or { Stars = 0, Time = math.huge, Coins = 0 }
	data.Levels[name] = { Stars = math.max(best.Stars, result.Stars), Time = math.min(best.Time, result.Time), Coins = math.max(best.Coins, result.Coins) }
	data.Coins = data.Coins + result.Coins
	Save.Write()
	return record
end

-- Puts a ball on, buying it first if need be: "Worn", "Bought", or "Poor".
function Save.Wear(name)
	local data, skin = Save.Get(), Save.FindSkin(name)
	local bought = false
	if not data.Owned[name] then
		if data.Coins < skin.Price then return "Poor" end
		data.Coins, data.Owned[name], bought = data.Coins - skin.Price, true, true
	end
	data.Skin = name
	Save.Write()
	return bought and "Bought" or "Worn"
end

return Save
