-- The title screen: the main menu, the choice of levels, the shop for balls and the settings, over a ball that turns in the sun.
local Save = require("Assets.Scripts.Lib.Save")
local Levels = require("Assets.Scripts.Lib.Levels")
local Skins = require("Assets.Scripts.Lib.Skins")
local World = require("Assets.Scripts.Lib.World")
local Title = {}


local Gold, Dull = { 1, 0.78, 0.16, 1 }, { 0.08, 0.1, 0.22, 0.6 }
local Panels = { "Main", "Levels", "Balls", "Settings" }

local function Need(name)
	local entity = Scene.FindEntityByName(name)
	if not entity then error("Title: the scene has no entity named '" .. name .. "'", 2) end
	return entity
end

local function Text(name, text) Need(name):SetComponent("UIText", { Text = text }) end
local function Show(name, visible) Need(name):SetComponent("UIRect", { Visible = visible }) end
local function Click() Audio.PlayOneShot("Assets/Audio/Click.wav", nil, 0.6, "UI") end

function Title:OnCreate()
	Time.SetScale(1)
	Save.ApplySound()
	local data = Save.Get()
	Need("MusicSlider"):SetComponent("UISlider", { Value = data.Music })
	Need("SoundSlider"):SetComponent("UISlider", { Value = data.Sound })
	self.Ball, self.Turn = Need("BallLook"), 0
	self:Wear(data.Skin)
	self:Refresh()
	-- A level leads back to the page of the levels.
	self:Open(World.TitlePanel or "Main")
	World.TitlePanel = nil
end

function Title:Wear(name)
	self.Ball:SetComponent("Material", { Material = Save.FindSkin(name).Material })
end

-- Everything that depends on the progress.
function Title:Refresh()
	local data = Save.Get()
	Text("Purse", tostring(data.Coins))
	Text("StarCount", Save.Stars() .. "/" .. #Levels * 3)
	local next = Save.NextLevel()
	Text("PlayButton", data.Levels[Levels[1].Name] and ("Play level " .. next) or "Play")
	for i, level in ipairs(Levels) do
		local best, open = data.Levels[level.Name], Save.IsOpen(i)
		Need("Level" .. i):SetComponent("UIButton", { Interactable = open })
		Show("LevelLock" .. i, not open)
		Show("LevelNumber" .. i, open)
		Text("LevelTime" .. i, best and World.Clocked(best.Time) or "")
		for star = 1, 3 do
			Need("LevelStar" .. i .. "_" .. star):SetComponent("UIImage", { Color = best and best.Stars >= star and Gold or Dull })
		end
	end
	for i, skin in ipairs(Skins) do
		local owned = data.Owned[skin.Name]
		Text("SkinPrice" .. i, data.Skin == skin.Name and "In use" or owned and "Yours" or tostring(skin.Price))
		Show("SkinCoin" .. i, not owned)
		Need("SkinPrice" .. i):SetComponent("UIText", { Color = data.Skin == skin.Name and { 0.5, 1, 0.55, 1 } or (not owned and data.Coins < skin.Price) and { 1, 0.5, 0.45, 1 } or { 1, 1, 1, 1 } })
	end
end

function Title:Open(panel)
	self.Panel = panel
	for _, name in ipairs(Panels) do Show(name .. "Panel", name == panel) end
	local first = { Main = "PlayButton", Levels = "Level" .. Save.NextLevel(), Balls = "Skin1", Settings = "MusicSlider" }
	UI.SetFocus(Need(first[panel]))
end

function Title:OnUpdate(dt)
	if self.Panel ~= "Main" and (Input.IsKeyPressed("Escape") or Input.IsGamepadButtonPressed(0, "B")) then self:OnBack() end
	self.Turn = self.Turn + dt
	self.Ball.Rotation = Quat.AngleAxis(math.sin(self.Turn * 0.5) * 0.6, Vec3(0, 1, 0)) * Quat.AngleAxis(-self.Turn * 1.6, Vec3(1, 0, 0)) * Quat.AngleAxis(Math.Radians(90), Vec3(0, 0, 1))
end

function Title:OnPlay() self:Enter(Save.NextLevel()) end
function Title:OnLevels() Click() self:Open("Levels") end
function Title:OnBalls() Click() self:Open("Balls") end
function Title:OnSettings() Click() self:Open("Settings") end
function Title:OnQuit() Game.Quit() end

function Title:OnBack()
	Click()
	if self.Panel == "Settings" then Save.Write() end
	self:Open("Main")
end

function Title:Enter(number)
	Click()
	Scene.Load("Assets/Scenes/" .. Levels[number].Name .. ".bscene")
end

function Title:OnLevel(button)
	local number = tonumber(button.Name:match("%d+"))
	if Save.IsOpen(number) then self:Enter(number) end
end

function Title:OnSkin(button)
	local skin = Skins[tonumber(button.Name:match("%d+"))]
	local outcome = Save.Wear(skin.Name)
	Audio.PlayOneShot(outcome == "Poor" and "Assets/Audio/Deny.wav" or outcome == "Bought" and "Assets/Audio/Buy.wav" or "Assets/Audio/Click.wav", nil, 0.7, "UI")
	-- A ball too dear is at least shown.
	self:Wear(skin.Name)
	self:Refresh()
end

function Title:OnMusic(_, value)
	Save.Get().Music = value
	Save.ApplySound()
end

function Title:OnSound(_, value)
	Save.Get().Sound = value
	Save.ApplySound()
	Click()
end

return Title
