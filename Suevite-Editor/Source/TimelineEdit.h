#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <optional>
#include <set>
#include <utility>

namespace Suevite {

	// Edits of keys on a timeline, on component JSON: a PropertyAnimation's Tracks (each with Keys at normalized Times, in
	// strictly increasing order) and an Animator's Events (Times in seconds, in any order). A drag applies each to the
	// data it began with, so passing over other keys on the way does not remove them.
	namespace TimelineEdit {

		// {row, key}: on Tracks, a track and its key.
		using Selection = std::set<std::pair<size_t, size_t>>;

		struct Result
		{
			nlohmann::json Tracks;
			// The same keys at their new indices.
			Selection Selected;
		};

		// Moves the selected keys together, as far as all of them stay in [0, 1]. A key that lands on one that stays replaces it.
		Result MoveKeys(const nlohmann::json& tracks, const Selection& selected, float delta);
		// Adds delta to one lane of the selected keys' Values.
		void OffsetValues(nlohmann::json& tracks, const Selection& selected, size_t lane, float delta);
		// Emptied tracks stay.
		nlohmann::json RemoveKeys(const nlohmann::json& tracks, const Selection& selected);
		// Adds a key with what the track shows at that time: between two keys what a sample mixes of them, or on Stepped
		// tracks and discrete (or unknown) fields the one before. nullopt for a track that is empty, is full or has a key there.
		std::optional<Result> InsertKey(const nlohmann::json& tracks, size_t track, float time);
		// Moves the events at these indices together, as far as all of them stay in [0, duration].
		nlohmann::json MoveEvents(const nlohmann::json& events, const std::set<size_t>& selected, float delta, float duration);
		// The nearest multiple of step; the time itself without one.
		float Snap(float time, float step);

	}

}
