// Everyday editing: copying and pasting entities, importing files, moving folders, undo across moved assets, search and
// renaming. The commands run as in the CLI; the editor's part of them runs through EditorContext.
#include "AssetPaths.h"
#include "AutomationTestUtils.h"
#include "EditorContext.h"
#include "SearchFilter.h"
#include "TestUtils.h"

#include <Suevite/Asset/AssetImport.h>
#include <Suevite/Asset/AssetRegistry.h>
#include <Suevite/Automation/AutomationSession.h>
#include <Suevite/Automation/CommandRegistry.h>
#include <Suevite/Automation/EditorHistory.h>
#include <Suevite/Automation/EditorSelection.h>
#include <Suevite/Core/FileSystem.h>
#include <Suevite/Core/JsonUtils.h>
#include <Suevite/Project/Project.h>
#include <Suevite/Scene/Entity.h>
#include <Suevite/Scene/EntityClipboard.h>
#include <Suevite/Scene/Scene.h>
#include <Suevite/Scene/SceneSerializer.h>

#include <doctest/doctest.h>
#include <glm/gtc/epsilon.hpp>
#include <imgui.h>

#include <algorithm>
#include <utility>

using namespace Suevite;
using json = nlohmann::json;
using SueviteTest::Contains;
using SueviteTest::Run;
using SueviteTest::RunError;

namespace {

	bool Near(const glm::vec3& a, const glm::vec3& b)
	{
		return glm::all(glm::epsilonEqual(a, b, 1e-4f));
	}

	// The editor's side of a session, as EditorLayer connects it.
	struct EditorHost
	{
		EditorHost()
		{
			IMGUI_CHECKVERSION();
			ImGuiContext = ImGui::CreateContext();
			RegisterEditorSelectionCommands(Commands);
			Session.OnAssetMoved = [this](const std::string& from, const std::string& to) { Context.OnAssetMoved(from, to); };
			Session.OnSceneChanged = [this] { History.Reset(SceneSerializer::SerializeScene(*Session.GetEditScene())); };
		}
		~EditorHost() { ImGui::DestroyContext(ImGuiContext); }

		json Do(const std::string& command, const json& params = json::object())
		{
			const auto result = Context.Execute(command, params);
			REQUIRE_MESSAGE(result, command, ": ", Context.StatusMessage);
			Context.CommitHistory();
			return *result;
		}
		// As EditorLayer::RestoreState.
		bool Restore(json& state, std::string& error)
		{
			Context.FollowMovedAssets(state);
			auto scene = CreateRef<Scene>();
			if (!SceneSerializer::DeserializeScene(*scene, state, error))
				return false;
			state = SceneSerializer::SerializeScene(*scene);
			auto callback = std::exchange(Session.OnSceneChanged, nullptr);
			Session.SetEditScene(scene, Session.GetScenePath());
			Session.OnSceneChanged = std::move(callback);
			return true;
		}
		bool Undo()
		{
			return History.Undo([this](json& state, std::string& error) { return Restore(state, error); });
		}
		bool Redo()
		{
			return History.Redo([this](json& state, std::string& error) { return Restore(state, error); });
		}
		std::string Script(const std::string& entity) { return Session.GetScene()->FindEntityByName(entity).GetComponent<ScriptComponent>().Script; }

		::ImGuiContext* ImGuiContext = nullptr;
		CommandRegistry Commands;
		AutomationSession Session;
		EditorHistory History;
		EditorContext Context{ Commands, Session, History };
	};

}

