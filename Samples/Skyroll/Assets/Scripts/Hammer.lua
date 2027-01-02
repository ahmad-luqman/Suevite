-- Swings across the track from the pivot it hangs from.
local World = require("Assets.Scripts.Lib.World")
local Hammer = {}

Hammer.Properties = { Distance = 0.0, Swing = 52.0, Period = 2.6, Phase = 0.0 }

local Length = 5.7

function Hammer:OnCreate()
	self.Rest, self.Reach = self.Entity.Rotation, 2.2
	World.AddHazard(self)
end

function Hammer:Angle(time)
	return Math.Radians(self.Swing) * math.sin((time / self.Period + self.Phase) * 2 * Math.Pi)
end

function Hammer:Blocks(time) return Length * math.sin(self:Angle(time)), 1.6, false end

function Hammer:OnUpdate()
	self.Entity.Rotation = self.Rest * Quat.AngleAxis(self:Angle(World.Clock), Vec3(0, 0, 1))
end

return Hammer
