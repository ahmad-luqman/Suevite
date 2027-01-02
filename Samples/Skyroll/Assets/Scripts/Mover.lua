-- A block that slides from side to side of the track.
local World = require("Assets.Scripts.Lib.World")
local Mover = {}

Mover.Properties = { Distance = 0.0, Travel = 2.4, Period = 3.2, Phase = 0.0 }

function Mover:OnCreate()
	self.Home, self.Across, self.Reach = self.Entity.Translation, self.Entity:GetRight(), 1.0
	World.AddHazard(self)
end

function Mover:Offset(time) return self.Travel * math.sin((time / self.Period + self.Phase) * 2 * Math.Pi) end

function Mover:Blocks(time) return self:Offset(time), 1.3, false end

function Mover:OnUpdate()
	self.Entity.Translation = self.Home + self.Across * self:Offset(World.Clock)
end

return Mover
