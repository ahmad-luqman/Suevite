// Sessions that change scenes, and clients that come back.

#include "NetworkTestUtils.h"

#include <Suevite/Network/NetToken.h>

using namespace Suevite;
using namespace NetworkTestUtils;

namespace {

	// Two levels with the same networked crate (one ID, as after a restart), a wall each, and a networked manager. Peers
	// start in the first one, by its path.
	class Levels
	{
	public:
		static constexpr uint64_t Crate = 100;
		static constexpr uint64_t WallA = 201;
		static constexpr uint64_t WallB = 202;
		static constexpr const char* A = "Assets/Scenes/A.bscene";
		static constexpr const char* B = "Assets/Scenes/B.bscene";

		explicit Levels(const std::string& name)
			: m_Project(name)
		{
			Write(A, 1.0f, WallA);
			Write(B, 2.0f, WallB);
		}

		void Write(const std::string& path, float x, uint64_t wall)
		{
			Scene scene;
			Entity crate = CreateNetworked(scene, "Crate", Crate, { x, 0.0f, 0.0f });
			scene.SetParent(scene.CreateEntityWithUUID(Crate + 1, "Lid"), crate);
			scene.CreateEntityWithUUID(wall, "Wall");
			m_Project.WriteFile(path, SceneSerializer::SerializeScene(scene).dump());
		}

		static std::function<void(Scene&)> Start(const char* path)
		{
			return [path](Scene& scene) {
				std::string error;
				const auto text = FileSystem::ReadTextFile(Project::ResolvePath(std::string_view(path)));
				REQUIRE(text);
				REQUIRE_MESSAGE(SceneSerializer::DeserializeScene(scene, nlohmann::json::parse(*text), error), error);
				scene.SetPath(path);
			};
		}

		SueviteTest::TempProject& Project() { return m_Project; }

	private:
		SueviteTest::TempProject m_Project;
	};

	void Load(Scene& scene, const char* path)
	{
		std::string error;
		REQUIRE_MESSAGE(scene.RequestLoad(path, error), error);
	}

	float CrateX(Scene& scene)
	{
		Entity crate = scene.GetEntityByUUID(Levels::Crate);
		return crate ? crate.GetComponent<TransformComponent>().Translation.x : -1.0f;
	}

	// Whether a client shows the host's crate there (its own authored copy may already be at that place).
	bool Shows(Scene& client, float x)
	{
		return client.GetNetworkSystem()->GetRemoteEntityCount() > 0 && CrateX(client) == x;
	}

}

