-- The player's ball. It rolls along the track by itself; the player steers, speeds up, brakes and jumps. The body slides without
-- friction and this script accelerates it, so the same input does the same everywhere; what rolls is the picture of the ball.
local World = require("Assets.Scripts.Lib.World")
local Save = require("Assets.Scripts.Lib.Save")
local Ball = {}

Ball.Properties = {
	Cruise = 15.0,
	-- Speeds with the throttle fully forward, and back.
	Fast = 19.0, Slow = 7.0,
	SideSpeed = 8.5,
	JumpSpeed = 9.5,
	BoostSpeed = 27.0, BoostTime = 1.3,
	-- How far below the track a ball is lost.
	FallDepth = 7.0
}

local Radius = 0.5

function Ball:OnCreate()
	self.Look = Scene.FindEntityByName("BallLook")
	self.Look:SetComponent("Material", { Material = Save.FindSkin(Save.Get().Skin).Material })
	self.Trail = Scene.FindEntityByName("Trail")
	-- Only the night has one.
	self.Light = Scene.FindEntityByName("BallLight")
	self.Track = nil
	self.Distance, self.Side, self.Speed = 0, 0, 0
	self.Boost, self.Airborne, self.JumpWish, self.Flight = 0, 0, 0, 0
	self.Roll = Quat.AngleAxis(Math.Radians(90), Vec3(0, 0, 1))
	self.Frozen = true
	World.Ball = self
end

-- What the player wants. The test bot answers in the player's stead.
function Ball:ReadIntent()
	local steer = Input.GetAction("Steer")
	if Input.IsMouseButtonPressed("Left") then self.Grip = Input.GetMousePosition().x end
	if Input.IsMouseButtonDown("Left") and self.Grip then
		-- Like a finger on a touch screen: how far it has been dragged, which follows when dragged too far.
		local x = Input.GetMousePosition().x
		self.Grip = Math.Clamp(self.Grip, x - 140, x + 140)
		steer = steer + (x - self.Grip) / 110
	end
	return { Steer = Math.Clamp(steer, -1, 1), Throttle = Input.GetAction("Throttle"), Jump = Input.IsActionPressed("Jump") }
end

function Ball:PlaceAt(distance)
	local place, ahead, _, up = self.Track:Frame(distance)
	self.Entity.WorldPosition = place + up * (Radius + 0.05)
	self.Entity:SetLinearVelocity(Vec3(0, 0, 0))
	self.Distance, self.Side, self.Boost, self.Flight, self.JumpWish = distance, 0, 0, 0, 0
	self.Ahead, self.Lost = ahead, false
end

-- Pushes off upwards. A ball that is rolling up a ramp goes higher, and one that is rolling down no lower.
function Ball:Launch(speed)
	local velocity = self.Entity:GetLinearVelocity()
	self.Entity:SetLinearVelocity(Vec3(velocity.x, Math.Clamp(velocity.y, 0, speed * 0.3) + speed, velocity.z))
	self.Airborne, self.Jumping = 1, true
end

-- From a jump pad: always the same flight, whether the ball came boosted or braking, so a leap never depends on luck.
function Ball:Throw(lift)
	local flat = Vec3(self.Ahead.x, 0, self.Ahead.z):Normalized()
	local aside = self.Entity:GetLinearVelocity():Dot(self.Right)
	self.Entity:SetLinearVelocity(flat * self.Cruise + self.Right * (aside * 0.5) + Vec3(0, lift, 0))
	self.Boost, self.Airborne, self.Jumping = 0, 1, true
end

function Ball:StartBoost()
	self.Boost = self.BoostTime
	World.Sound("Boost", self.Entity.WorldPosition, 0.8)
end

