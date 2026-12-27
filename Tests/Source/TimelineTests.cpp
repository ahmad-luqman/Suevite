// The dope sheet, curves, clip events and free graph nodes: the edits themselves, then the panels under a simulated mouse.
#include "AnimationGraphDraft.h"
#include "AutomationTestUtils.h"
#include "EditorContext.h"
#include "Panels/AnimationGraphPanel.h"
#include "Panels/PropertyAnimationPanel.h"
#include "TestUtils.h"
#include "TimelineEdit.h"
#include "UITestUtils.h"

#include <Suevite/Animation/AnimationGraph.h>
#include <Suevite/Animation/PropertyAnimation.h>
#include <Suevite/Automation/AutomationSession.h>
#include <Suevite/Automation/CommandRegistry.h>
#include <Suevite/Automation/EditorHistory.h>
#include <Suevite/Scene/ComponentRegistry.h>
#include <Suevite/Scene/Components.h>
#include <Suevite/Scene/Entity.h>
#include <Suevite/Scene/Scene.h>
#include <Suevite/Scene/SceneSerializer.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

using namespace Suevite;
using json = nlohmann::json;

namespace {

	json Track(const std::vector<float>& times)
	{
		json keys = json::array();
		for (const float time : times)
			keys.push_back({ { "Time", time }, { "Value", { time * 10.0f, 0.0f, 0.0f, 0.0f } }, { "Text", "" }, { "Asset", "" } });
		return { { "Component", "Transform" }, { "Field", "Translation" }, { "Stepped", false }, { "Keys", keys }, { "Target", 0 } };
	}

	std::vector<float> Times(const json& list)
	{
		std::vector<float> times;
		for (const json& key : list)
			times.push_back(key["Time"].get<float>());
		return times;
	}

	bool Near(const std::vector<float>& a, const std::vector<float>& b)
	{
		if (a.size() != b.size())
			return false;
		for (size_t i = 0; i < a.size(); i++)
			if (std::abs(a[i] - b[i]) > 0.01f)
				return false;
		return true;
	}

	// An editor without a window: frames of one panel, and a mouse.
	struct PanelHost
	{
		explicit PanelHost(std::function<void()> draw)
			: Draw(std::move(draw))
		{
		}
		void Frame()
		{
			ImGui::NewFrame();
			SueviteTest::ImGuiTestContext::MarkTexturesUploaded();
			ImGui::SetNextWindowPos({ 0, 0 });
			ImGui::SetNextWindowSize({ 900, 1000 });
			Draw();
			ImGui::Render();
		}
		void MoveTo(ImVec2 position)
		{
			ImGui::GetIO().AddMousePosEvent(position.x, position.y);
			Frame();
		}
		void Button(bool down)
		{
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			Frame();
		}
		void Drag(ImVec2 from, ImVec2 to)
		{
			MoveTo(from);
			Button(true);
			MoveTo({ (from.x + to.x) * 0.5f, (from.y + to.y) * 0.5f });
			MoveTo(to);
			Button(false);
			// Apart from what follows, which would be a double-click.
			ImGui::GetIO().DeltaTime = 1.0f;
			Frame();
			ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
		}
		void Click(ImVec2 at) { Drag(at, at); }
		void DoubleClick(ImVec2 at)
		{
			MoveTo(at);
			for (const bool down : { true, false, true, false })
				Button(down);
			Frame();
		}
		void Press(ImGuiKey key)
		{
			ImGui::GetIO().AddKeyEvent(key, true);
			Frame();
			ImGui::GetIO().AddKeyEvent(key, false);
			Frame();
		}
		std::function<void()> Draw;
	};

