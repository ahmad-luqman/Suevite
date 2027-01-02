-- The rules of a level: the countdown, coins, checkpoints, falls, the finish with its stars, the pause menu and the HUD.
local World = require("Assets.Scripts.Lib.World")
local Track = require("Assets.Scripts.Lib.Track")
local Save = require("Assets.Scripts.Lib.Save")
local Levels = require("Assets.Scripts.Lib.Levels")
local Level = {}

Level.Properties = {
	Track = "",
	-- Seconds for the star of the clock, and the share of the coins for that of the coins.
	Par = 60.0, CoinShare = 0.8,
	-- The speed at which the ball rolls by itself.
	Cruise = 15.0,
	-- How long the countdown takes.
	Countdown = 2.4
}

local Gold, Dull = { 1, 0.78, 0.16, 1 }, { 0.1, 0.13, 0.25, 0.55 }

local function Need(name)
	local entity = Scene.FindEntityByName(name)
	if not entity then error("Level: the scene has no entity named '" .. name .. "'", 2) end
	return entity
end

local function Show(name, visible) Need(name):SetComponent("UIRect", { Visible = visible }) end

function Level:OnCreate()
	World.Reset()
	World.Level = self
	Save.ApplySound()
	Time.SetScale(1)
	self.Line = Track.Load(self.Track)
	self.State, self.Time, self.Falls, self.Collected, self.Checkpoint, self.Chain = "Ready", 0, 0, 0, 0, 0
	self.Left = self.Countdown
	self.Coins = {}
	for _, coin in ipairs(Need("Coins"):GetChildren()) do
		local place = coin.WorldPosition
		table.insert(self.Coins, { Entity = coin, Place = place, Distance = self.Line:Locate(place), Rest = coin.Rotation })
	end
	self.CoinCount = #self.Coins
	self.Texts = {}
	for _, name in ipairs({ "ResultPanel", "PausePanel" }) do Show(name, false) end
	self:Write("CoinText", "0/" .. self.CoinCount)
	self:Write("TimeText", World.Clocked(0))
	self.Veil, self.VeilTarget = 1, 0
end

-- Sets a text of the HUD, when it changes.
function Level:Write(name, text)
	if self.Texts[name] == text then return end
	self.Texts[name] = text
	Need(name):SetComponent("UIText", { Text = text })
end

-- A word in the middle of the screen.
function Level:Announce(text, seconds)
	self:Write("CountText", text)
	self.AnnounceLeft = seconds
end

function Level:Burst(name, place, count)
	local emitter = Need(name)
	emitter.WorldPosition = place
	emitter:EmitParticles(count)
end

function Level:Start(distance)
	local ball = World.Ball
	ball.Track, ball.Cruise, ball.Fast = self.Line, self.Cruise, self.Cruise + 4
	World.Ball:PlaceAt(distance)
	Scene.GetPrimaryCamera():GetScript():Snap()
end

function Level:OnUpdate(dt)
	World.Clock = World.Clock + dt
	local ball = World.Ball
	if not ball.Track then self:Start(4) end

	if self.State == "Ready" then
		local before = math.ceil(self.Left / 0.8)
		self.Left = self.Left - dt
		local now = math.ceil(self.Left / 0.8)
		if self.Left <= 0 then
			self.State, ball.Frozen = "Run", false
			self:Announce("GO!", 0.7)
			World.Sound("Go", nil, 0.7)
		elseif now ~= before or self.Texts.CountText == nil then
			self:Announce(tostring(now), 0.8)
			World.Sound("Count", nil, 0.7)
		end
	elseif self.State == "Run" then
		self.Time = self.Time + dt
		self:Write("TimeText", World.Clocked(self.Time))
		self:UpdateCheckpoints(ball)
	end
	self:UpdateCoins(ball, dt)
	if self.Returning then
		self.Returning = self.Returning - dt
		if self.Returning <= 0 then
			self.Returning = nil
			self:Start(self.Checkpoint > 0 and self.Line.Checkpoints[self.Checkpoint] or 4)
			self.VeilTarget = 0
		end
	end
end

-- What goes on while the game is paused, too.
function Level:OnLateUpdate()
	local step = math.min(0.05, Time.GetUnscaledDelta())
	if self.Veil ~= self.VeilTarget then
		local way = self.VeilTarget - self.Veil
		-- Clamped as a whole: rounding may step a little past the end, which the color would not take.
		self.Veil = Math.Clamp(self.Veil + Math.Clamp(way, -step * 4, step * 5), 0, 1)
		Need("Veil"):SetComponent("UIImage", { Color = { 1, 1, 1, self.Veil } })
	end
	if self.AnnounceLeft then
		self.AnnounceLeft = self.AnnounceLeft - Time.GetDelta()
		local shown = Math.Clamp(self.AnnounceLeft * 4, 0, 1)
		Need("CountText"):SetComponent("UIText", { Color = { 1, 1, 1, shown } })
		if self.AnnounceLeft <= 0 then self.AnnounceLeft = nil end
	end
	local done = self.State == "Done" and 1 or Math.Clamp(World.Ball.Distance / self.Line.Finish, 0, 1)
	if math.abs(done - (self.Shown or -1)) > 0.002 then
		self.Shown = done
		Need("ProgressBar"):SetComponent("UISlider", { Value = done })
	end
	if Input.IsActionPressed("Pause") and self.State ~= "Done" then
		if self.Paused then self:OnResume() else self:Pause() end
	end