TEST_SUITE("Network scenes")
{
	TEST_CASE("The host's scene load takes every client along, over a link that loses and reorders")
	{
		Levels levels("NetworkSceneSwitch");
		Session session({ .Latency = 0.05f, .Jitter = 0.05f, .Loss = 0.2f });
		Scene& host = session.StartHost(Levels::Start(Levels::A));
		Scene& client = session.AddClient(Levels::Start(Levels::A));
		Scene& other = session.AddClient(Levels::Start(Levels::A));
		REQUIRE(session.RunUntil([&] { return Shows(client, 1.0f) && Shows(other, 1.0f); }, 600));

		for (const char* path : { Levels::B, Levels::B, Levels::A })
		{
			INFO(path);
			const float x = path == Levels::B ? 2.0f : 1.0f;
			// Moved, so that a snapshot of the scene before would show.
			host.GetEntityByUUID(Levels::Crate).GetComponent<TransformComponent>().Translation.x = 50.0f;
			REQUIRE(session.RunUntil([&] { return Shows(client, 50.0f) && Shows(other, 50.0f); }, 600));
			Load(host, path);
			session.Run(1);
			CHECK(CrateX(host) == x);
			REQUIRE(session.RunUntil([&] { return Shows(client, x) && Shows(other, x); }, 600));
			for (int i = 0; i < 120; i++)
			{
				session.Run(1);
				// Nothing late of the scene before comes through.
				REQUIRE(CrateX(client) == x);
			}
			for (Scene* scene : { &client, &other })
			{
				CHECK(scene->GetPath() == path);
				CHECK(static_cast<bool>(scene->GetEntityByUUID(path == Levels::B ? Levels::WallB : Levels::WallA)));
				CHECK_FALSE(scene->GetEntityByUUID(path == Levels::B ? Levels::WallA : Levels::WallB));
				CHECK(static_cast<bool>(scene->GetEntityByUUID(Levels::Crate + 1)));
				CHECK(scene->GetNetworkSystem()->GetState() == NetConnectionState::Connected);
				CHECK(scene->GetNetworkSystem()->GetRemoteEntityCount() == 1);
			}
			// And the crate still replicates.
			host.GetEntityByUUID(Levels::Crate).GetComponent<TransformComponent>().Translation.x = 7.0f;
			REQUIRE(session.RunUntil([&] { return Shows(client, 7.0f) && Shows(other, 7.0f); }, 600));
		}
		CHECK(session.HostNetwork().GetPeers().size() == 2);
	}

	TEST_CASE("Two scene loads in a row, faster than the clients hear of them, end in the last scene")
	{
		Levels levels("NetworkSceneTwice");
		Session session({ .Latency = 0.2f });
		Scene& host = session.StartHost(Levels::Start(Levels::A));
		Scene& client = session.AddClient(Levels::Start(Levels::A));
		REQUIRE(session.RunUntil([&] { return Shows(client, 1.0f); }, 300));
		Load(host, Levels::B);
		session.Run(1);
		Load(host, Levels::A);
		session.Run(1);
		int ready = 0;
		for (int i = 0; i < 120; i++)
		{
			session.Run(1);
			ready += static_cast<int>(session.HostNetwork().GetConnections().at(0).Ready);
		}
		CHECK(ready > 0);
		CHECK(client.GetPath() == Levels::A);
		CHECK(CrateX(client) == 1.0f);
		CHECK_FALSE(client.GetEntityByUUID(Levels::WallB));
	}

	TEST_CASE("A client joins into the host's scene from another one; one that cannot load it leaves")
	{
		Levels levels("NetworkSceneJoin");
		Session session;
		session.StartHost(Levels::Start(Levels::B));
		Scene& client = session.AddClient(Levels::Start(Levels::A));
		REQUIRE(session.RunUntil([&] { return Shows(client, 2.0f); }, 120));
		CHECK(client.GetPath() == Levels::B);
		CHECK_FALSE(client.GetEntityByUUID(Levels::WallA));

		// The file is gone from this machine (both peers share the project here, so it goes after the host read it).
		REQUIRE(std::filesystem::remove(Project::ResolvePath(std::string_view(Levels::B))));
		Scene& lost = session.AddClient(Levels::Start(Levels::A));
		REQUIRE(session.RunUntil([&] { return lost.GetNetworkSystem()->GetState() == NetConnectionState::Disconnected; }, 120));
		CHECK(lost.GetNetworkSystem()->GetDisconnectReason() == NetDisconnectReason::SceneUnavailable);
		CHECK(lost.GetNetworkSystem()->GetLocalPeerId() == 0);
		CHECK(lost.GetPath() == Levels::A);
		session.Run(5);
		CHECK(session.HostNetwork().GetPeers() == std::vector<uint32_t>{ 1 });
	}

	TEST_CASE("Following the host keeps persistent entities that are not networked, and respawns those that are")
	{
		Levels levels("NetworkScenePersistent");
		Session session;
		const auto build = [](Scene& scene) {
			Levels::Start(Levels::A)(scene);
			scene.CreateEntityWithUUID(300, "Music");
			CreateNetworked(scene, "Manager", 301, { 5.0f, 0.0f, 0.0f });
			CreateNetworked(scene, "Clingy", 302);
		};
		Scene& host = session.StartHost(build);
		Scene& client = session.AddClient(build);
		REQUIRE(session.RunUntil([&] { return client.GetEntityByUUID(301) && client.GetEntityByUUID(302) && Shows(client, 1.0f); }, 120));
		for (Scene* scene : { &host, &client })
			for (uint64_t id : { 300, 301 })
				scene->SetPersistent(scene->GetEntityByUUID(id));
		// Persistent here only: the host's went with its scene, and so does this one.
		client.SetPersistent(client.GetEntityByUUID(302));
		client.GetEntityByUUID(300).GetComponent<TransformComponent>().Translation.x = 3.0f;
		Load(host, Levels::B);
		REQUIRE(session.RunUntil([&] { return Shows(client, 2.0f) && client.GetEntityByUUID(301); }, 120));
		CHECK(client.GetEntityByUUID(300).GetComponent<TransformComponent>().Translation.x == 3.0f);
		CHECK_FALSE(client.GetEntityByUUID(302));
		// The host's, which it still updates.
		host.GetEntityByUUID(301).GetComponent<TransformComponent>().Translation.x = 9.0f;
		CHECK(session.RunUntil([&] { return client.GetEntityByUUID(301).GetComponent<TransformComponent>().Translation.x == 9.0f; }, 120));
	}

	TEST_CASE("A host drops what a client sends about another scene, and ends one that names a scene it never loaded")
	{
		Levels levels("NetworkSceneStale");
		Session session;
		Scene& host = session.StartHost([](Scene& scene) {
			Levels::Start(Levels::A)(scene);
			auto& networked = scene.GetEntityByUUID(Levels::Crate).GetComponent<NetworkedComponent>();
			networked.Owner = 1;
			networked.Authority = NetworkAuthority::Owner;
		});
		RawPeer peer(session, session.Link().Connect(session.GetPort()));
		// It says it is in no scene, so the Welcome names the host's, and it gets no snapshot before it is there.
		REQUIRE(peer.Join() == 1);
		CHECK_FALSE(peer.WaitFor(NetTransportEvent::Kind::Received, 30));
		CHECK_FALSE(session.HostNetwork().GetConnections().at(0).Ready);
		uint32_t sequence = 0;
		const auto move = [&](uint32_t epoch, float x) {
			NetState state;
			state.Sequence = ++sequence;
			state.SceneEpoch = epoch;
			state.Updates.push_back({ Levels::Crate, std::nullopt, { { ComponentIndex("Transform"), NetComponentChange::Changed, { { 0, { x, 0.0, 0.0 } } } } } });
			peer.Send(NetProtocol::EncodeState(NetMessageType::ClientUpdate, state));
			session.Run(3);
		};
		// Before it said that it is in the scene, and from another one: dropped.
		move(1, 11.0f);
		CHECK(CrateX(host) == 1.0f);
		peer.Send(NetProtocol::EncodeSceneLoaded({ 1 }));
		REQUIRE(peer.WaitFor(NetTransportEvent::Kind::Received));
		CHECK(session.HostNetwork().GetConnections().at(0).Ready);
		move(1, 12.0f);
		CHECK(CrateX(host) == 12.0f);
		Load(host, Levels::B);
		session.Run(3);
		auto& networked = host.GetEntityByUUID(Levels::Crate).GetComponent<NetworkedComponent>();
		networked.Owner = 1;
		networked.Authority = NetworkAuthority::Owner;
		const uint64_t stale = session.HostNetwork().GetStatistics().StaleMessages;
		move(1, 13.0f);
		move(2, 14.0f);
		CHECK(CrateX(host) == 2.0f);
		CHECK(session.HostNetwork().GetStatistics().StaleMessages == stale + 2);
		peer.Send(NetProtocol::EncodeSceneLoaded({ 2 }));
		session.Run(3);
		CHECK(session.HostNetwork().GetConnections().at(0).Ready);
		// Late, from before it changed: the crate there had the same ID.
		move(1, 15.0f);
		CHECK(CrateX(host) == 2.0f);
		move(2, 16.0f);
		CHECK(CrateX(host) == 16.0f);
		// RPCs, too: the unreliable channel may bring one after the SceneLoaded that was sent behind it. 0: it was in none.
		const auto call = [&](uint32_t epoch) {
			const NetworkStatistics before = session.HostNetwork().GetStatistics();
			peer.Send(NetProtocol::EncodeScript({ .Kind = NetScriptKind::Rpc, .Entity = Levels::Crate, .Name = "Open", .SceneEpoch = epoch }), NetChannel::Unreliable);
			session.Run(3);
			const NetworkStatistics& after = session.HostNetwork().GetStatistics();
			CHECK(after.ScriptMessagesReceived + after.ScriptMessagesDropped == before.ScriptMessagesReceived + before.ScriptMessagesDropped + 1);
			return after.ScriptMessagesReceived > before.ScriptMessagesReceived;
		};
		CHECK_FALSE(call(1));
		CHECK_FALSE(call(0));
		CHECK(call(2));
		CHECK(session.HostNetwork().GetPeers() == std::vector<uint32_t>{ 1 });
		Load(host, Levels::A);
		session.Run(3);
		// An old answer is no answer; one about the future breaks the protocol.
		peer.Send(NetProtocol::EncodeSceneLoaded({ 2 }));
		session.Run(3);
		CHECK_FALSE(session.HostNetwork().GetConnections().at(0).Ready);
		peer.Send(NetProtocol::EncodeSceneLoaded({ 4 }));
		const auto end = peer.WaitFor(NetTransportEvent::Kind::Disconnected);
		REQUIRE(end);
		CHECK(static_cast<NetDisconnectReason>(end->DisconnectCode) == NetDisconnectReason::InvalidPacket);
	}

	TEST_CASE("What arrives behind a scene change waits for the scene, and what is late from the one before is dropped")
	{
		Levels levels("NetworkSceneOrder");
		FakeHost host(Levels::Start(Levels::A));
		host.Welcome();
		const auto snapshot = [](uint32_t sequence, uint32_t epoch, float x) {
			NetState state;
			state.Sequence = sequence;
			state.SceneEpoch = epoch;
			state.Spawns.push_back(Spawn(Levels::Crate, { { "Transform", { { "Translation", { x, 0.0, 0.0 } } } }, { "Networked", nlohmann::json::object() } }));
			return NetProtocol::EncodeState(NetMessageType::Snapshot, state);
		};
		host.Send(snapshot(1, 1, 5.0f), NetChannel::Unreliable);
		REQUIRE(Shows(host.Client(), 5.0f));
		// All in one frame: the first snapshot of the new scene is not lost, nor applied to the old one.
		host.Queue(NetProtocol::EncodeLoadScene({ 2, Levels::B }));
		host.Queue(snapshot(4, 2, 6.0f));
		host.Advance(1);
		CHECK(host.Client().GetPath() == Levels::B);
		CHECK_FALSE(host.Client().GetEntityByUUID(Levels::Crate));
		host.Advance(1);
		CHECK(Shows(host.Client(), 6.0f));
		CHECK(host.Network().GetStatistics().StaleMessages == 0);
		// A newer one than any applied, but about the old scene.
		host.Send(snapshot(5, 1, 7.0f), NetChannel::Unreliable);
		CHECK(Shows(host.Client(), 6.0f));
		CHECK(host.Network().GetStatistics().StaleMessages == 1);
		// The host's RPCs alike, and one that overtook the change to the next scene.
		const auto call = [&](NetScriptKind kind, uint32_t epoch) {
			const uint64_t received = host.Network().GetStatistics().ScriptMessagesReceived;
			host.Send(NetProtocol::EncodeScript({ .Kind = kind, .Entity = kind == NetScriptKind::Rpc ? Levels::Crate : 0, .Name = "Open", .SceneEpoch = epoch }), NetChannel::Unreliable);
			return host.Network().GetStatistics().ScriptMessagesReceived > received;
		};
		CHECK_FALSE(call(NetScriptKind::Rpc, 1));
		CHECK_FALSE(call(NetScriptKind::Rpc, 3));
		CHECK(host.Network().GetStatistics().ScriptMessagesDropped == 2);
		CHECK(call(NetScriptKind::Rpc, 2));
		// Messages name no entity.
		CHECK(call(NetScriptKind::Message, 1));
	}

	TEST_CASE("A client refuses scenes outside the project and scene epochs that run back")
	{
		Levels levels("NetworkSceneHostile");
		const auto ends = [](const NetLoadScene& load) {
			FakeHost host(Levels::Start(Levels::A));
			host.Welcome();
			host.Send(NetProtocol::EncodeLoadScene(load));
			CHECK(host.Client().GetPath() == Levels::A);
			REQUIRE(host.Network().GetState() == NetConnectionState::Disconnected);
			return host.Network().GetDisconnectReason();
		};
		CHECK(ends({ 2, "../Outside.bscene" }) == NetDisconnectReason::SceneUnavailable);
		CHECK(ends({ 2, "/etc/passwd" }) == NetDisconnectReason::SceneUnavailable);
		CHECK(ends({ 2, "Assets/Scenes/Missing.bscene" }) == NetDisconnectReason::SceneUnavailable);
		CHECK(ends({ 1, Levels::B }) == NetDisconnectReason::InvalidPacket);
	}

	TEST_CASE("A connection that ends in the frame its client was told to load a scene leaves the client where it is")
	{
		Levels levels("NetworkSceneCancelled");
		FakeHost host(Levels::Start(Levels::A));
		host.Welcome();
		NetState state;
		state.SceneEpoch = 1;
		host.Snapshot(state);
		// A script leaves in the same frame.
		Scene& client = host.Client();
		std::string error;
		REQUIRE(client.RequestHostScene(Levels::B, error));
		client.RequestNetworkStop();
		host.Advance(1);
		CHECK_FALSE(client.GetNetworkSystem());
		CHECK_FALSE(client.HasPendingLoad());
		CHECK(client.GetPath() == Levels::A);
		// Alone again, it loads what it likes.
		Load(client, Levels::B);
		host.Advance(1);
		CHECK(client.GetPath() == Levels::B);
		CHECK(CrateX(client) == 2.0f);
	}

	TEST_CASE("A client that comes back with its token is the same peer: it owns and predicts what it did")
	{
		Session session;
		Scene& host = session.StartHost([](Scene& scene) {
			AddGround(scene);
			Entity player = CreateNetworked(scene, "Player", 100, { 0.0f, 1.0f, 0.0f });
			player.AddComponent<CapsuleColliderComponent>();
			player.AddComponent<CharacterControllerComponent>();
			auto& networked = player.GetComponent<NetworkedComponent>();
			networked.Owner = 1;
			networked.Authority = NetworkAuthority::Predicted;
		});
		session.AddClient(AddGround);
		REQUIRE(session.RunUntil([&] { return session.Client(0).GetEntityByUUID(100) && session.ClientNetwork(0).IsPredicted(session.Client(0).GetEntityByUUID(100)); }, 120));
		session.Run(60);
		const NetToken token = session.ClientNetwork(0).GetReconnectToken();
		REQUIRE(token.IsValid());
		const auto rejoin = [&](const NetToken& with) -> Scene& {
			Scene& scene = session.AddClient(AddGround);
			scene.GetNetworkSystem()->SetReconnectToken(with);
			REQUIRE(session.RunUntil([&] { return scene.GetNetworkSystem()->GetState() == NetConnectionState::Connected; }, 120));
			return scene;
		};
		// While its old connection still stands: the new one takes its place at once.
		Scene& back = rejoin(token);
		CHECK(back.GetNetworkSystem()->GetLocalPeerId() == 1);
		CHECK(back.GetNetworkSystem()->GetReconnectToken() == token);
		session.Run(3);
		CHECK(session.ClientNetwork(0).GetDisconnectReason() == NetDisconnectReason::Replaced);
		CHECK(session.HostNetwork().GetPeers() == std::vector<uint32_t>{ 1 });
		REQUIRE(session.RunUntil([&] { return back.GetEntityByUUID(100) && back.GetNetworkSystem()->IsPredicted(back.GetEntityByUUID(100)); }, 120));
		// Its inputs count from the start again, and move the host's character.
		session.Run(10);
		const uint64_t applied = session.HostNetwork().GetStatistics().InputsApplied;
		for (int i = 0; i < 30; i++)
		{
			back.GetPhysicsWorld()->MoveCharacter(back.GetEntityByUUID(100), { 2.0f, 0.0f, 0.0f });
			session.Run(1);
		}
		session.Run(10);
		CHECK(session.HostNetwork().GetStatistics().InputsApplied >= applied + 30);
		CHECK(host.GetEntityByUUID(100).GetComponent<TransformComponent>().Translation.x > 0.7f);

		// A token nobody was given is a new client's.
		Scene& stranger = rejoin({ token.High ^ 1, token.Low });
		CHECK(stranger.GetNetworkSystem()->GetLocalPeerId() == 2);
		CHECK_FALSE(stranger.GetNetworkSystem()->GetReconnectToken() == token);
	}

	TEST_CASE("A full host takes back a client whose connection it still holds; one that broke the protocol is a stranger")
	{
		Session session({}, { .MaxClients = 1 });
		session.StartHost();
		Scene& client = session.AddClient();
		REQUIRE(session.RunUntil([&] { return client.GetNetworkSystem()->GetState() == NetConnectionState::Connected; }, 60));
		const NetToken token = client.GetNetworkSystem()->GetReconnectToken();
		Scene& refused = session.AddClient();
		REQUIRE(session.RunUntil([&] { return refused.GetNetworkSystem()->GetState() == NetConnectionState::Disconnected; }, 60));
		CHECK(refused.GetNetworkSystem()->GetDisconnectReason() == NetDisconnectReason::ServerFull);
		RawPeer peer(session, session.Link().Connect(session.GetPort()));
		const auto join = [&](RawPeer& raw) {
			REQUIRE(raw.WaitFor(NetTransportEvent::Kind::Connected));
			raw.Send(NetProtocol::EncodeHello({ .ProtocolVersion = NetProtocol::Version, .SchemaHash = ReplicationSchema::Get().GetHash(), .Game = TestIdentity().Game, .GameVersion = TestIdentity().GameVersion, .Token = token }));
			const auto welcome = raw.WaitFor(NetTransportEvent::Kind::Received);
			REQUIRE(welcome);
			const auto message = DecodeMessage(welcome->Data);
			REQUIRE(message);
			REQUIRE(message->Type == NetMessageType::Welcome);
			return std::get<NetWelcome>(message->Body);
		};
		const NetWelcome welcome = join(peer);
		CHECK(welcome.PeerId == 1);
		CHECK(welcome.Returning);
		peer.Send(Bytes({ 99 }));
		REQUIRE(peer.WaitFor(NetTransportEvent::Kind::Disconnected));
		RawPeer again(session, session.Link().Connect(session.GetPort()));
		const NetWelcome fresh = join(again);
		CHECK(fresh.PeerId == 2);
		CHECK_FALSE(fresh.Returning);
		CHECK_FALSE(fresh.Token == token);
	}

	TEST_CASE("Network.ReconnectSeconds bounds how long a host waits for a client; 0 gives no tokens")
	{
		const auto comeBackAfter = [](float reconnectSeconds, float away) {
			Session session({}, { .ReconnectSeconds = reconnectSeconds });
			session.StartHost();
			Scene& client = session.AddClient();
			REQUIRE(session.RunUntil([&] { return client.GetNetworkSystem()->GetState() == NetConnectionState::Connected; }, 60));
			const NetToken token = client.GetNetworkSystem()->GetReconnectToken();
			CHECK(token.IsValid() == (reconnectSeconds > 0.0f));
			client.StopNetwork();
			session.Run(3 + static_cast<int>(away / Step));
			Scene& back = session.AddClient();
			back.GetNetworkSystem()->SetReconnectToken(token);
			REQUIRE(session.RunUntil([&] { return back.GetNetworkSystem()->GetState() == NetConnectionState::Connected; }, 60));
			return back.GetNetworkSystem()->GetLocalPeerId();
		};
		CHECK(comeBackAfter(2.0f, 1.5f) == 1);
		CHECK(comeBackAfter(2.0f, 2.5f) == 2);
		CHECK(comeBackAfter(0.0f, 0.0f) == 2);
	}

	TEST_CASE("A client that missed a restart of its scene loads it again when it comes back")
	{
		Levels levels("NetworkSceneMissed");
		Session session;
		Scene& host = session.StartHost(Levels::Start(Levels::A));
		Scene& client = session.AddClient(Levels::Start(Levels::A));
		REQUIRE(session.RunUntil([&] { return Shows(client, 1.0f); }, 60));
		const auto reconnect = [&] {
			client.StartNetwork(CreateScope<NetworkSystem>(client, NetworkRole::Client, session.Link().Connect(session.GetPort()), NetworkSettings{}, TestIdentity()));
			REQUIRE(session.RunUntil([&] { return client.GetNetworkSystem()->GetState() == NetConnectionState::Connected && Shows(client, 1.0f); }, 120));
			session.Run(5);
			CHECK(client.GetNetworkSystem()->GetLocalPeerId() == 1);
		};
		client.CreateEntityWithUUID(400, "Rubble");
		client.StopNetwork();
		session.Run(5);
		reconnect();
		CHECK(static_cast<bool>(client.GetEntityByUUID(400)));
		client.StopNetwork();
		Load(host, Levels::A);
		session.Run(5);
		reconnect();
		CHECK_FALSE(client.GetEntityByUUID(400));
		CHECK(static_cast<bool>(client.GetEntityByUUID(Levels::WallA)));
	}

	TEST_CASE("Lua: scripts of the new scene hear their host, RPCs of the old scene are dropped and messages are not")
	{
		SueviteTest::TempProject project("NetworkSceneLua");
		const std::string script = project.WriteFile("Assets/Scripts/Level.lua", R"(
			local Level = {}
			Level.Rpcs = { Poke = "Any" }
			function Level:OnCreate()
				Trace = Trace or ""
				Trace = Trace .. "+"
				Network.On("PeerReady", function(peer) Trace = Trace .. "S" .. peer; Network.Send(peer, "Hi") end)
				Network.On("Hi", function() Trace = Trace .. "H" end)
				Network.On("Late", function() Trace = Trace .. "L" end)
			end
			function Level:Poke() Trace = Trace .. "P" end
			return Level
		)");
		const char* path = "Assets/Scenes/Level.bscene";
		const auto build = [&](Scene& scene) {
			scene.CreateEntityWithUUID(500, "Level").AddComponent<ScriptComponent>().Script = script;
			CreateNetworked(scene, "Target", 501).AddComponent<ScriptComponent>().Script = script;
			scene.SetPath(path);
		};
		{
			Scene file;
			build(file);
			project.WriteFile(path, SceneSerializer::SerializeScene(file).dump());
		}
		Session session({ .Latency = 0.1f });
		Scene& host = session.StartHost(build);
		Scene& client = session.AddClient(build);
		REQUIRE(session.RunUntil([&] { return static_cast<bool>(client.GetEntityByUUID(501)) && session.ClientNetwork(0).GetRemoteEntityCount() == 1; }, 120));
		session.Run(30);
		SueviteTest::Eval(host, "Trace = ''");
		SueviteTest::Eval(client, "Trace = ''");
		// On their way while the host restarts the level, whose Target has the same ID.
		CHECK(SueviteTest::Eval(client, "return tostring(Network.Rpc(Scene.GetEntityByID(501), 'Poke', 'Server')) .. tostring(Network.Send('Server', 'Late'))") == "truetrue");
		CHECK(SueviteTest::Eval(host, "Scene.Load('" + std::string(path) + "') return true") == "true");
		session.Run(60);
		const std::string hostLog = SueviteTest::Eval(host, "return Trace");
		CHECK(hostLog.find('P') == std::string::npos);
		CHECK(hostLog.find('L') != std::string::npos);
		CHECK(hostLog.find("S1") != std::string::npos);
		CHECK(SueviteTest::Eval(client, "return Trace").find('H') != std::string::npos);
		CHECK(session.HostNetwork().GetStatistics().ScriptMessagesDropped == 1);
		CHECK(SueviteTest::Eval(client, "return Network.Rpc(Scene.GetEntityByID(501), 'Poke', 'Server')") == "true");
		session.Run(30);
		CHECK(SueviteTest::Eval(host, "return Trace").find('P') != std::string::npos);
		CHECK(host.GetScriptEngine()->GetErrors().empty());
		CHECK(client.GetScriptEngine()->GetErrors().empty());
	}

	TEST_CASE("NetToken: text form")
	{
		const NetToken token = NetToken::Create();
		CHECK(token.IsValid());
		CHECK_FALSE(NetToken::Create() == token);
		CHECK(token.ToText().size() == 32);
		CHECK(NetToken::FromText(token.ToText()) == token);
		CHECK(NetToken{ 1, 2 }.ToText() == "00000000000000010000000000000002");
		for (const char* bad : { "", "1", "00000000000000000000000000000000", "0000000000000001000000000000000g", "-000000000000001000000000000002a", "000000000000000100000000000000021" })
		{
			INFO(bad);
			CHECK_FALSE(NetToken::FromText(bad));
		}
	}
}