TEST_CASE("Copied entities paste with new IDs, their own references and their place in the world")
{
	Scene scene;
	Entity base = scene.CreateEntity("Base");
	base.GetComponent<TransformComponent>().Translation = { 10, 0, 0 };
	base.GetComponent<TransformComponent>().Scale = glm::vec3(2);
	Entity door = scene.CreateEntity("Door");
	door.GetComponent<TransformComponent>().Translation = { 1, 2, 3 };
	REQUIRE(scene.SetParent(door, base, false));
	Entity handle = scene.CreateEntity("Handle");
	REQUIRE(scene.SetParent(handle, door, false));
	Entity outside = scene.CreateEntity("Outside");
	door.AddComponent<JointComponent>().ConnectedEntity = handle.GetUUID();
	handle.AddComponent<JointComponent>().ConnectedEntity = outside.GetUUID();
	const json before = SceneSerializer::SerializeScene(scene);

	// The child goes along with its parent, however often it is named.
	const json document = EntityClipboard::Copy(scene, { handle, door, door });
	CHECK(SceneSerializer::SerializeScene(scene) == before);
	REQUIRE(document["Entities"].size() == 2);
	std::string error;
	const auto parsed = EntityClipboard::FromText(document.dump(), error);
	REQUIRE_MESSAGE(parsed, error);

	SUBCASE("in the same scene, as a root")
	{
		std::vector<std::string> warnings;
		const auto roots = EntityClipboard::Paste(scene, *parsed, {}, warnings, error);
		REQUIRE_MESSAGE(roots, error);
		REQUIRE(roots->size() == 1);
		Entity copy = roots->front();
		CHECK(copy.GetName() == "Door");
		CHECK(copy.GetUUID() != door.GetUUID());
		CHECK_FALSE(copy.GetParent());
		CHECK(Near(glm::vec3(scene.GetWorldTransform(copy)[3]), { 12, 4, 6 }));
		CHECK(Near(copy.GetComponent<TransformComponent>().Scale, glm::vec3(2)));
		REQUIRE(copy.GetChildren().size() == 1);
		Entity handleCopy = copy.GetChildren().front();
		CHECK(copy.GetComponent<JointComponent>().ConnectedEntity == handleCopy.GetUUID());
		CHECK(handleCopy.GetComponent<JointComponent>().ConnectedEntity == outside.GetUUID());
		CHECK(warnings.empty());
	}
	SUBCASE("under a parent, where it stays in place")
	{
		std::vector<std::string> warnings;
		const auto roots = EntityClipboard::Paste(scene, *parsed, base, warnings, error);
		REQUIRE_MESSAGE(roots, error);
		CHECK(roots->front().GetParent() == base);
		CHECK(Near(glm::vec3(scene.GetWorldTransform(roots->front())[3]), { 12, 4, 6 }));
		CHECK(Near(roots->front().GetComponent<TransformComponent>().Translation, { 1, 2, 3 }));
	}
	SUBCASE("in another scene, which says what is missing")
	{
		SueviteTest::TempProject project("PasteMissing");
		json withAsset = *parsed;
		withAsset["Entities"][0]["Components"]["Script"] = { { "Script", "Assets/Gone.lua" } };
		Scene other;
		std::vector<std::string> warnings;
		REQUIRE_MESSAGE(EntityClipboard::Paste(other, withAsset, {}, warnings, error), error);
		REQUIRE(warnings.size() == 2);
		CHECK(Contains(warnings[0], "'Handle': Joint.ConnectedEntity"));
		CHECK(Contains(warnings[1], "Assets/Gone.lua"));
	}
}

TEST_CASE("Clipboard text that is no copied entities is refused, and a failed paste leaves nothing behind")
{
	std::string error;
	for (const char* text : { "", "hello", "[]", "{}", R"({"Format":"SueviteScene","Version":4,"Entities":[{}]})", R"({"Format":"SueviteEntities","Entities":[{}]})", R"({"Format":"SueviteEntities","Version":99,"Entities":[{}]})", R"({"Format":"SueviteEntities","Version":4,"Entities":[]})", R"({"Format":"SueviteEntities","Version":4,"Entities":{}})" })
	{
		CAPTURE(text);
		error.clear();
		CHECK_FALSE(EntityClipboard::FromText(text, error));
		CHECK_FALSE(error.empty());
	}
	Scene scene;
	scene.CreateEntity("Kept");
	const json good = SceneSerializer::SerializeEntityTree(scene.CreateEntity("Good"))[0];
	const json before = SceneSerializer::SerializeScene(scene);
	std::vector<std::string> warnings;
	json bad = good;
	bad["ID"] = 77;
	bad["Components"]["Transform"]["Translation"] = "nowhere";
	CHECK_FALSE(EntityClipboard::Paste(scene, { { "Format", "SueviteEntities" }, { "Version", 4 }, { "Entities", { good, bad } } }, {}, warnings, error));
	CHECK(SceneSerializer::SerializeScene(scene) == before);

	// A parent at the hierarchy's limit.
	Entity deepest = scene.CreateEntity("Top");
	for (uint32_t depth = 1; depth < Scene::MaxHierarchyDepth; depth++)
	{
		Entity child = scene.CreateEntity("Level");
		if (!scene.SetParent(child, deepest, false))
			break;
		deepest = child;
	}
	const size_t count = scene.GetAllEntitiesOrdered().size();
	Entity parent = scene.CreateEntity("Parent");
	REQUIRE(scene.SetParent(scene.CreateEntity("Child"), parent, false));
	const json tree = EntityClipboard::Copy(scene, { parent });
	scene.DestroyEntity(parent);
	CHECK_FALSE(EntityClipboard::Paste(scene, tree, deepest, warnings, error));
	CHECK(Contains(error, "deeper"));
	CHECK(scene.GetAllEntitiesOrdered().size() == count);
}