	struct AnimationHost
	{
		AnimationHost()
		{
			Entity actor = Session.GetScene()->CreateEntity("Actor");
			auto& animation = actor.AddComponent<PropertyAnimationComponent>();
			animation.Duration = 2.0f;
			animation.Tracks.resize(2);
			animation.Tracks[0].Keys = { { .Time = 0.0f }, { .Time = 0.5f, .Value = { 10, 0, 0, 0 } }, { .Time = 1.0f } };
			animation.Tracks[1].Field = "Scale";
			animation.Tracks[1].Keys = { { .Time = 0.25f, .Value = { 1, 1, 1, 0 } } };
			Session.SetSelections({ actor.GetUUID() });
			History.Reset(SceneSerializer::SerializeScene(*Session.GetScene()));
			Host.Frame();
			Host.Frame();
		}
		Entity Actor() { return Session.GetScene()->FindEntityByName("Actor"); }
		std::vector<float> KeyTimes(size_t track)
		{
			std::vector<float> times;
			for (const auto& key : Actor().GetComponent<PropertyAnimationComponent>().Tracks[track].Keys)
				times.push_back(key.Time);
			return times;
		}
		// Where a timeline is on screen, found by moving the mouse until its item is hovered.
		ImRect Find(const char* tab, const char* item)
		{
			ImGuiWindow* window = ImGui::FindWindowByName("Property Animation");
			REQUIRE(window);
			ImGuiID id = 0;
			if (tab)
			{
				ImGuiTabBar* bar = ImGui::GetCurrentContext()->TabBars.GetByKey(window->GetID("Views"));
				REQUIRE(bar);
				// PushOverrideID(tab.ID) scopes the item.
				id = ImHashStr(item, 0, ImGui::TabBarFindTabByID(bar, bar->SelectedTabId)->ID);
			}
			else
				id = window->GetID(item);
			for (int step = 0; step < 250; step++)
				for (const float x : { 200.0f, 600.0f })
				{
					const float y = static_cast<float>(step) * 4.0f + 2.0f;
					ImGui::GetIO().AddMousePosEvent(x, y);
					Host.Frame();
					if (ImGui::GetCurrentContext()->HoveredId == id)
						return Rect(id, x, y);
				}
			FAIL("the timeline is not on screen: ", item);
			return {};
		}
		// Grows from a point on the item to its edges.
		ImRect Rect(ImGuiID id, float x, float y)
		{
			const auto on = [&](float px, float py) {
				ImGui::GetIO().AddMousePosEvent(px, py);
				Host.Frame();
				return ImGui::GetCurrentContext()->HoveredId == id;
			};
			ImRect rect(x, y, x, y);
			while (rect.Min.x > 0 && on(rect.Min.x - 1, y))
				rect.Min.x--;
			while (on(rect.Max.x + 1, y))
				rect.Max.x++;
			while (rect.Min.y > 0 && on(x, rect.Min.y - 1))
				rect.Min.y--;
			while (on(x, rect.Max.y + 1))
				rect.Max.y++;
			return rect;
		}

		SueviteTest::ImGuiTestContext ImGuiHost;
		CommandRegistry Commands;
		AutomationSession Session;
		EditorHistory History;
		EditorContext Context{ Commands, Session, History };
		PropertyAnimationPanel Panel{ Context };
		PanelHost Host{ [this] { Panel.OnImGuiRender(); } };
	};

}

TEST_CASE("Moved keys stay together, inside the timeline and in order")
{
	const json tracks = json::array({ Track({ 0.0f, 0.5f, 0.75f }), Track({ 0.25f }) });
	SUBCASE("past another key")
	{
		const auto moved = TimelineEdit::MoveKeys(tracks, { { 0, 0 } }, 0.625f);
		CHECK(Times(moved.Tracks[0]["Keys"]) == std::vector<float>{ 0.5f, 0.625f, 0.75f });
		CHECK(moved.Selected == TimelineEdit::Selection{ { 0, 1 } });
		CHECK(moved.Tracks[0]["Keys"][1]["Value"][0] == 0.0f);
		CHECK(moved.Tracks[1] == tracks[1]);
	}
	SUBCASE("onto another key, which goes")
	{
		const auto moved = TimelineEdit::MoveKeys(tracks, { { 0, 0 } }, 0.5f);
		CHECK(Times(moved.Tracks[0]["Keys"]) == std::vector<float>{ 0.5f, 0.75f });
		CHECK(moved.Tracks[0]["Keys"][0]["Value"][0] == 0.0f);
		CHECK(moved.Selected == TimelineEdit::Selection{ { 0, 0 } });
	}
	SUBCASE("on several tracks, stopped by the first to reach the end")
	{
		const auto moved = TimelineEdit::MoveKeys(tracks, { { 0, 2 }, { 1, 0 } }, 5.0f);
		CHECK(Times(moved.Tracks[0]["Keys"]) == std::vector<float>{ 0.0f, 0.5f, 1.0f });
		CHECK(Times(moved.Tracks[1]["Keys"]) == std::vector<float>{ 0.5f });
		CHECK(TimelineEdit::MoveKeys(tracks, { { 0, 0 }, { 1, 0 } }, -1.0f).Tracks == tracks);
	}
	SUBCASE("removed")
	{
		CHECK(Times(TimelineEdit::RemoveKeys(tracks, { { 0, 0 }, { 0, 2 }, { 1, 0 } })[0]["Keys"]) == std::vector<float>{ 0.5f });
		CHECK(TimelineEdit::RemoveKeys(tracks, { { 1, 0 } })[1]["Keys"].empty());
	}
}

