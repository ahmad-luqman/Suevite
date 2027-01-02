-- The line in the middle of a level's track (Assets/Scripts/Tracks, written by Tools/build_game.py), by distance from its start.
local Track = {}
Track.__index = Track

local Spacing = 2

function Track.Load(name)
	local data = require("Assets.Scripts.Tracks." .. name)
	local self = setmetatable({ Checkpoints = data.Checkpoints, Finish = data.Finish, Count = #data.Points }, Track)
	self.Places, self.Ahead, self.Right, self.Width, self.Deck = {}, {}, {}, {}, {}
	for i, point in ipairs(data.Points) do
		self.Places[i] = Vec3(point[1], point[2], point[3])
		self.Ahead[i] = Vec3(point[4], point[5], point[6])
		self.Right[i] = Vec3(point[7], point[8], point[9])
		self.Width[i], self.Deck[i] = point[10], point[11]
	end
	self.Length = (self.Count - 1) * Spacing
	return self
end

-- Place, direction, right, up, width and whether there is a deck.
function Track:Frame(distance)
	local place = Math.Clamp(distance / Spacing, 0, self.Count - 1.001)
	local i = math.floor(place)
	local share = place - i
	i = i + 1
	local ahead = self.Ahead[i]:Lerp(self.Ahead[i + 1], share):Normalized()
	local right = self.Right[i]:Lerp(self.Right[i + 1], share):Normalized()
	return self.Places[i]:Lerp(self.Places[i + 1], share), ahead, right, right:Cross(ahead), self.Width[i], self.Deck[i]
end

function Track:HasDeck(distance)
	return self.Deck[Math.Clamp(math.floor(distance / Spacing) + 1, 1, self.Count)]
end

-- How far along the track a place is. Near `hint`, if given, so that a track crossing below is never mistaken for this one.
function Track:Locate(place, hint)
	local first, last = 1, self.Count
	if hint then
		first = math.max(1, math.floor(hint / Spacing) - 6)
		last = math.min(self.Count, first + 20)
	end
	local best, nearest = first, math.huge
	for i = first, last do
		local distance = self.Places[i]:Distance(place)
		if distance < nearest then best, nearest = i, distance end
	end
	return (best - 1) * Spacing + (place - self.Places[best]):Dot(self.Ahead[best])
end

return Track