TEST_CASE("The editor copies the selection through the clipboard and pastes it as one undo step")
{
	SueviteTest::TempProject project("EditorPaste");
	EditorHost editor;
	editor.Do("scene.new", { { "empty", true } });
	editor.Do("entity.create", { { "name", "Room" } });
	const uint64_t lamp = editor.Do("entity.create", { { "name", "Lamp" }, { "parent", "Room" } })["id"];
	const size_t entries = editor.History.GetSize();

	CHECK_FALSE(editor.Context.CopySelection());
	editor.Session.SetSelections({ UUID(lamp) });
	REQUIRE(editor.Context.CopySelection());
	CHECK(editor.History.GetSize() == entries);
	// Beside what is selected.
	REQUIRE(editor.Context.PasteEntities(editor.Context.GetPasteParent()));
	Scene& scene = *editor.Session.GetScene();
	const auto lamps = scene.FindEntitiesByName("Lamp");
	REQUIRE(lamps.size() == 2);
	CHECK(lamps[1].GetParent().GetName() == "Room");
	CHECK(editor.Session.GetSelection() == lamps[1].GetUUID());
	CHECK(editor.History.GetSize() == entries + 1);
	CHECK(editor.History.UndoName() == "Paste Entities");
	REQUIRE(editor.Undo());
	CHECK(editor.Session.GetScene()->FindEntitiesByName("Lamp").size() == 1);

	ImGui::SetClipboardText("not entities");
	CHECK_FALSE(editor.Context.PasteEntities(0));
	CHECK(Contains(editor.Context.StatusMessage, "no copied entities"));
}

TEST_CASE("entity.paste reaches the running copy in Play and starts its scripts")
{
	SueviteTest::TempProject project("PlayPaste");
	CommandRegistry registry;
	AutomationSession session;
	project.WriteFile("Assets/Mark.lua", "local M = {}\nfunction M:OnCreate() self.Entity:SetComponent('Tag', { Tag = 'Started' }) end\nreturn M\n");
	Run(registry, session, "scene.new", { { "empty", true } });
	Run(registry, session, "entity.create", { { "name", "Marker" }, { "components", { { "Script", { { "Script", "Assets/Mark.lua" } } } } } });
	const json document = Run(registry, session, "entity.copy", { { "entities", { "Marker" } } });
	Run(registry, session, "play.start");
	const json pasted = Run(registry, session, "entity.paste", { { "data", document } });
	REQUIRE(pasted["entities"].size() == 1);
	const UUID id(pasted["entities"][0]["id"].get<uint64_t>());
	CHECK(session.GetScene()->GetEntityByUUID(id).GetName() == "Started");
	Run(registry, session, "play.stop");
	CHECK_FALSE(session.GetScene()->GetEntityByUUID(id));
	CHECK_FALSE(RunError(registry, session, "entity.copy", { { "entities", json::array() } }).empty());
	CHECK_FALSE(RunError(registry, session, "entity.paste", { { "data", { { "Format", "Other" } } } }).empty());
}

