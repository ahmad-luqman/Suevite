-- Stands on the track and throws the ball back.
local World = require("Assets.Scripts.Lib.World")
local Bumper = {}

Bumper.Properties = { Distance = 0.0, Side = 0.0, Kick = 9.0 }

function Bumper:OnCreate()
	self.Reach = 0.8
	World.AddHazard(self)
end

function Bumper:Blocks() return self.Side, 0.8, false end

function Bumper:OnCollisionBegin(other, contact)
	if not World.Ball or other.ID ~= World.Ball.Entity.ID then return end
	local away = other.WorldPosition - self.Entity.WorldPosition
	away = Vec3(away.x, 0, away.z):Normalized()
	local velocity = other:GetLinearVelocity()
	other:SetLinearVelocity(velocity - away * math.min(0, velocity:Dot(away)) + away * self.Kick + Vec3(0, 1.5, 0))
	World.Sound("Spring", contact.Point, 0.8)
	self.Squash = 0.25
end

function Bumper:OnUpdate(dt)
	if not self.Squash then return end
	self.Squash = math.max(0, self.Squash - dt)
	local wave = math.sin(self.Squash * 50) * self.Squash
	self.Entity:FindChild("Look").Scale = Vec3(1 + wave, 1 - wave, 1 + wave)
	if self.Squash == 0 then self.Squash = nil end
end

return Bumper