TEST_CASE("Added keys show what the track showed there, and events move within their clip")
{
	const json tracks = json::array({ Track({ 0.25f, 0.75f }), Track({}) });
	const auto value = [&](float time, bool stepped) {
		json changed = tracks;
		changed[0]["Stepped"] = stepped;
		return TimelineEdit::InsertKey(changed, 0, time)->Tracks[0]["Keys"];
	};
	CHECK(value(0.5f, false)[1]["Value"][0] == 5.0f);
	CHECK(value(0.5f, true)[1]["Value"][0] == 2.5f);
	CHECK(value(0.0f, false)[0]["Value"][0] == 2.5f);
	CHECK(value(1.0f, false)[2]["Value"][0] == 7.5f);
	CHECK(TimelineEdit::InsertKey(tracks, 0, 1.0f)->Selected == TimelineEdit::Selection{ { 0, 2 } });
	CHECK_FALSE(TimelineEdit::InsertKey(tracks, 0, 0.25f));
	CHECK_FALSE(TimelineEdit::InsertKey(tracks, 1, 0.5f));
	std::vector<float> full(PropertyAnimationComponent::MaxKeys);
	for (size_t i = 0; i < full.size(); i++)
		full[i] = static_cast<float>(i) / 1024.0f;
	CHECK_FALSE(TimelineEdit::InsertKey(json::array({ Track(full) }), 0, 0.9f));

	const json events = json::array({ { { "Time", 1.0f } }, { { "Time", 0.5f } }, { { "Time", 9.0f } } });
	CHECK(Times(TimelineEdit::MoveEvents(events, { 0, 1 }, 5.0f, 2.0f)) == std::vector<float>{ 2.0f, 1.5f, 9.0f });
	CHECK(Times(TimelineEdit::MoveEvents(events, { 0, 1 }, -5.0f, 2.0f)) == std::vector<float>{ 0.5f, 0.0f, 9.0f });
	// Past the clip's end already: it can only come back.
	CHECK(Times(TimelineEdit::MoveEvents(events, { 2 }, 1.0f, 2.0f))[2] == 9.0f);
	CHECK(Times(TimelineEdit::MoveEvents(events, { 2 }, -8.0f, 2.0f))[2] == 1.0f);
	CHECK(TimelineEdit::Snap(0.26f, 0.1f) == doctest::Approx(0.3f));
	CHECK(TimelineEdit::Snap(0.26f, 0.0f) == 0.26f);
}

TEST_CASE("A key added to a rotation leaves what the timeline shows as it was")
{
	Scene scene;
	Entity entity = scene.CreateEntity("Turning");
	auto& animation = entity.AddComponent<PropertyAnimationComponent>();
	animation.Tracks.resize(1);
	animation.Tracks[0].Field = "Rotation";
	// 20 degrees through the half turn, not 340 the other way.
	animation.Tracks[0].Keys = { { .Time = 0.0f, .Value = { 0, 0, 170, 0 } }, { .Time = 1.0f, .Value = { 0, 0, -170, 0 } } };
	const auto* info = ComponentRegistry::Find("PropertyAnimation");
	const auto shown = [&](float time) {
		std::string error;
		REQUIRE_MESSAGE(PropertyAnimation::Sample(entity, entity.GetComponent<PropertyAnimationComponent>(), time, error), error);
		return entity.GetComponent<TransformComponent>().Rotation;
	};
	const std::vector<float> times = { 0.1f, 0.25f, 0.5f, 0.8f };
	std::vector<glm::quat> before;
	before.reserve(times.size());
	for (const float time : times)
		before.push_back(shown(time));

	const auto inserted = TimelineEdit::InsertKey(info->Serialize(entity)["Tracks"], 0, 0.5f);
	REQUIRE(inserted);
	CHECK(std::abs(inserted->Tracks[0]["Keys"][1]["Value"][2].get<float>()) == doctest::Approx(180.0f).epsilon(0.001));
	std::string error;
	REQUIRE_MESSAGE(ComponentRegistry::AddOrPatch(entity, "PropertyAnimation", { { "Tracks", inserted->Tracks } }, error), error);
	for (size_t i = 0; i < times.size(); i++)
		CHECK(std::abs(glm::dot(before[i], shown(times[i]))) == doctest::Approx(1.0f).epsilon(0.0001));
}

