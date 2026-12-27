#include "Panels/PropertyAnimationPanel.h"

#include "Panels/JsonWidgets.h"

#include "Suevite/Animation/PropertyAnimation.h"
#include "Suevite/Asset/AssetManager.h"
#include "Suevite/Asset/MeshSource.h"
#include "Suevite/Automation/EditorCommandSchemas.h"
#include "Suevite/Scene/Entity.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace Suevite {
	namespace {
		using json = nlohmann::json;
		using ActionKind = TimelineEditor::ActionKind;

		std::string LabelOf(const json& track, Scene& scene)
		{
			std::string label = track["Component"].get<std::string>() + "." + track["Field"].get<std::string>();
			if (const UUID target(track["Target"].get<uint64_t>()); target.IsValid())
			{
				const Entity entity = scene.GetEntityByUUID(target);
				label = (entity ? entity.GetName() : "(missing)") + ": " + label;
			}
			return label;
		}
	}
	void PropertyAnimationPanel::OnImGuiRender()
	{
		if (ImGui::Begin(EditorCommandSchemas::PropertyAnimationTitle))
		{
			auto scene = m_Context.Session.GetScene();
			Entity entity = scene ? scene->GetEntityByUUID(m_Context.Session.GetSelection()) : Entity{};
			if (const UUID selected = entity ? entity.GetUUID() : UUID(0); selected != m_Entity)
			{
				DropDrags();
				m_Entity = selected;
				m_Keys.Reset();
				m_Events.Reset();
				m_SelectedEvents.clear();
				m_CurveTrack = 0;
				m_Clip.clear();
			}
			if (entity)
			{
				ImGui::TextUnformatted(entity.GetName().c_str());
				// A deleted target, or selecting the target itself, falls back to the selected entity.
				if (const Entity current = PropertyAnimation::ResolveTarget(entity, m_Target); !current || current == entity)
					m_Target = 0;
				if (const auto picked = DrawEntityPicker(*scene, "Target", m_Target, [&](Entity candidate) { return candidate != entity; }, "Self"))
				{
					m_Target = *picked;
					m_Field.clear();
				}
				const Entity target = PropertyAnimation::ResolveTarget(entity, m_Target);
				if (ImGui::BeginCombo("Component", m_Component.c_str()))
				{
					for (const auto& info : ComponentRegistry::GetAll())
						if (!PropertyAnimation::ListFields(target, info.Name).empty() && ImGui::Selectable(info.Name.c_str(), info.Name == m_Component))
						{
							m_Component = info.Name;
							m_Field.clear();
						}
					ImGui::EndCombo();
				}
				if (ImGui::BeginCombo("Field", m_Field.c_str()))
				{
					// Nested fields are listed by their element's name where it has one ("Layers[Upper].Weight").
					for (const std::string& field : PropertyAnimation::ListFields(target, m_Component))
						if (ImGui::Selectable(field.c_str(), field == m_Field))
							m_Field = field;
					ImGui::EndCombo();
				}
				const auto id = static_cast<uint64_t>(entity.GetUUID());
				bool scrub = ImGui::SliderFloat("Time", &m_Time, 0, 1);
				const bool committed = ImGui::IsItemDeactivatedAfterEdit();
				bool sampleButton = false;
				if (ImGui::Button("Capture Key"))
				{
					nlohmann::json key = { { "entity", id }, { "component", m_Component }, { "field", m_Field }, { "time", m_Time } };
					if (m_Target != 0)
						key["target"] = m_Target;
					if (m_Context.Execute("animation.key", key))
						m_Context.CommitHistory();
				}
				ImGui::SameLine();
				if (ImGui::Button("Sample"))
				{
					scrub = true;
					sampleButton = true;
				}
				if (entity.HasComponent<PropertyAnimationComponent>())
				{
					m_Context.EditField("animation.sample", { { "entity", id }, { "time", m_Time } }, scrub, committed || sampleButton);
					if (scene->GetPropertyAnimationSystem())
						for (const char* action : { "Play", "Pause", "Resume", "Stop" })
						{
							if (ImGui::Button(action))
								m_Context.Execute("animation.control", { { "entity", id }, { "action", action } });
							ImGui::SameLine();
						}
					ImGui::NewLine();
					if (const auto* system = scene->GetPropertyAnimationSystem())
					{
						const auto status = system->Status(entity);
						ImGui::Text("Playback: %s, time %.3f", status["failed"].get<bool>() ? "failed" : status["playing"].get<bool>() ? "playing"
																																	   : "paused/stopped",
									status["time"].get<double>());
						if (status["failed"].get<bool>())
							ImGui::TextWrapped("%s", status["error"].get_ref<const std::string&>().c_str());
					}
					const auto* info = ComponentRegistry::Find("PropertyAnimation");
					auto data = info->Serialize(entity);
					DrawTimeline(entity, data);
					// The timeline may have changed them.
					data = info->Serialize(entity);
					ImGui::SeparatorText("Values");
					ImGui::TextWrapped("Values use X for scalars, integers and booleans (0 or 1) and the first N lanes for vectors; strings and enums use Text and asset references use Asset. Integer, boolean, string, enum and asset tracks always step. Target is the entity a track animates. Scrubbing changes the scene and supports Undo.");
					for (const auto& field : info->Fields)
					{
						const auto edit = DrawJsonValue(field, data[field], info->FieldTypes.at(field), info->EnumOptions, *scene);
						m_Context.EditField("component.set", { { "entity", id }, { "component", "PropertyAnimation" }, { "data", { { field, data[field] } } } }, edit.Changed, edit.Committed);
					}
				}
				if (entity.HasComponent<AnimatorComponent>())
					DrawClipEvents(entity);
			}
			else
				ImGui::TextUnformatted("Select an entity to author property animation.");
		}
		ImGui::End();
	}
	void PropertyAnimationPanel::DropDrags()
	{
		if (m_KeyDrag || m_EventDrag)
			m_Context.FinishFieldEdit();
		m_KeyDrag.reset();
		m_EventDrag.reset();
	}
	void PropertyAnimationPanel::SetField(Entity entity, const char* component, const char* field, const json& value, bool committed)
	{
		m_Context.EditField("component.set", { { "entity", static_cast<uint64_t>(entity.GetUUID()) }, { "component", component }, { "data", { { field, value } } } }, true, committed);
	}
	void PropertyAnimationPanel::DrawTimeline(Entity entity, const json& data)
	{
		const json& tracks = data["Tracks"];
		if (tracks.empty())
			return;
		ImGui::SeparatorText("Timeline");
		ImGui::Checkbox("Snap", &m_Snap);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(100.0f);
		if (ImGui::InputInt("FPS", &m_FramesPerSecond))
			m_FramesPerSecond = std::clamp(m_FramesPerSecond, 1, 240);
		ImGui::SameLine();
		if (ImGui::Button("Show All"))
			m_Keys.ShowAll();
		ImGui::SetItemTooltip("Drag keys or a box around them (Ctrl adds). Double-click adds a key, Delete removes.\nThe wheel zooms, the middle button moves the view, and the time ruler scrubs.\nOn curves, Shift keeps a drag to time or value alone.");

		const float duration = data["Duration"].get<float>();
		TimelineEditor::Options options{ .SecondsPerUnit = duration, .Playhead = m_Time };
		if (m_Snap)
			options.SnapStep = 1.0f / (static_cast<float>(m_FramesPerSecond) * duration);

		// What each track's field is: discrete ones hold their keys, and have no curve.
		std::vector<std::optional<PropertyAnimationField>> fields;
		std::vector<TimelineEditor::Row> rows;
		for (const json& track : tracks)
		{
			fields.push_back(PropertyAnimation::ResolveField(track["Component"], track["Field"]));
			TimelineEditor::Row row{ LabelOf(track, *entity.GetScene()), {} };
			for (const json& key : track["Keys"])
				row.Times.push_back(key["Time"].get<float>());
			rows.push_back(std::move(row));
		}
		const auto holds = [&](size_t track) { return tracks[track]["Stepped"].get<bool>() || !fields[track] || fields[track]->IsDiscrete(); };

		TimelineEditor::Action action;
		if (ImGui::BeginTabBar("Views"))
		{
			if (ImGui::BeginTabItem("Dope Sheet"))
			{
				action = m_Keys.DrawRows("Keys", rows, options);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Curves"))
			{
				const auto hasCurve = [&](size_t track) { return track < tracks.size() && fields[track] && !fields[track]->IsDiscrete() && !tracks[track]["Keys"].empty(); };
				if (!hasCurve(m_CurveTrack))
					for (m_CurveTrack = 0; m_CurveTrack < tracks.size() && !hasCurve(m_CurveTrack);)
						m_CurveTrack++;
				if (m_CurveTrack == tracks.size())
					ImGui::TextDisabled("Only number fields have curves.");
				else
				{
					if (ImGui::BeginCombo("Track", rows[m_CurveTrack].Label.c_str()))
					{
						for (size_t i = 0; i < tracks.size(); i++)
						{
							ImGui::PushID(static_cast<int>(i));
							if (hasCurve(i) && ImGui::Selectable(rows[i].Label.c_str(), i == m_CurveTrack))
								m_CurveTrack = i;
							ImGui::PopID();
						}
						ImGui::EndCombo();
					}
					const auto& field = fields[m_CurveTrack];
					const size_t lanes = field ? std::clamp<size_t>(field->Type.Count, 1, 4) : 1;
					TimelineEditor::Curve curve{ .Row = m_CurveTrack, .Lanes = lanes, .Stepped = holds(m_CurveTrack), .Keys = {} };
					for (const json& key : tracks[m_CurveTrack]["Keys"])
						curve.Keys.push_back({ key["Time"].get<float>(), key["Value"].get<std::array<float, 4>>() });
					action = m_Keys.DrawCurve("Curve", curve, options);
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
		if (action.Kind == ActionKind::Scrub || action.Kind == ActionKind::ScrubEnded)
		{
			m_Time = action.Time;
			m_Context.EditField("animation.sample", { { "entity", static_cast<uint64_t>(entity.GetUUID()) }, { "time", m_Time } }, true, action.Kind == ActionKind::ScrubEnded);
		}
		else if (action.Kind != ActionKind::None)
			ApplyToTracks(entity, tracks, action, holds(std::min(action.Row, tracks.size() - 1)));
	}
	void PropertyAnimationPanel::ApplyToTracks(Entity entity, const json& tracks, const TimelineEditor::Action& action, bool holds)
	{
		const auto set = [&](const json& value, bool committed) { SetField(entity, "PropertyAnimation", "Tracks", value, committed); };
		switch (action.Kind)
		{
			case ActionKind::Move:
			{
				if (!m_KeyDrag)
					m_KeyDrag = KeyDrag{ tracks, m_Keys.Selected, tracks };
				json start = m_KeyDrag->Start;
				if (action.Lane)
					TimelineEdit::OffsetValues(start, m_KeyDrag->Selected, *action.Lane, action.ValueDelta);
				TimelineEdit::Result moved = TimelineEdit::MoveKeys(start, m_KeyDrag->Selected, action.Delta);
				m_Keys.Selected = std::move(moved.Selected);
				if (moved.Tracks == m_KeyDrag->Shown)
					break;
				m_KeyDrag->Shown = std::move(moved.Tracks);
				set(m_KeyDrag->Shown, false);
				break;
			}
			case ActionKind::MoveEnded:
				DropDrags();
				break;
			case ActionKind::MoveCancelled:
				if (m_KeyDrag)
				{
					m_Keys.Selected = m_KeyDrag->Selected;
					set(m_KeyDrag->Start, true);
				}
				m_KeyDrag.reset();
				break;
			case ActionKind::Remove:
				set(TimelineEdit::RemoveKeys(tracks, m_Keys.Selected), true);
				m_Keys.Selected.clear();
				break;
			case ActionKind::Insert:
				if (auto inserted = TimelineEdit::InsertKey(tracks, action.Row, action.Time, holds))
				{
					set(inserted->Tracks, true);
					m_Keys.Selected = std::move(inserted->Selected);
				}
				else if (tracks[action.Row]["Keys"].empty())
					m_Context.SetStatus("An empty track has nothing to add a key from: use Capture Key", true);
				break;
			default:
				break;
		}
	}
	void PropertyAnimationPanel::DrawClipEvents(Entity entity)
	{
		if (!ImGui::CollapsingHeader("Clip Events"))
			return;
		const auto& animator = entity.GetComponent<AnimatorComponent>();
		// Never loaded here: the scene has it once it is drawn.
		const Ref<MeshSource> mesh = AssetManager::FindLoadedMesh(animator.Mesh);
		std::set<std::string> clips;
		if (mesh)
			for (const AnimationClip& clip : mesh->Animations)
				clips.insert(clip.Name);
		for (const AnimationEvent& event : animator.Events)
			clips.insert(event.Clip);
		clips.erase("");
		const auto labelOf = [](const std::string& clip) { return clip.empty() ? "(every clip)" : clip.c_str(); };
		if (ImGui::BeginCombo("Clip", labelOf(m_Clip)))
		{
			clips.insert("");
			for (const std::string& clip : clips)
				if (ImGui::Selectable(labelOf(clip), clip == m_Clip))
				{
					m_Clip = clip;
					m_SelectedEvents.clear();
					m_Events.Reset();
				}
			ImGui::EndCombo();
		}
		float duration = 0.0f;
		if (mesh)
			for (const AnimationClip& clip : mesh->Animations)
				if (m_Clip.empty() || clip.Name == m_Clip)
					duration = std::max(duration, clip.Duration);
		if (duration <= 0.0f)
		{
			// A clip of a library or a model that is not loaded: as long as its last event needs.
			duration = 1.0f;
			// During a drag, as it began: the scale must not run away from the mouse.
			const json events = m_EventDrag ? m_EventDrag->Start : ComponentRegistry::Find("Animator")->Serialize(entity)["Events"];
			for (const json& event : events)
				if (event["Clip"] == m_Clip)
					duration = std::max(duration, event["Time"].get<float>() * 1.25f);
			ImGui::TextDisabled("The length of this clip is not known here.");
		}
		DrawEventTimeline(entity, ComponentRegistry::Find("Animator")->Serialize(entity)["Events"], duration);
	}
	void PropertyAnimationPanel::DrawEventTimeline(Entity entity, const json& events, float duration)
	{
		// A row for each name; m_SelectedEvents and the widget's selection name the same events differently.
		std::vector<TimelineEditor::Row> rows;
		std::vector<std::vector<size_t>> indices;
		m_Events.Selected.clear();
		for (size_t i = 0; i < events.size(); i++)
		{
			if (events[i]["Clip"] != m_Clip)
				continue;
			const auto name = events[i]["Name"].get<std::string>();
			const auto row = static_cast<size_t>(std::ranges::find(rows, name, &TimelineEditor::Row::Label) - rows.begin());
			if (row == rows.size())
			{
				rows.push_back({ name, {} });
				indices.emplace_back();
			}
			if (m_SelectedEvents.contains(i))
				m_Events.Selected.emplace(row, rows[row].Times.size());
			rows[row].Times.push_back(events[i]["Time"].get<float>());
			indices[row].push_back(i);
		}
		if (rows.empty())
			rows.push_back({ "Event", {} });
		TimelineEditor::Options options{ .Length = duration };
		if (m_Snap)
			options.SnapStep = 1.0f / static_cast<float>(m_FramesPerSecond);
		const TimelineEditor::Action action = m_Events.DrawRows("Events", rows, options);
		m_SelectedEvents.clear();
		for (const auto& [row, key] : m_Events.Selected)
			m_SelectedEvents.insert(indices[row][key]);

		const auto set = [&](const json& value, bool committed) { SetField(entity, "Animator", "Events", value, committed); };
		switch (action.Kind)
		{
			case ActionKind::Move:
			{
				if (!m_EventDrag)
					m_EventDrag = KeyDrag{ events, {}, events };
				json moved = TimelineEdit::MoveEvents(m_EventDrag->Start, m_SelectedEvents, action.Delta, duration);
				if (moved == m_EventDrag->Shown)
					break;
				m_EventDrag->Shown = std::move(moved);
				set(m_EventDrag->Shown, false);
				break;
			}
			case ActionKind::MoveEnded:
				DropDrags();
				break;
			case ActionKind::MoveCancelled:
				if (m_EventDrag)
					set(m_EventDrag->Start, true);
				m_EventDrag.reset();
				break;
			case ActionKind::Remove:
			{
				json kept = events;
				for (const size_t index : m_SelectedEvents | std::views::reverse)
					kept.erase(index);
				m_SelectedEvents.clear();
				set(kept, true);
				break;
			}
			case ActionKind::Insert:
			{
				json added = events;
				added.push_back({ { "Clip", m_Clip }, { "Time", action.Time }, { "Name", rows[action.Row].Label } });
				m_SelectedEvents = { events.size() };
				set(added, true);
				break;
			}
			default:
				break;
		}
		if (m_SelectedEvents.size() != 1 || action.Kind != ActionKind::None)
			return;
		const size_t selected = *m_SelectedEvents.begin();
		auto name = events[selected]["Name"].get<std::string>();
		const bool changed = ImGui::InputText("Event Name", &name);
		const bool committed = ImGui::IsItemDeactivatedAfterEdit();
		json renamed = events;
		renamed[selected]["Name"] = name;
		m_Context.EditField("component.set", { { "entity", static_cast<uint64_t>(entity.GetUUID()) }, { "component", "Animator" }, { "data", { { "Events", renamed } } } }, changed, committed);
	}
}
