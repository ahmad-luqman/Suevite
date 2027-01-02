-- Follows the ball from behind, along the track rather than along the ball's own way, so steering never swings the view.
local World = require("Assets.Scripts.Lib.World")
local FollowCamera = {}

FollowCamera.Properties = { Distance = 7.5, Height = 3.7, Ahead = 7.0, FOV = 62.0 }

function FollowCamera:OnCreate() self.Shown = self.FOV end

function FollowCamera:Snap() self.Way = nil end

function FollowCamera:OnLateUpdate(dt)
	local ball = World.Ball
	if not ball or not ball.Track then return end
	local place = ball.Entity.WorldPosition
	-- Looks a little ahead into the next curve.
	local _, way, right = ball.Track:Frame(ball.Distance + 5)
	local side = ball.Side
	if not self.Way then
		self.Way, self.Lean, self.Rise, self.Focus = way, side, place.y, place.y
	end
	local quick = function(rate) return 1 - math.exp(-rate * dt) end
	self.Way = self.Way:Lerp(way, quick(4.5)):Normalized()
	self.Lean = Math.Lerp(self.Lean, side, quick(6))
	-- A jump lifts the view only partly, and a lost ball drops out of it.
	self.Focus = Math.Lerp(self.Focus, ball.Lost and self.Focus or place.y, quick(ball.Airborne > 0.1 and 4 or 12))
	local middle = place - right * (side - self.Lean * 0.75)
	middle = Vec3(middle.x, self.Focus, middle.z)
	local flat = Vec3(self.Way.x, self.Way.y * 0.8, self.Way.z):Normalized()
	self.Entity.WorldPosition = middle - flat * self.Distance + Vec3(0, self.Height, 0)
	self.Entity:LookAt(middle + flat * self.Ahead + Vec3(0, 0.2, 0), Vec3(0, 1, 0))
	local wide = self.FOV + Math.Clamp((ball.Speed - 15) * 1.1, 0, 14)
	self.Shown = Math.Lerp(self.Shown, wide, quick(3))
	self.Entity:SetComponent("Camera", { FOV = self.Shown })
end

return FollowCamera