function Ball:OnUpdate(dt)
	if not self.Track or dt <= 0 then return end
	local place, velocity = self.Entity.WorldPosition, self.Entity:GetLinearVelocity()
	self.Distance = Math.Clamp(self.Track:Locate(place, self.Distance), 0, self.Track.Length)
	local middle, ahead, right, up, width = self.Track:Frame(self.Distance)
	local offset = place - middle
	self.Side, self.Height, self.Ahead = offset:Dot(right), offset:Dot(up) - Radius, ahead
	self.Right = right
	self.Speed = velocity:Dot(ahead)

	local ground = Physics.SphereCast(place, Radius * 0.85, up * -1, 0.22, { Ignore = self.Entity })
	if self.Jumping and velocity:Dot(up) < 1 then self.Jumping = false end
	if ground and not self.Jumping then
		if self.Airborne > 0.25 then World.Sound("Land", place, Math.Clamp(self.Airborne, 0.3, 1)) end
		self.Airborne = 0
	else
		self.Airborne = self.Airborne + dt
	end
	if self.Frozen then
		self.Entity:SetLinearVelocity(velocity - ahead * self.Speed * math.min(1, dt * 3) - right * velocity:Dot(right) * math.min(1, dt * 6))
		return
	end

	if offset.y < -self.FallDepth then
		if not self.Lost then
			self.Lost = true
			World.Level:OnFall()
		end
		return
	end

	local intent = self:ReadIntent()
	local grounded = self.Airborne < 0.1
	self.Boost = math.max(0, self.Boost - dt)
	local target = self.Cruise
	if intent.Throttle > 0 then
		target = Math.Lerp(self.Cruise, self.Fast, intent.Throttle)
	elseif intent.Throttle < 0 then
		target = Math.Lerp(self.Cruise, self.Slow, -intent.Throttle)
	end
	if self.Boost > 0 then target = self.BoostSpeed end
	local push = Math.Clamp((target - self.Speed) * 2.5, self.Boost > 0 and -10 or -22, self.Boost > 0 and 45 or 16)
	local pull = (intent.Steer * self.SideSpeed - velocity:Dot(right)) * (grounded and 6 or 3.5)
	local change = right * Math.Clamp(pull, -45, 45)
	change = change + ahead * (grounded and push or push * 0.35)
	-- Keeps the ball down over the top of a hill, but does not hold one back that has lost the track.
	if grounded and not self.Jumping and math.abs(self.Side) < width / 2 then change = change - up * 9 end
	self.Entity:SetLinearVelocity(velocity + change * dt)

	-- A jump pressed just before landing, or just after the edge, still counts.
	self.JumpWish = intent.Jump and 0.12 or math.max(0, self.JumpWish - dt)
	if self.JumpWish > 0 and self.Airborne < 0.1 and not self.Jumping then
		self.JumpWish = 0
		self:Launch(self.JumpSpeed)
		World.Sound("Jump", place, 0.7)
	end
end

-- Runs with the smoothed picture of the physics, so the visible ball and the camera are smooth, too.
function Ball:OnLateUpdate(dt)
	if not self.Ahead then return end
	local place, velocity = self.Entity.WorldPosition, self.Entity:GetLinearVelocity()
	local speed = velocity:Length()
	if speed > 0.1 then
		local axis = Vec3(0, 1, 0):Cross(velocity * (1 / speed))
		if axis:Length() > 0.05 then
			self.Roll = (Quat.AngleAxis(speed * dt / Radius, axis:Normalized()) * self.Roll):Normalized()
		end
		-- Steering would leave the ball rolling over its caps: lead its axis back across the track.
		local spin, flat = self.Roll * Vec3(0, 1, 0), Vec3(-self.Ahead.z, 0, self.Ahead.x):Normalized()
		if spin:Dot(flat) < 0 then flat = flat * -1 end
		local turn = spin:Cross(flat)
		if turn:Length() > 0.001 then
			self.Roll = (Quat.AngleAxis(math.asin(math.min(1, turn:Length())) * math.min(1, dt * 7), turn:Normalized()) * self.Roll):Normalized()
		end
	end
	self.Look.WorldPosition, self.Look.Rotation = place, self.Roll
	self.Trail.WorldPosition = place
	if self.Light then self.Light.WorldPosition = place - self.Ahead * 2.2 + Vec3(0, 2, 0) end
	local rolling = self.Airborne < 0.1 and Math.Clamp(speed / self.Fast, 0, 1.3) or 0
	self.Loud = Math.Lerp(self.Loud or 0, rolling, math.min(1, dt * 12))
	self.Look:SetComponent("AudioSource", { Volume = self.Loud * 0.35, Pitch = 0.6 + self.Loud * 0.6 })
	local trailing = self.Boost > 0
	if trailing ~= self.Trailing then
		self.Trailing = trailing
		if trailing then self.Trail:PlayParticles() else self.Trail:StopParticles() end
	end
end

function Ball:OnCollisionBegin(other, contact)
	if other.Name:find("^Deck") then return end
	if other.Name:find("^Crate") then
		-- Flies out of the way, rather than being pushed along in front of the ball.
		local away = other.WorldPosition - self.Entity.WorldPosition
		local side = self.Right and away:Dot(self.Right) or 0
		local pace = math.abs(self.Speed)
		other:SetLinearVelocity(self.Ahead * (pace * 0.9) + self.Right * ((side >= 0 and 1 or -1) * (4 + math.abs(side) * 4)) + Vec3(0, 5 + pace * 0.25, 0))
		other:SetAngularVelocity(Vec3(side * 3, 2, -side * 4))
	end
	if contact.Impulse < 2.5 and not other.Name:find("^Crate") then return end
	local loud = Math.Clamp(contact.Impulse / 14, 0.2, 1)
	World.Sound(other.Name:find("^Crate") and "Smash" or "Knock", contact.Point, loud)
	if loud > 0.5 and World.Level then World.Level:Burst("Sparks", contact.Point, 14) end
end

return Ball