TEST_CASE("Moving a folder keeps identities and migrates every reference into it")
{
	SueviteTest::TempProject project("FolderMove");
	CommandRegistry registry;
	AutomationSession session;
	project.WriteFile("Assets/Old/Deep/Player.lua", "return {}");
	project.WriteFile("Assets/Older/Other.lua", "return {}");
	Run(registry, session, "scene.new", { { "name", "Start" }, { "empty", true } });
	Run(registry, session, "entity.create", { { "name", "Player" }, { "components", { { "Script", { { "Script", "Assets/Old/Deep/Player.lua" } } } } } });
	Run(registry, session, "entity.create", { { "name", "Other" }, { "components", { { "Script", { { "Script", "Assets/Older/Other.lua" } } } } } });
	Run(registry, session, "scene.save", { { "path", "Assets/Old/Start.bscene" } });
	Run(registry, session, "project.set", { { "startScene", "Assets/Old/Start.bscene" } });
	std::string error;
	REQUIRE(FileSystem::WriteTextFile(Project::ResolvePath("Assets/Legacy.bscene"), SceneSerializer::SerializeScene(*session.GetScene()).dump()));
	const json id = Run(registry, session, "asset.id", { { "path", "Assets/Old/Deep/Player.lua" } })["uuid"];
	Run(registry, session, "asset.refresh");
	std::vector<std::pair<std::string, std::string>> moves;
	session.OnAssetMoved = [&](const std::string& from, const std::string& to) { moves.emplace_back(from, to); };

	SUBCASE("to a new place")
	{
		const json result = Run(registry, session, "asset.move_folder", { { "from", "Assets/Old" }, { "to", "Assets/New/Place" } });
		CHECK(result["files"].size() == 2);
		CHECK(moves.size() == 2);
		CHECK_FALSE(FileSystem::Exists(Project::ResolvePath("Assets/Old")));
		CHECK(Run(registry, session, "asset.resolve", { { "uuid", id } })["path"] == "Assets/New/Place/Deep/Player.lua");
		CHECK(Run(registry, session, "asset.id", { { "path", "Assets/New/Place/Deep/Player.lua" } })["uuid"] == id);
		CHECK(session.GetScenePath() == "Assets/New/Place/Start.bscene");
		CHECK(Project::GetActive()->GetConfig().StartScene == "Assets/New/Place/Start.bscene");
		CHECK(session.GetScene()->FindEntityByName("Player").GetComponent<ScriptComponent>().Script == "Assets/New/Place/Deep/Player.lua");
		// Only a name it begins with.
		CHECK(session.GetScene()->FindEntityByName("Other").GetComponent<ScriptComponent>().Script == "Assets/Older/Other.lua");
		for (const char* file : { "Assets/Legacy.bscene", "Assets/New/Place/Start.bscene" })
		{
			const auto scene = SceneSerializer::LoadScene(Project::ResolvePath(file), error);
			REQUIRE_MESSAGE(scene, error);
			CHECK(scene->FindEntityByName("Player").GetComponent<ScriptComponent>().Script == "Assets/New/Place/Deep/Player.lua");
		}
		const auto reloaded = Project::Load(Project::GetActive()->GetDirectory(), error);
		REQUIRE_MESSAGE(reloaded, error);
		CHECK(reloaded->GetConfig().StartScene == "Assets/New/Place/Start.bscene");
		// What the command wrote is no change for the file watcher.
		CHECK(Run(registry, session, "asset.refresh")["changed"].empty());
	}
	SUBCASE("refused, which changes nothing")
	{
		const auto legacy = FileSystem::ReadTextFile(Project::ResolvePath("Assets/Legacy.bscene"));
		CHECK(Contains(RunError(registry, session, "asset.move_folder", { { "from", "Assets/Old" }, { "to", "Assets/Old/Deep/Inside" } }), "into itself"));
		CHECK_FALSE(RunError(registry, session, "asset.move_folder", { { "from", "Assets/Old" }, { "to", "Assets/Older" } }).empty());
		CHECK_FALSE(RunError(registry, session, "asset.move_folder", { { "from", "Assets" }, { "to", "Assets/All" } }).empty());
		CHECK_FALSE(RunError(registry, session, "asset.move_folder", { { "from", "Assets/Old" }, { "to", "Elsewhere" } }).empty());
		CHECK_FALSE(RunError(registry, session, "asset.move_folder", { { "from", "Assets/Legacy.bscene" }, { "to", "Assets/File" } }).empty());
		CHECK(moves.empty());
		CHECK(FileSystem::Exists(Project::ResolvePath("Assets/Old/Deep/Player.lua")));
		CHECK(FileSystem::ReadTextFile(Project::ResolvePath("Assets/Legacy.bscene")) == legacy);
	}
}