end

function Level:UpdateCheckpoints(ball)
	if ball.Lost then return end
	if ball.Distance >= self.Line.Finish then return self:Finish() end
	local next = self.Line.Checkpoints[self.Checkpoint + 1]
	if next and ball.Distance >= next then
		self.Checkpoint = self.Checkpoint + 1
		self:Announce("CHECKPOINT", 1)
		World.Sound("Checkpoint", nil, 0.7)
		self:Burst("Confetti", ball.Entity.WorldPosition + Vec3(0, 1, 0), 40)
	end
end

function Level:UpdateCoins(ball, dt)
	local place = ball.Entity.WorldPosition
	self.ChainLeft = math.max(0, (self.ChainLeft or 0) - dt)
	if self.ChainLeft == 0 then self.Chain = 0 end
	local turn = Quat.AngleAxis(World.Clock * 3.2, Vec3(0, 1, 0))
	for i = #self.Coins, 1, -1 do
		local coin = self.Coins[i]
		local away = coin.Distance - ball.Distance
		if away > -12 and away < 90 then
			if self.State == "Run" and away < 4 and coin.Place:Distance(place) < 1.35 then
				self:Burst("Glitter", coin.Place, 8)
				coin.Entity:Destroy()
				table.remove(self.Coins, i)
				self.Collected, self.Chain, self.ChainLeft = self.Collected + 1, self.Chain + 1, 0.8
				self:Write("CoinText", self.Collected .. "/" .. self.CoinCount)
				World.Sound("Coin", nil, 0.45)
			else
				coin.Entity.Rotation = coin.Rest * turn
			end
		end
	end
end

-- The ball tells that it has fallen off.
function Level:OnFall()
	if self.State ~= "Run" then return end
	self.Falls = self.Falls + 1
	self.Returning, self.VeilTarget = 0.55, 1
	World.Sound("Fall", nil, 0.6)
end

function Level:Stars()
	local stars = { true, self.CoinCount > 0 and self.Collected >= math.ceil(self.CoinCount * self.CoinShare), self.Time <= self.Par }
	local count = 0
	for _, star in ipairs(stars) do if star then count = count + 1 end end
	return count, stars
end

function Level:Finish()
	self.State = "Done"
	World.Ball.Frozen = true
	World.Sound("Finish", nil, 0.9)
	local ball = World.Ball.Entity.WorldPosition
	for i = -1, 1 do self:Burst("Confetti", ball + World.Ball.Entity:GetRight() * (i * 3) + Vec3(0, 2, 0), 60) end
	local count, stars = self:Stars()
	self.Result = { Stars = count, Time = self.Time, Coins = self.Collected, Falls = self.Falls }
	self:Write("ResultTime", string.format("Time  %s   (star: %s)", World.Clocked(self.Time), World.Clocked(self.Par)))
	self:Write("ResultCoins", string.format("Coins  %d/%d   (star: %d)", self.Collected, self.CoinCount, math.ceil(self.CoinCount * self.CoinShare)))
	self:Write("ResultFalls", self.Falls == 0 and "No falls!" or ("Falls  " .. self.Falls))
	if Save.Finished(self.Track, self.Result) then self:Write("ResultTitle", "New best time!") end
	local number = Save.LevelNumber(self.Track)
	if number == #Levels then
		self:Write("ResultTitle", "You rolled them all!")
		Need("ResultFirst"):SetComponent("UIText", { Text = "To the title" })
	end
	Events.Emit("LevelDone", self.Result)
	self:StartCoroutine(function()
		Wait(1.1)
		for i = 1, 3 do Need("ResultStar" .. i):SetComponent("UIImage", { Color = Dull }) end
		Show("ResultPanel", true)
		UI.SetFocus(Need("ResultFirst"))
		-- The stars come in the order in which the panel names them.
		for i = 1, 3 do
			if stars[i] then
				Wait(0.35)
				Need("ResultStar" .. i):SetComponent("UIImage", { Color = Gold })
				World.Sound("Star", nil, 0.7)
			end
		end
	end)
end

function Level:Pause()
	self.Paused = true
	Time.SetScale(0)
	Show("PausePanel", true)
	UI.SetFocus(Need("PauseFirst"))
end

function Level:OnResume()
	self.Paused = false
	Time.SetScale(1)
	Show("PausePanel", false)
	UI.SetFocus(nil)
end

function Level:OnRetry() Scene.Load(Scene.GetPath()) end

function Level:OnNext()
	local number = Save.LevelNumber(self.Track)
	if number < #Levels then
		Scene.Load("Assets/Scenes/" .. Levels[number + 1].Name .. ".bscene")
	else
		Scene.Load("Assets/Scenes/Title.bscene")
	end
end

function Level:OnLevels()
	World.TitlePanel = "Levels"
	Scene.Load("Assets/Scenes/Title.bscene")
end

return Level
