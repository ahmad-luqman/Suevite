-- A pad on the track: one kind speeds the ball up, the other throws it into the air.
local World = require("Assets.Scripts.Lib.World")
local Pad = {}

-- Lift: the speed upwards; 0 for a pad that speeds up.
Pad.Properties = { Lift = 0.0 }

function Pad:OnTriggerEnter(other)
	local ball = World.Ball
	if not ball or other.ID ~= ball.Entity.ID or ball.Frozen then return end
	if self.Lift > 0 then
		-- Far enough also for a ball that was braking.
		local slow = math.max(0, ball.Cruise - ball.Speed)
		if slow > 0 then other:SetLinearVelocity(other:GetLinearVelocity() + ball.Ahead * slow) end
		ball:Launch(Vec3(0, 1, 0), self.Lift)
		World.Sound("Spring", self.Entity.WorldPosition, 0.9)
	else
		ball:StartBoost()
	end
end

return Pad