TEST_CASE("Undo and redo across a moved asset keep naming the file where it is now")
{
	SueviteTest::TempProject project("UndoAcrossMove");
	EditorHost editor;
	project.WriteFile("Assets/Scripts/A.lua", "return {}");
	editor.Do("scene.new", { { "empty", true } });
	editor.Do("entity.create", { { "name", "Actor" }, { "components", { { "Script", { { "Script", "Assets/Scripts/A.lua" } } } } } });
	editor.Do("entity.rename", { { "entity", "Actor" }, { "name", "Hero" } });
	const size_t entries = editor.History.GetSize();

	editor.Do("asset.move", { { "from", "Assets/Scripts/A.lua" }, { "to", "Assets/Scripts/B.lua" } });
	CHECK(editor.Script("Hero") == "Assets/Scripts/B.lua");
	// Undo could not move the file back, so the move is no step of its own.
	CHECK(editor.History.GetSize() == entries);
	REQUIRE(editor.Undo());
	CHECK(editor.Script("Actor") == "Assets/Scripts/B.lua");
	editor.Do("asset.move_folder", { { "from", "Assets/Scripts" }, { "to", "Assets/Code" } });
	REQUIRE(editor.Redo());
	CHECK(editor.Script("Hero") == "Assets/Code/B.lua");

	SUBCASE("also in a component that undo brings back")
	{
		// Its undo entry holds the path as it was then, unlike the scene.
		editor.Do("component.remove", { { "entity", "Hero" }, { "component", "Script" } });
		editor.Do("asset.move", { { "from", "Assets/Code/B.lua" }, { "to", "Assets/Code/C.lua" } });
		REQUIRE(editor.Undo());
		CHECK(editor.Script("Hero") == "Assets/Code/C.lua");
		REQUIRE(editor.Redo());
		REQUIRE(editor.Undo());
		CHECK(editor.Script("Hero") == "Assets/Code/C.lua");
		// All the way back, over every move.
		editor.Do("component.remove", { { "entity", "Hero" }, { "component", "Script" } });
		editor.Do("asset.move", { { "from", "Assets/Code/C.lua" }, { "to", "Assets/Scripts/A.lua" } });
		REQUIRE(editor.Undo());
		CHECK(editor.Script("Hero") == "Assets/Scripts/A.lua");
	}
	SUBCASE("and a new file at the old path is itself")
	{
		const auto follow = [&](const std::string& path) {
			json scene = { { "Entities", { { { "Components", { { "Script", { { "Script", path } } } } } } } } };
			editor.Context.FollowMovedAssets(scene);
			return scene["Entities"][0]["Components"]["Script"]["Script"].get<std::string>();
		};
		CHECK(follow("Assets/Scripts/A.lua") == "Assets/Code/B.lua");
		CHECK(follow("Assets/Never.lua") == "Assets/Never.lua");
		project.WriteFile("Assets/Scripts/A.lua", "return {}");
		CHECK(follow("Assets/Scripts/A.lua") == "Assets/Scripts/A.lua");
	}
}