TEST_CASE("The dope sheet drags, adds and removes keys, each as one undo step")
{
	AnimationHost editor;
	const ImRect canvas = editor.Find("Dope Sheet", "Keys");
	const float rowHeight = canvas.GetHeight() / 3.0f;
	const auto at = [&](float time, int row) {
		const float labels = std::max(ImGui::CalcTextSize("Transform.Translation").x + 12.0f, 60.0f);
		const float left = canvas.Min.x + labels + 5.0f;
		return ImVec2(left + time * (canvas.Max.x - 5.0f - left), canvas.Min.y + (static_cast<float>(row) + 1.5f) * rowHeight);
	};
	// CalcTextSize needs a frame's font.
	ImGui::NewFrame();
	const ImVec2 middle = at(0.5f, 0), target = at(0.7f, 0), empty = at(0.8f, 0), single = at(0.25f, 1), left = at(0.4f, 0), corner = at(1.0f, 1);
	ImGui::EndFrame();

	editor.Host.Drag(middle, target);
	CHECK(Near(editor.KeyTimes(0), { 0.0f, 0.7f, 1.0f }));
	CHECK(editor.History.GetSize() == 1);
	// On a frame: 2 seconds at 30 frames each.
	const float frames = editor.KeyTimes(0)[1] * 60.0f;
	CHECK(frames == doctest::Approx(std::round(frames)).epsilon(0.0001));

	SUBCASE("a click changes nothing")
	{
		editor.Host.Click(target);
		CHECK(editor.History.GetSize() == 1);
	}
	SUBCASE("Escape takes a drag back")
	{
		editor.Host.MoveTo(target);
		editor.Host.Button(true);
		editor.Host.MoveTo(empty);
		editor.Host.MoveTo(middle);
		CHECK(Near(editor.KeyTimes(0), { 0.0f, 0.5f, 1.0f }));
		editor.Host.Press(ImGuiKey_Escape);
		editor.Host.Button(false);
		CHECK(Near(editor.KeyTimes(0), { 0.0f, 0.7f, 1.0f }));
		CHECK(editor.History.GetSize() == 1);
		CHECK_FALSE(editor.History.IsActive());
	}
	SUBCASE("a double-click adds a key and Delete removes it")
	{
		editor.Host.DoubleClick(empty);
		CHECK(Near(editor.KeyTimes(0), { 0.0f, 0.7f, 0.8f, 1.0f }));
		CHECK(editor.History.GetSize() == 2);
		editor.Host.Press(ImGuiKey_Delete);
		CHECK(Near(editor.KeyTimes(0), { 0.0f, 0.7f, 1.0f }));
		CHECK(editor.History.GetSize() == 3);
	}
	SUBCASE("a box selects over rows")
	{
		editor.Host.Drag(left, ImVec2(corner.x + 3.0f, canvas.Max.y - 1.0f));
		editor.Host.Press(ImGuiKey_Delete);
		CHECK(Near(editor.KeyTimes(0), { 0.0f }));
		CHECK(Near(editor.KeyTimes(1), { 0.25f }));
	}
	SUBCASE("another selection during a drag keeps what it did and closes its undo step")
	{
		editor.Host.MoveTo(single);
		editor.Host.Button(true);
		editor.Host.MoveTo(ImVec2(single.x + 100.0f, single.y));
		editor.Session.SetSelections({});
		editor.Host.Frame();
		CHECK_FALSE(editor.History.IsActive());
		editor.Host.Button(false);
		CHECK(editor.KeyTimes(1)[0] > 0.3f);
	}
}

