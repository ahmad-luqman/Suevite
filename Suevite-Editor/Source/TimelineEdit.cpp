#include "TimelineEdit.h"

#include "Suevite/Animation/PropertyAnimation.h"
#include "Suevite/Scene/Components.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <ranges>
#include <vector>

namespace Suevite::TimelineEdit {

	namespace {

		using json = nlohmann::json;

		float TimeOf(const json& key)
		{
			return key.at("Time").get<float>();
		}

		// The largest part of delta that keeps every time from `first` to `last` in [0, end].
		float LimitDelta(float delta, float first, float last, float end)
		{
			// A time past the end already (an event of a clip that got shorter) may come back, and does not hold up the others.
			return std::clamp(delta, std::min(-first, 0.0f), std::max(end - last, 0.0f));
		}

	}

	Result MoveKeys(const json& tracks, const Selection& selected, float delta)
	{
		Result result{ tracks, {} };
		float first = 1.0f, last = 0.0f;
		for (const auto& [track, key] : selected)
		{
			const float time = TimeOf(tracks.at(track).at("Keys").at(key));
			first = std::min(first, time);
			last = std::max(last, time);
		}
		delta = LimitDelta(delta, first, last, 1.0f);
		for (size_t track = 0; track < tracks.size(); track++)
		{
			struct Entry
			{
				json Key;
				float Time;
				bool Moved;
			};
			const json& keys = tracks[track].at("Keys");
			std::vector<Entry> entries;
			entries.reserve(keys.size());
			bool touched = false;
			for (size_t i = 0; i < keys.size(); i++)
			{
				Entry entry{ keys[i], TimeOf(keys[i]), selected.contains({ track, i }) };
				if (entry.Moved)
				{
					touched = true;
					entry.Time = std::clamp(entry.Time + delta, 0.0f, 1.0f);
					entry.Key["Time"] = entry.Time;
				}
				entries.push_back(std::move(entry));
			}
			if (!touched)
				continue;
			// The moved one first among equals, so that it is the one kept.
			std::ranges::stable_sort(entries, [](const Entry& a, const Entry& b) { return a.Time != b.Time ? a.Time < b.Time : a.Moved && !b.Moved; });
			json merged = json::array();
			float previous = -1.0f;
			for (Entry& entry : entries)
			{
				if (!merged.empty() && entry.Time <= previous)
					continue;
				previous = entry.Time;
				if (entry.Moved)
					result.Selected.emplace(track, merged.size());
				merged.push_back(std::move(entry.Key));
			}
			result.Tracks[track]["Keys"] = std::move(merged);
		}
		return result;
	}

	void OffsetValues(json& tracks, const Selection& selected, size_t lane, float delta)
	{
		for (const auto& [track, key] : selected)
		{
			json& value = tracks.at(track).at("Keys").at(key).at("Value").at(lane);
			const float moved = value.get<float>() + delta;
			if (std::isfinite(moved))
				value = moved;
		}
	}

	json RemoveKeys(const json& tracks, const Selection& selected)
	{
		json result = tracks;
		// From the last on, so the indices still to come stay right.
		for (const auto& [track, key] : selected | std::views::reverse)
			result.at(track).at("Keys").erase(key);
		return result;
	}

	std::optional<Result> InsertKey(const json& tracks, size_t track, float time)
	{
		const json& keys = tracks.at(track).at("Keys");
		time = std::clamp(time, 0.0f, 1.0f);
		if (keys.empty() || keys.size() >= PropertyAnimationComponent::MaxKeys)
			return std::nullopt;
		size_t next = 0;
		while (next < keys.size() && TimeOf(keys[next]) < time)
			next++;
		if (next < keys.size() && TimeOf(keys[next]) == time)
			return std::nullopt;
		json key = keys[next == 0 ? 0 : next - 1];
		if (next > 0 && next < keys.size() && !tracks[track].at("Stepped").get<bool>())
		{
			const auto field = PropertyAnimation::ResolveField(tracks[track].at("Component"), tracks[track].at("Field"));
			if (field && !field->IsDiscrete())
			{
				const auto valueOf = [](const json& from) {
					const json& value = from.at("Value");
					return glm::vec4(value.at(0).get<float>(), value.at(1).get<float>(), value.at(2).get<float>(), value.at(3).get<float>());
				};
				const float start = TimeOf(keys[next - 1]);
				const double blend = (static_cast<double>(time) - start) / (TimeOf(keys[next]) - start);
				const glm::vec4 mixed = PropertyAnimation::Mix(field->Type, valueOf(keys[next - 1]), valueOf(keys[next]), blend);
				key["Value"] = { mixed.x, mixed.y, mixed.z, mixed.w };
			}
		}
		key["Time"] = time;
		Result result{ tracks, { { track, next } } };
		json& target = result.Tracks[track]["Keys"];
		target.insert(target.begin() + static_cast<ptrdiff_t>(next), std::move(key));
		return result;
	}

	json MoveEvents(const json& events, const std::set<size_t>& selected, float delta, float duration)
	{
		json result = events;
		float first = std::numeric_limits<float>::max(), last = 0.0f;
		for (const size_t index : selected)
		{
			first = std::min(first, TimeOf(events.at(index)));
			last = std::max(last, TimeOf(events.at(index)));
		}
		if (selected.empty())
			return result;
		delta = LimitDelta(delta, first, last, duration);
		for (const size_t index : selected)
			result[index]["Time"] = std::max(TimeOf(events[index]) + delta, 0.0f);
		return result;
	}

	float Snap(float time, float step)
	{
		return step > 0.0f ? std::round(time / step) * step : time;
	}

}
