-- What the scripts of a level share: its clock, the player's ball, and everything in the way.
local World = { Clock = 0, Ball = nil, Level = nil, Hazards = {} }

-- The level calls this before any other script's OnUpdate; hazards join in their OnCreate or later.
function World.Reset()
	World.Clock, World.Ball, World.Level, World.Hazards = 0, nil, nil, {}
end

-- A hazard has Distance (along the track), Reach (how far before and after that it gets) and Blocks(time): the middle and half
-- the width of what it blocks of the track then, in meters from the middle line, and whether one can jump over it.
function World.AddHazard(hazard)
	World.Hazards[hazard.Entity.ID] = hazard
end

function World.Sound(clip, place, volume, options)
	Audio.PlayOneShot("Assets/Audio/" .. clip .. ".wav", place, volume or 1, "SFX", options)
end

-- Minutes, seconds and tenths; the little more keeps 61.8 from becoming 1:01.7.
function World.Clocked(seconds)
	local tenths = math.floor(seconds * 10 + 0.001)
	return string.format("%d:%02d.%d", tenths // 600, tenths // 10 % 60, tenths % 10)
end

return World