TEST_CASE("The ruler scrubs the scene as one undo step")
{
	AnimationHost editor;
	const ImRect canvas = editor.Find("Dope Sheet", "Keys");
	const float y = canvas.Min.y + 4.0f;
	editor.Host.Drag({ canvas.Max.x - 5.0f, y }, { canvas.Max.x - 5.0f, y });
	const float end = editor.Actor().GetComponent<TransformComponent>().Translation.x;
	CHECK(end == doctest::Approx(0.0f));
	editor.Host.Drag({ canvas.Max.x - 100.0f, y }, { canvas.Max.x - 200.0f, y });
	CHECK(editor.Actor().GetComponent<TransformComponent>().Translation.x > 1.0f);
	CHECK_FALSE(editor.History.IsActive());
	CHECK(editor.History.GetSize() <= 2);
}

TEST_CASE("Curves drag a key's value, and with Shift nothing but the value")
{
	AnimationHost editor;
	ImGuiWindow* window = ImGui::FindWindowByName("Property Animation");
	ImGuiTabBar* bar = ImGui::GetCurrentContext()->TabBars.GetByKey(window->GetID("Views"));
	REQUIRE(bar);
	REQUIRE(bar->Tabs.Size == 2);
	bar->NextSelectedTabId = bar->Tabs[1].ID;
	editor.Host.Frame();
	editor.Host.Frame();
	const ImRect canvas = editor.Find("Curves", "Curve");
	// Values from 0 to 10 with a tenth of margin, 200 pixels high; labels take 60 and half a key 5.
	const float left = canvas.Min.x + 65.0f, right = canvas.Max.x - 5.0f;
	const ImVec2 key((left + right) * 0.5f, canvas.Max.y - 11.0f / 12.0f * 200.0f);
	const auto value = [&](size_t index) { return editor.Actor().GetComponent<PropertyAnimationComponent>().Tracks[0].Keys[index].Value; };
	ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true);
	editor.Host.Drag(key, { key.x + 20.0f, key.y + 100.0f });
	ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false);
	CHECK(value(1).x == doctest::Approx(4.0f).epsilon(0.03));
	CHECK(value(1).y == 0.0f);
	CHECK(editor.KeyTimes(0)[1] == 0.5f);
	CHECK(value(0).x == 0.0f);
	CHECK(editor.History.GetSize() == 1);
}

TEST_CASE("Clip events are dragged on their clip's timeline")
{
	AnimationHost editor;
	Entity actor = editor.Actor();
	actor.RemoveComponent<PropertyAnimationComponent>();
	actor.AddComponent<AnimatorComponent>().Events = { { .Clip = "", .Time = 0.5f, .Name = "Step" }, { .Clip = "Run", .Time = 0.2f, .Name = "Other" } };
	editor.History.Reset(SceneSerializer::SerializeScene(*editor.Session.GetScene()));
	ImGuiWindow* window = ImGui::FindWindowByName("Property Animation");
	window->StateStorage.SetInt(window->GetID("Clip Events"), 1);
	editor.Host.Frame();
	editor.Host.Frame();
	const ImRect canvas = editor.Find(nullptr, "Events");
	// Unknown length: one second.
	const float left = canvas.Min.x + 60.0f + 5.0f, right = canvas.Max.x - 5.0f, y = canvas.Max.y - 6.0f;
	const auto x = [&](float time) { return left + time * (right - left); };
	editor.Host.Drag({ x(0.5f), y }, { x(0.8f), y });
	const auto& events = editor.Actor().GetComponent<AnimatorComponent>().Events;
	REQUIRE(events.size() == 2);
	CHECK(events[0].Time == doctest::Approx(0.8f).epsilon(0.01));
	CHECK(events[1].Time == 0.2f);
	CHECK(editor.History.GetSize() == 1);
	editor.Host.DoubleClick({ x(0.3f), y });
	REQUIRE(editor.Actor().GetComponent<AnimatorComponent>().Events.size() == 3);
	CHECK(editor.Actor().GetComponent<AnimatorComponent>().Events[2].Name == "Step");
	CHECK(editor.History.GetSize() == 2);
}

