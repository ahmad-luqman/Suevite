-- A low bar that turns around a post: jump over it, beside the post.
local World = require("Assets.Scripts.Lib.World")
local Spinner = {}

Spinner.Properties = { Distance = 0.0, Turns = 0.35, Phase = 0.0 }

function Spinner:OnCreate()
	self.Rest, self.Reach = self.Entity.Rotation, 3.8
	World.AddHazard(self)
end

function Spinner:Blocks() return 0, 4.5, true end

function Spinner:OnUpdate()
	self.Entity.Rotation = self.Rest * Quat.AngleAxis((World.Clock * self.Turns + self.Phase) * 2 * Math.Pi, Vec3(0, 1, 0))
end

return Spinner
