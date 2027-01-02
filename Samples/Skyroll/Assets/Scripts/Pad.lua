-- A pad on the track: one kind speeds the ball up, the other throws it into the air.
local World = require("Assets.Scripts.Lib.World")
local Pad = {}

-- Lift: the speed upwards; 0 for a pad that speeds up.
Pad.Properties = { Lift = 0.0 }

function Pad:OnTriggerEnter(other)
	local ball = World.Ball
	if not ball or other.ID ~= ball.Entity.ID or ball.Frozen then return end
	if self.Lift > 0 then
		ball:Throw(self.Lift)
		World.Sound("Spring", self.Entity.WorldPosition, 0.9)
	else
		ball:StartBoost()
	end
end

return Pad