TEST_CASE("asset.import copies files and folders, and nothing at all when it is refused")
{
	SueviteTest::TempProject project("ImportTarget");
	SueviteTest::TempDirectory outside("ImportSource");
	const auto write = [&](const std::string& path, const std::string& text) {
		REQUIRE(FileSystem::WriteTextFile(outside.GetPath() / FileSystem::PathFromUtf8(path), text));
	};
	const auto source = [&](const std::string& path) { return FileSystem::PathToUtf8(outside.GetPath() / FileSystem::PathFromUtf8(path)); };
	const auto read = [](const std::string& path) { return FileSystem::ReadTextFile(Project::ResolvePath(path)); };
	CommandRegistry registry;
	AutomationSession session;
	write("Pack/Scripts/Tür.lua", "return 1");
	write("Pack/readme.txt", "text");
	write("Pack/.git/config", "hidden");
	write("Pack/odd#name.png", "x");
	write("single.lua", "return 2");

	SUBCASE("a folder with its structure and a file")
	{
		const json params = { { "files", { source("Pack"), source("single.lua") } }, { "folder", "Assets/In" } };
		json dry = params;
		dry["dryRun"] = true;
		const json plan = Run(registry, session, "asset.import", dry);
		CHECK(plan["files"].size() == 3);
		CHECK_FALSE(FileSystem::Exists(Project::ResolvePath("Assets/In")));
		const json result = Run(registry, session, "asset.import", params);
		CHECK(result["files"].size() == 3);
		CHECK(result["replaced"].empty());
		REQUIRE(result["warnings"].size() == 1);
		CHECK(Contains(result["warnings"][0].get<std::string>(), "odd#name"));
		CHECK(read("Assets/In/Pack/Scripts/Tür.lua") == "return 1");
		CHECK(read("Assets/In/single.lua") == "return 2");
		CHECK_FALSE(FileSystem::Exists(Project::ResolvePath("Assets/In/Pack/.git")));
		CHECK(Run(registry, session, "asset.refresh")["changed"].empty());
		// The sources stay.
		CHECK(FileSystem::Exists(outside.GetPath() / "single.lua"));
	}
	SUBCASE("a name that is taken, until told to replace it")
	{
		project.WriteFile("Assets/single.lua", "mine");
		const json id = Run(registry, session, "asset.id", { { "path", "Assets/single.lua" } })["uuid"];
		const json params = { { "files", { source("Pack"), source("single.lua") } } };
		CHECK(Contains(RunError(registry, session, "asset.import", params), "Assets/single.lua"));
		CHECK(read("Assets/single.lua") == "mine");
		CHECK_FALSE(FileSystem::Exists(Project::ResolvePath("Assets/Pack")));
		json replace = params;
		replace["replace"] = true;
		CHECK(Run(registry, session, "asset.import", replace)["replaced"] == json{ "Assets/single.lua" });
		CHECK(read("Assets/single.lua") == "return 2");
		CHECK(Run(registry, session, "asset.id", { { "path", "Assets/single.lua" } })["uuid"] == id);
	}
	SUBCASE("identities from another project, unless this one has them")
	{
		project.WriteFile("Assets/mine.lua", "mine");
		const json mine = Run(registry, session, "asset.id", { { "path", "Assets/mine.lua" } })["uuid"];
		const auto meta = ParseJson(*read("Assets/mine.lua.meta"));
		write("copy.lua", "copy");
		write("copy.lua.meta", meta.dump());
		json other = meta;
		for (auto& [key, value] : other.items())
			if (value == mine)
				value = "4242";
		REQUIRE(other != meta);
		write("single.lua.meta", other.dump());
		Run(registry, session, "asset.import", { { "files", { source("copy.lua"), source("single.lua") } } });
		CHECK(Run(registry, session, "asset.id", { { "path", "Assets/single.lua" } })["uuid"] == "4242");
		CHECK(Run(registry, session, "asset.id", { { "path", "Assets/copy.lua" } })["uuid"] != mine);
		CHECK(Run(registry, session, "asset.resolve", { { "uuid", mine } })["path"] == "Assets/mine.lua");
	}
	SUBCASE("sources that cannot be imported")
	{
		write("Other/single.lua", "return 3");
		const auto refused = [&](const json& files) { return RunError(registry, session, "asset.import", { { "files", files } }); };
		CHECK(Contains(refused({ source("single.lua"), source("Other/single.lua") }), "would both become"));
		CHECK_FALSE(refused({ source("missing.lua") }).empty());
		CHECK_FALSE(refused(json::array()).empty());
		project.WriteFile("Assets/here.lua", "x");
		CHECK(Contains(refused({ FileSystem::PathToUtf8(Project::ResolvePath("Assets/here.lua")) }), "asset.move"));
		CHECK(Contains(refused({ FileSystem::PathToUtf8(project.GetDirectory()) }), "asset.move"));
		CHECK_FALSE(RunError(registry, session, "asset.import", { { "files", { source("single.lua") } }, { "folder", "Assets/../Out" } }).empty());
		CHECK_FALSE(FileSystem::Exists(Project::ResolvePath("Assets/single.lua")));
	}
	SUBCASE("a file where another needs a folder")
	{
		write("Files/Pack", "a file");
		write("Files/PACK", "a file");
		const auto refused = [&](const json& files, const std::string& folder = "Assets") {
			// Dry runs must refuse what the import would.
			const std::string error = RunError(registry, session, "asset.import", { { "files", files }, { "folder", folder }, { "dryRun", true } });
			CHECK(RunError(registry, session, "asset.import", { { "files", files }, { "folder", folder }, { "replace", true } }) == error);
			return error;
		};
		CHECK(Contains(refused({ source("Files/Pack"), source("Pack") }), "has to be a folder"));
		CHECK(Contains(refused({ source("Pack"), source("Files/Pack") }), "has to be a folder"));
		CHECK(Contains(refused({ source("Files/PACK"), source("Pack") }), "has to be a folder"));
		CHECK_FALSE(FileSystem::Exists(Project::ResolvePath("Assets/Pack")));
		CHECK_FALSE(FileSystem::Exists(Project::ResolvePath("Assets/PACK")));

		// On disk already: the file before it must not be imported either.
		project.WriteFile("Assets/Pack", "mine");
		CHECK(Contains(refused({ source("single.lua"), source("Pack") }), "'Assets/Pack' exists and is not a folder"));
		CHECK(Contains(refused({ source("single.lua") }, "Assets/Pack"), "'Assets/Pack' exists and is not a folder"));
		CHECK(read("Assets/Pack") == "mine");
		CHECK_FALSE(FileSystem::Exists(Project::ResolvePath("Assets/single.lua")));

		// A name that only begins like the folder's is no conflict.
		write("Pack.lua", "x");
		CHECK(Run(registry, session, "asset.import", { { "files", { source("Pack.lua"), source("Pack") } }, { "folder", "Assets/In" } })["files"].size() == 3);
	}
	SUBCASE("a glTF without its buffer")
	{
		write("model.gltf", R"({"asset":{"version":"2.0"},"buffers":[{"uri":"my%20data.bin","byteLength":4},{"uri":"data:,","byteLength":0}]})");
		const json result = Run(registry, session, "asset.import", { { "files", { source("model.gltf") } } });
		REQUIRE(result["warnings"].size() == 1);
		CHECK(Contains(result["warnings"][0].get<std::string>(), "my data.bin"));
	}
}