TEST_CASE("Graph states have places of their own, which playback ignores")
{
	AnimationGraphDraft draft;
	std::string error;
	json data = AnimationGraphDraft::Default();
	data["States"].push_back({ { "Name", "Run" }, { "Clip", "" } });
	data["States"].push_back({ { "Name", "Jump" }, { "Clip", "" } });
	REQUIRE_MESSAGE(draft.SetData(data, error), error);
	const json before = draft.Data;
	draft.PlaceNewState(2);
	CHECK(draft.Data == before);

	const glm::vec2 second = draft.GetPosition(2);
	draft.MoveState(1, { -300.4f, 77.0f });
	CHECK(draft.GetPosition(1) == glm::vec2(-300.0f, 77.0f));
	// The others stay where they were, also when one before them goes.
	CHECK(draft.GetPosition(2) == second);
	draft.RemoveState(0);
	CHECK(draft.GetPosition(1) == second);
	draft.Data["States"].push_back({ { "Name", "New" }, { "Clip", "" } });
	draft.PlaceNewState(2);
	for (size_t i = 0; i < 2; i++)
	{
		const glm::vec2 distance = glm::abs(draft.GetPosition(i) - draft.GetPosition(2));
		CHECK((distance.x >= AnimationGraphDraft::NodeSize.x || distance.y >= AnimationGraphDraft::NodeSize.y));
	}
	draft.MoveState(0, { 1e9f, 0.0f });
	CHECK_MESSAGE(draft.Validate(error), error);

	for (const json& position : { json("x"), json{ 1 }, json{ 1, 2, 3 }, json{ 1, "a" }, json{ 1e30, 0 }, json{ 200000, 0 } })
	{
		json bad = data;
		bad["States"][0]["Position"] = position;
		CAPTURE(position.dump());
		CHECK_FALSE(AnimationGraph::FromJson(bad, error));
	}
}

TEST_CASE("Dragging a graph node is one undo step of the draft")
{
	SueviteTest::TempProject project("GraphNodes");
	json data = AnimationGraphDraft::Default();
	data["States"].push_back({ { "Name", "Run" }, { "Clip", "" } });
	project.WriteFile("Assets/Test.banimgraph", data.dump());
	SueviteTest::ImGuiTestContext imgui;
	CommandRegistry commands;
	AutomationSession session;
	EditorHistory history;
	EditorContext context(commands, session, history);
	AnimationGraphPanel panel(context);
	std::string error;
	REQUIRE_MESSAGE(panel.Open("Assets/Test.banimgraph", error), error);
	PanelHost host([&] { panel.OnImGuiRender(); });
	host.Frame();
	host.Frame();
	ImGuiWindow* canvas = nullptr;
	for (ImGuiWindow* window : ImGui::GetCurrentContext()->Windows)
		if (std::string_view(window->Name).find("/Graph_") != std::string_view::npos)
			canvas = window;
	REQUIRE(canvas);
	// Framed: the two nodes, 180 apart, in the middle.
	const ImVec2 run(canvas->InnerRect.GetCenter().x + 90.0f, canvas->InnerRect.GetCenter().y);
	const glm::vec2 before = panel.GetDraft().GetPosition(1);
	CHECK_FALSE(panel.IsDirty());
	host.Drag(run, { run.x + 60.0f, run.y + 40.0f });
	const glm::vec2 moved = panel.GetDraft().GetPosition(1) - before;
	CHECK(moved.x == doctest::Approx(60.0f).epsilon(0.03));
	CHECK(moved.y == doctest::Approx(40.0f).epsilon(0.03));
	CHECK(panel.IsDirty());
	AnimationGraphDraft undone = panel.GetDraft();
	REQUIRE(undone.Undo());
	CHECK_FALSE(undone.IsDirty());

	// The background moves the view, not the states.
	host.Drag({ canvas->InnerRect.Min.x + 5.0f, canvas->InnerRect.Max.y - 15.0f }, { canvas->InnerRect.Min.x + 85.0f, canvas->InnerRect.Max.y - 15.0f });
	CHECK(panel.GetDraft().GetPosition(1) - before == moved);
}
