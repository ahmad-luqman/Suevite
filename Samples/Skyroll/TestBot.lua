-- Plays a level for the gameplay tests. It answers the ball's ReadIntent in the player's stead, so the ball keeps to the game's own
-- rules, and it sees no more than a player does: the track, the coins, and where what moves will be when the ball gets there.
local World = require("Assets.Scripts.Lib.World")
local Bot = { Log = {} }

local Lanes = { -2.9, -2.2, -1.5, -0.75, 0, 0.75, 1.5, 2.2, 2.9 }

-- Options: Steady leaves the coins alone, and Throttle is held all the way.
function Bot.Start(options)
	Bot.Options, Bot.Done, Bot.Lane = options or {}, nil, 0
	World.Ball.ReadIntent = function(ball) return Bot.Intent(ball) end
	Events.On("LevelDone", function(result) Bot.Done = result end)
end

local function Cost(ball, lane, speed)
	local cost = math.abs(lane - ball.Side) * 0.25 + math.abs(lane - Bot.Lane) * 0.15 + math.abs(lane) * 0.02
	for _, hazard in pairs(World.Hazards) do
		local away = hazard.Distance - ball.Distance
		if away > -hazard.Reach and away < 34 then
			-- Everything between the front and the back of the hazard passing by.
			for step = -1, 1 do
				local time = math.max(0, away + step * hazard.Reach) / speed
				local middle, half, over = hazard:Blocks(World.Clock + time)
				local room = math.abs(lane - middle) - half - 0.6
				if not over and room < 0.35 then cost = cost + (20 - math.max(-2, room) * 5) * (1 - math.max(0, away) / 60) end
			end
		end
	end
	if not Bot.Options.Steady then
		for _, coin in ipairs(World.Level.Coins) do
			local away = coin.Distance - ball.Distance
			if away > 0 and away < 16 then
				local middle, _, right = ball.Track:Frame(coin.Distance)
				local off = math.abs((coin.Place - middle):Dot(right) - lane)
				if off < 1 then cost = cost - (1 - off) * (1.6 - away / 12) end
			end
		end
	end
	return cost
end

function Bot.Intent(ball)
	local speed = math.max(6, ball.Speed)
	local best, lowest = 0, math.huge
	local _, _, _, _, width = ball.Track:Frame(ball.Distance + speed * 0.5)
	for _, lane in ipairs(Lanes) do
		local cost = Cost(ball, lane, speed)
		if cost < lowest and math.abs(lane) < width / 2 - 1 then best, lowest = lane, cost end
	end
	Bot.Lane = best
	local jump = ball.Track:HasDeck(ball.Distance) and not ball.Track:HasDeck(ball.Distance + speed * 0.06 + 1.6)
	for _, hazard in pairs(World.Hazards) do
		local _, _, over = hazard:Blocks(World.Clock)
		local away = hazard.Distance - ball.Distance
		if over then
			if away > 0 and away < hazard.Reach + speed * 0.14 + 0.6 then jump = true end
			-- Beside the post.
			if away > -2 and away < 25 then best = ball.Side >= 0 and 1.9 or -1.9 end
		end
	end
	local way = best - ball.Side
	return { Steer = Math.Clamp(way * 0.9, -1, 1), Throttle = Bot.Options.Throttle or 0, Jump = jump }
end

-- One line on how it goes; notes where the ball fell.
function Bot.Progress()
	local ball, level = World.Ball, World.Level
	if level.Falls > #Bot.Log then table.insert(Bot.Log, string.format("%.0f", ball.Distance)) end
	return string.format("%s: %.0f of %.0f m at %.1f s, side %.1f, %.1f m/s, %d of %d coins, falls %d (%s)", Scene.GetName(), ball.Distance, ball.Track.Finish, level.Time,
		ball.Side, ball.Speed, level.Collected, level.CoinCount, level.Falls, table.concat(Bot.Log, " "))
end

return Bot