TEST_CASE("Search matches every word in any case, and components in the hierarchy")
{
	Scene scene;
	Entity lamp = scene.CreateEntity("Street Lamp 2");
	lamp.AddComponent<PointLightComponent>();
	Entity sun = scene.CreateEntity("Sun");
	CHECK(SearchFilter("").IsEmpty());
	CHECK(SearchFilter("  ").IsEmpty());
	CHECK(SearchFilter("c:").IsEmpty());
	CHECK(SearchFilter("lamp STREET").Matches(lamp));
	CHECK_FALSE(SearchFilter("lamp sun").Matches(lamp));
	CHECK(SearchFilter("C:light").Matches(lamp));
	CHECK(SearchFilter("c:light street").Matches(lamp));
	CHECK_FALSE(SearchFilter("c:light").Matches(sun));
	CHECK_FALSE(SearchFilter("c:light c:rigid").Matches(lamp));
	CHECK(SearchFilter("play lua").Matches("Player.LUA"));
	CHECK_FALSE(SearchFilter("c:light").Matches("Light.lua"));
}

TEST_CASE("Renaming keeps the extension and refuses names some platform or asset key cannot hold")
{
	SueviteTest::TempProject project("AssetNames");
	project.WriteFile("Assets/Dir/Player.lua", "x");
	project.WriteFile("Assets/Dir/Taken.lua", "x");
	std::string error;
	CHECK(AssetPaths::GetEditableName("Assets/Dir/Player.lua", false) == "Player");
	CHECK(AssetPaths::GetEditableName("Assets/v1.2", true) == "v1.2");
	CHECK(AssetPaths::Rename("Assets/Dir/Player.lua", false, "Hero", error) == "Assets/Dir/Hero.lua");
	CHECK(AssetPaths::Rename("Assets/Dir/Player.lua", false, "Игрок (2)", error) == "Assets/Dir/Игрок (2).lua");
	CHECK(AssetPaths::Rename("Assets/Dir", true, "Dir.old", error) == "Assets/Dir.old");
	for (const char* name : { "", " a", "a ", ".a", "a.", "a/b", "a\\b", "a:b", "a#b", "a?", "CON", "nul", "com1.x", "a\nb", "Player", "Taken" })
	{
		CAPTURE(name);
		error.clear();
		CHECK_FALSE(AssetPaths::Rename("Assets/Dir/Player.lua", false, name, error));
		CHECK_FALSE(error.empty());
	}
	CHECK(AssetPaths::MoveInto("Assets/Dir/Player.lua", "Assets") == "Assets/Player.lua");
	CHECK_FALSE(AssetPaths::MoveInto("Assets/Dir/Player.lua", "Assets/Dir"));
}
