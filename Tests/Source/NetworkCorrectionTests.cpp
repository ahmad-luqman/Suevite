// What a client shows and asks for when it and its host disagree: corrected characters, their speed limit and scale, and
// entities a client's scripts destroyed.

#include "NetworkTestUtils.h"

using namespace Suevite;
using namespace NetworkTestUtils;

namespace {

	constexpr uint64_t Player = 700;

	// A host and one client that predicts a character on a plane without friction or steps to disagree about.
	struct Walk
	{
		Session Peers;
		Entity HostPlayer;
		Entity ClientPlayer;

		explicit Walk(NetworkSettings settings = {}, SimulatedLinkSettings link = {}, float maxSpeed = NetworkedComponent::MaxInputSpeedLimit)
			: Peers(link, settings)
		{
			Scene& host = Peers.StartHost([maxSpeed](Scene& scene) {
				AddGround(scene);
				Entity player = CreateNetworked(scene, "Player", Player, { 0.0f, 1.0f, 0.0f });
				auto& networked = player.GetComponent<NetworkedComponent>();
				networked.Owner = 1;
				networked.Authority = NetworkAuthority::Predicted;
				networked.MaxInputSpeed = maxSpeed;
				player.AddComponent<CapsuleColliderComponent>();
				player.AddComponent<CharacterControllerComponent>();
			});
			Scene& client = Peers.AddClient(AddGround);
			REQUIRE(Peers.RunUntil([&] { return client.GetEntityByUUID(Player) && Peers.ClientNetwork(0).IsPredicted(client.GetEntityByUUID(Player)); }, 200));
			Peers.Run(60);
			HostPlayer = host.GetEntityByUUID(Player);
			ClientPlayer = client.GetEntityByUUID(Player);
			REQUIRE(glm::length(Simulated() - HostPlayer.GetTransform().Translation) < 1e-3f);
		}

		glm::vec3 Simulated() { return ClientPlayer.GetTransform().Translation; }
		glm::vec3 Shown()
		{
			const Scene::ShownPoses shown(Peers.Client(0));
			return Simulated();
		}
		uint64_t Corrections() { return Peers.ClientNetwork(0).GetStatistics().Corrections; }
		void MoveOnHost(const glm::vec3& by) { HostPlayer.GetTransform().Translation += by; }
	};

	bool Has(Scene& scene, uint64_t id)
	{
		return static_cast<bool>(scene.GetEntityByUUID(id));
	}

}

TEST_SUITE("Network corrections")
{
	TEST_CASE("A corrected character is simulated in the right place at once and shown on its way there")
	{
		Walk walk({ .CorrectionSmoothing = 0.2f });
		const float before = walk.Shown().x;
		walk.MoveOnHost({ 1.0f, 0.0f, 0.0f });
		REQUIRE(walk.Peers.RunUntil([&] { return walk.Simulated().x > before + 0.9f; }, 60));
		// The frame that corrected it shows it where it was.
		CHECK(walk.Shown().x == doctest::Approx(before).epsilon(0.001));
		CHECK(walk.Corrections() == 1);
		float last = walk.Shown().x;
		for (int i = 0; i < 12; i++)
		{
			walk.Peers.Run(1);
			const float shown = walk.Shown().x;
			CHECK(shown > last);
			CHECK(shown - last < 0.3f);
			CHECK(walk.Simulated().x == doctest::Approx(before + 1.0f).epsilon(0.001));
			last = shown;
		}
		// CorrectionSmoothing later, a twentieth is left; soon nothing at all.
		CHECK(last == doctest::Approx(before + 0.95f).epsilon(0.01));
		walk.Peers.Run(60);
		CHECK(walk.Shown() == walk.Simulated());
		CHECK(walk.Corrections() == 1);
	}

	TEST_CASE("Corrections in a row are shown as one motion, while the character walks")
	{
		Walk walk({ .CorrectionSmoothing = 0.2f }, { .Latency = 0.05f });
		walk.Peers.Client(0).GetPhysicsWorld()->MoveCharacter(walk.ClientPlayer, { 0.0f, 0.0f, 3.0f });
		walk.Peers.Run(20);
		glm::vec3 last = walk.Shown();
		float farthest = 0.0f;
		for (int i = 0; i < 60; i++)
		{
			if (i == 5 || i == 10 || i == 15)
				walk.MoveOnHost({ 0.5f, 0.0f, 0.0f });
			walk.Peers.Run(1);
			const glm::vec3 shown = walk.Shown();
			farthest = std::max(farthest, shown.x - last.x);
			// It keeps walking at its speed meanwhile.
			CHECK(shown.z - last.z == doctest::Approx(3.0f * Step).epsilon(0.05));
			last = shown;
		}
		CHECK(walk.Corrections() == 3);
		CHECK(farthest < 0.3f);
		CHECK(last.x == doctest::Approx(1.5f).epsilon(0.02));
	}

	TEST_CASE("Respawns and a CorrectionSmoothing of 0 are shown at once")
	{
		{
			Walk walk;
			walk.MoveOnHost({ NetworkSystem::CorrectionSnapDistance + 1.0f, 0.0f, 0.0f });
			REQUIRE(walk.Peers.RunUntil([&] { return walk.Simulated().x > 3.5f; }, 60));
			CHECK(walk.Shown() == walk.Simulated());
		}
		{
			Walk walk({ .CorrectionSmoothing = 0.0f });
			walk.MoveOnHost({ 1.0f, 0.0f, 0.0f });
			REQUIRE(walk.Peers.RunUntil([&] { return walk.Simulated().x > 0.9f; }, 60));
			CHECK(walk.Shown() == walk.Simulated());
		}
	}

	TEST_CASE("Shown corrections nest, are put back bit for bit, and keep what is written meanwhile")
	{
		Walk walk({ .CorrectionSmoothing = 1.0f });
		Scene& client = walk.Peers.Client(0);
		walk.MoveOnHost({ 1.0f, 0.0f, 0.3f });
		REQUIRE(walk.Peers.RunUntil([&] { return walk.Simulated().x > 0.9f; }, 60));
		const glm::vec3 simulated = walk.Simulated();
		{
			const Scene::ShownPoses outer(client);
			const glm::vec3 shown = walk.Simulated();
			CHECK(shown.x < 0.5f);
			{
				const Scene::ShownPoses inner(client);
				CHECK(walk.Simulated() == shown);
			}
			CHECK(walk.Simulated() == shown);
		}
		CHECK(walk.Simulated() == simulated);
		// A script that places the character itself: there it is, and there it is shown.
		{
			const Scene::ShownPoses shown(client);
			walk.ClientPlayer.GetTransform().Translation.x = 0.7f;
		}
		CHECK(walk.Simulated().x == 0.7f);
		CHECK(walk.Shown().x == 0.7f);
		// One destroyed meanwhile is no trouble.
		walk.Peers.Run(5);
		walk.MoveOnHost({ 1.0f, 0.0f, 0.0f });
		walk.Peers.Run(5);
		{
			const Scene::ShownPoses shown(client);
			client.DestroyEntity(walk.ClientPlayer);
		}
		walk.Peers.Run(5);
		CHECK_FALSE(Has(client, Player));
	}

	TEST_CASE("Corrections are smooth between fixed steps, too")
	{
		SueviteTest::TempProject project("NetworkCorrectionInterpolated");
		Project::GetActive()->GetConfig().InterpolatePhysics = true;
		Walk walk({ .CorrectionSmoothing = 0.2f });
		REQUIRE(walk.Peers.Client(0).InterpolatesPhysics());
		walk.Peers.Client(0).GetPhysicsWorld()->MoveCharacter(walk.ClientPlayer, { 2.0f, 0.0f, 0.0f });
		walk.Peers.Run(10);
		float last = walk.Shown().x;
		walk.MoveOnHost({ 1.0f, 0.0f, 0.0f });
		for (int i = 0; i < 90; i++)
		{
			walk.Peers.Run(1);
			const float shown = walk.Shown().x;
			CHECK(shown >= last);
			CHECK(shown - last < 0.3f);
			last = shown;
		}
		CHECK(walk.Corrections() == 1);
		// At most a step behind the simulation once the correction is through.
		CHECK(walk.Simulated().x - last == doctest::Approx(0.0f).epsilon(2.0f * Step + 1e-3f));
	}

	TEST_CASE("The owner's own steps keep to Networked.MaxInputSpeed, so there is nothing to correct")
	{
		Walk walk({}, { .Latency = 0.05f }, 4.0f);
		const uint64_t corrections = walk.Corrections();
		const uint64_t since = Log::GetHistory().GetTotalCount();
		walk.Peers.Client(0).GetPhysicsWorld()->MoveCharacter(walk.ClientPlayer, { 40.0f, 0.0f, 0.0f });
		float last = walk.Simulated().x;
		for (int i = 0; i < 60; i++)
		{
			walk.Peers.Run(1);
			CHECK(walk.Simulated().x - last <= 4.0f * Step + 1e-4f);
			last = walk.Simulated().x;
		}
		CHECK(last == doctest::Approx(4.0f).epsilon(0.03));
		CHECK(walk.Corrections() == corrections);
		CHECK(SueviteTest::CountLogMessages(since, "asked to walk at 40 m/s, faster than its Networked.MaxInputSpeed (4 m/s)") == 1);
	}

	TEST_CASE("A predicted character's scale follows the host's changes, and keeps its owner's own until then")
	{
		Walk walk;
		walk.HostPlayer.GetTransform().Scale = glm::vec3(2.0f);
		REQUIRE(walk.Peers.RunUntil([&] { return walk.ClientPlayer.GetTransform().Scale == glm::vec3(2.0f); }, 30));
		// The character has the size, too: both stand on the ground, and walk to the same place.
		walk.Peers.Client(0).GetPhysicsWorld()->MoveCharacter(walk.ClientPlayer, { 1.0f, 0.0f, 0.0f });
		walk.Peers.Run(60);
		walk.Peers.Client(0).GetPhysicsWorld()->MoveCharacter(walk.ClientPlayer, glm::vec3(0.0f));
		walk.Peers.Run(60);
		CHECK(glm::length(walk.Simulated() - walk.HostPlayer.GetTransform().Translation) < 1e-3f);
		CHECK(walk.Simulated().y > 1.5f);
		// A client that crouches before its host does is not stood up again by every snapshot.
		walk.ClientPlayer.GetTransform().Scale = glm::vec3(1.5f);
		walk.Peers.Run(30);
		CHECK(walk.ClientPlayer.GetTransform().Scale == glm::vec3(1.5f));
		walk.HostPlayer.GetTransform().Scale = glm::vec3(1.0f);
		walk.Peers.Run(30);
		CHECK(walk.ClientPlayer.GetTransform().Scale == glm::vec3(1.0f));
	}

	TEST_CASE("The host sends an entity again that a client's script destroyed, with what is under it")
	{
		for (const float loss : { 0.0f, 0.3f })
		{
			INFO(loss);
			Session session({ .Latency = 0.05f, .Jitter = 0.03f, .Loss = loss });
			Scene& host = session.StartHost([](Scene& scene) {
				Entity crate = CreateNetworked(scene, "Crate", 800, { 1.0f, 0.0f, 0.0f });
				scene.SetParent(scene.CreateEntityWithUUID(801, "Lid"), crate);
				scene.SetParent(CreateNetworked(scene, "Lamp", 802), crate);
				CreateNetworked(scene, "Other", 803);
			});
			Scene& client = session.AddClient();
			Scene& bystander = session.AddClient();
			REQUIRE(session.RunUntil([&] { return Has(client, 800) && Has(client, 802) && Has(bystander, 802); }, 600));
			session.Run(60);
			const uint64_t spawns = session.ClientNetwork(1).GetStatistics().SpawnsApplied;
			client.DestroyEntity(client.GetEntityByUUID(800));
			session.Run(1);
			// Not at once: the host may have destroyed it, too.
			for (int i = 0; i < static_cast<int>(NetworkSystem::MissingEntitySeconds / Step) - 5; i++)
			{
				session.Run(1);
				REQUIRE_FALSE(Has(client, 800));
			}
			// Meanwhile it moves on the host.
			host.GetEntityByUUID(800).GetTransform().Translation.x = 3.0f;
			REQUIRE(session.RunUntil([&] { return Has(client, 800) && Has(client, 802); }, 600));
			CHECK(client.GetEntityByUUID(800).GetTransform().Translation.x == 3.0f);
			CHECK(client.GetEntityByUUID(801).GetParent().GetUUID() == UUID(800));
			CHECK(client.GetEntityByUUID(802).GetParent().GetUUID() == UUID(800));
			host.GetEntityByUUID(800).GetTransform().Translation.x = 4.0f;
			CHECK(session.RunUntil([&] { return client.GetEntityByUUID(800).GetTransform().Translation.x == 4.0f; }, 600));
			session.Run(120);
			CHECK(session.ClientNetwork(0).GetRemoteEntityCount() == 3);
			// Only that client was sent anything.
			CHECK(session.ClientNetwork(1).GetStatistics().SpawnsApplied == spawns);
			CHECK(client.GetEntityByUUID(800).GetTransform().Translation.x == 4.0f);
		}
	}

	TEST_CASE("A pickup that the client takes before its host does stays gone")
	{
		Session session;
		Scene& host = session.StartHost([](Scene& scene) { CreateNetworked(scene, "Coin", 800); });
		Scene& client = session.AddClient();
		REQUIRE(session.RunUntil([&] { return Has(client, 800); }, 60));
		session.Run(10);
		client.DestroyEntity(client.GetEntityByUUID(800));
		session.Run(30);
		host.DestroyEntity(host.GetEntityByUUID(800));
		for (int i = 0; i < 180; i++)
		{
			session.Run(1);
			REQUIRE_FALSE(Has(client, 800));
		}
		// One it owns comes back as well: the host decides what exists.
		Entity mine = CreateNetworked(host, "Mine", 801);
		mine.GetComponent<NetworkedComponent>() = { 1, NetworkAuthority::Owner };
		REQUIRE(session.RunUntil([&] { return Has(client, 801); }, 60));
		session.Run(10);
		client.DestroyEntity(client.GetEntityByUUID(801));
		session.Run(2);
		CHECK_FALSE(Has(client, 801));
		CHECK(session.RunUntil([&] { return Has(client, 801); }, 120));
	}

	TEST_CASE("A client that loses more entities than one message names gets them all back")
	{
		Session session({}, { .MaxBytesPerSecond = 1024 * 1024 });
		constexpr uint64_t Count = NetProtocol::MaxMissingEntities + 50;
		session.StartHost([](Scene& scene) {
			for (uint64_t i = 0; i < Count; i++)
				CreateNetworked(scene, "Coin", 1000 + i);
		});
		Scene& client = session.AddClient();
		REQUIRE(session.RunUntil([&] { return session.ClientNetwork(0).GetRemoteEntityCount() == Count; }, 120));
		session.Run(10);
		for (uint64_t i = 0; i < Count; i++)
			client.DestroyEntity(client.GetEntityByUUID(1000 + i));
		session.Run(5);
		REQUIRE(session.ClientNetwork(0).GetRemoteEntityCount() == 0);
		CHECK(session.RunUntil([&] { return session.ClientNetwork(0).GetRemoteEntityCount() == Count; }, 180));
		CHECK(session.ClientNetwork(0).GetState() == NetConnectionState::Connected);
	}

	TEST_CASE("Lost entities that the host removes, too, do not crowd out one that it still has")
	{
		Session session({}, { .MaxBytesPerSecond = 1024 * 1024 });
		constexpr uint64_t Coins = NetProtocol::MaxMissingEntities;
		// Asked for in the order of IDs: the coins come first.
		constexpr uint64_t Door = 1000 + Coins;
		Scene& host = session.StartHost([](Scene& scene) {
			for (uint64_t i = 0; i < Coins; i++)
				CreateNetworked(scene, "Coin", 1000 + i);
			CreateNetworked(scene, "Door", Door);
		});
		Scene& client = session.AddClient();
		REQUIRE(session.RunUntil([&] { return session.ClientNetwork(0).GetRemoteEntityCount() == Coins + 1; }, 120));
		session.Run(10);
		for (uint64_t i = 0; i < Coins; i++)
			client.DestroyEntity(client.GetEntityByUUID(1000 + i));
		session.Run(5);
		for (uint64_t i = 0; i < Coins; i++)
			host.DestroyEntity(host.GetEntityByUUID(1000 + i));
		session.Run(30);
		client.DestroyEntity(client.GetEntityByUUID(Door));
		session.Run(5);
		REQUIRE_FALSE(Has(client, Door));
		CHECK(session.RunUntil([&] { return Has(client, Door); }, 120));
		CHECK(session.ClientNetwork(0).GetRemoteEntityCount() == 1);
	}

	TEST_CASE("ReplicationSender::Forget spawns a known entity again, whatever is acknowledged later")
	{
		ReplicationSender sender;
		const auto build = [&](float x) { return DecodeState(sender.Build(SpawnWorld({ TransformEntity(100, x) }), 0, 100000)); };
		REQUIRE(build(1).Spawns.size() == 1);
		// Not known yet: the spawn is on its way anyway.
		sender.Forget(100);
		CHECK(build(1).Spawns.size() == 1);
		REQUIRE(sender.Acknowledge(2));
		const NetState update = build(2);
		REQUIRE(update.Updates.size() == 1);
		sender.Forget(100);
		CHECK(sender.GetKnownEntityCount() == 0);
		// The update that was in flight is acknowledged without the entity: that is no spawn.
		REQUIRE(sender.Acknowledge(update.Sequence));
		const NetState again = build(2);
		CHECK(again.Spawns.size() == 1);
		// Asked for once more while that spawn is in flight, then acknowledged.
		sender.Forget(100);
		REQUIRE(sender.Acknowledge(again.Sequence));
		CHECK(sender.GetKnownEntityCount() == 1);
		const NetState quiet = build(2);
		CHECK((quiet.Spawns.empty() && quiet.Updates.empty()));
		CHECK(build(3).Updates.size() == 1);
		// One that is being removed stays so, and one never heard of is nothing.
		CHECK(DecodeState(sender.Build(ReplicationWorld{}, 0, 100000)).Despawns.size() == 1);
		sender.Forget(100);
		sender.Forget(999);
		CHECK(DecodeState(sender.Build(ReplicationWorld{}, 0, 100000)).Despawns.size() == 1);
	}

	TEST_CASE("ReplicationSender::Forget still tells the receiver when the entity goes before it is spawned again")
	{
		ReplicationSender sender;
		const auto build = [&](const ReplicationWorld& world) { return DecodeState(sender.Build(world, 0, 100000)); };
		REQUIRE(build(SpawnWorld({ TransformEntity(100, 1) })).Spawns.size() == 1);
		REQUIRE(sender.Acknowledge(1));
		sender.Forget(100);
		// Until it is acknowledged, as any despawn.
		REQUIRE(build(ReplicationWorld{}).Despawns == std::vector<UUID>{ 100 });
		const NetState again = build(ReplicationWorld{});
		CHECK(again.Despawns == std::vector<UUID>{ 100 });
		REQUIRE(sender.Acknowledge(again.Sequence));
		CHECK(build(ReplicationWorld{}).Despawns.empty());
		// Then a new entity may have the ID.
		CHECK(build(SpawnWorld({ TransformEntity(100, 2) })).Spawns.size() == 1);
	}

	TEST_CASE("Entities that the host removes just as they are asked for do not stay on the client's list")
	{
		Session session({ .Latency = 0.05f }, { .MaxBytesPerSecond = 1024 * 1024 });
		// Enough to fill the list if each round left its share, with one more entity behind them all.
		constexpr uint64_t Rounds = 32;
		constexpr uint64_t Share = NetProtocol::MaxMissingEntities / Rounds;
		constexpr uint64_t Door = 1000 + Rounds * Share;
		Scene& host = session.StartHost([](Scene& scene) {
			for (uint64_t id = 1000; id <= Door; id++)
				CreateNetworked(scene, "Coin", id);
		});
		Scene& client = session.AddClient();
		REQUIRE(session.RunUntil([&] { return session.ClientNetwork(0).GetRemoteEntityCount() == Door - 999; }, 200));
		session.Run(20);
		for (uint64_t id = 1000; id < Door; id++)
			client.DestroyEntity(client.GetEntityByUUID(id));
		// The requests reach the host around here: a share goes in each frame before, while and after they do.
		session.Run(static_cast<int>(NetworkSystem::MissingEntitySeconds / Step) - 8);
		for (uint64_t id = 1000; id < Door; id++)
		{
			host.DestroyEntity(host.GetEntityByUUID(id));
			if ((id - 999) % Share == 0)
				session.Run(1);
		}
		session.Run(60);
		CHECK(session.ClientNetwork(0).GetRemoteEntityCount() == 1);
		client.DestroyEntity(client.GetEntityByUUID(Door));
		session.Run(5);
		REQUIRE_FALSE(Has(client, Door));
		CHECK(session.RunUntil([&] { return Has(client, Door); }, 150));
	}

	TEST_CASE("NetProtocol: missing entities and predicted scales, and their bounds")
	{
		std::string error;
		NetState update;
		update.Sequence = 1;
		update.Extras.Missing = { 5, 6 };
		const auto decoded = DecodeMessage(NetProtocol::EncodeState(NetMessageType::ClientUpdate, update), &error);
		REQUIRE_MESSAGE(decoded, error);
		CHECK(std::get<NetState>(decoded->Body).Extras.Missing == update.Extras.Missing);
		CHECK_FALSE(DecodeMessage([&] { NetState twice = update; twice.Extras.Missing = { 5, 5 }; return NetProtocol::EncodeState(NetMessageType::ClientUpdate, twice); }(), &error));
		CHECK(error == "an entity is missing twice in one message");
		CHECK_FALSE(DecodeMessage([&] { NetState none = update; none.Extras.Missing = { 0 }; return NetProtocol::EncodeState(NetMessageType::ClientUpdate, none); }(), &error));
		NetState many = update;
		many.Extras.Missing.clear();
		for (uint64_t i = 1; i <= NetProtocol::MaxMissingEntities; i++)
			many.Extras.Missing.emplace_back(i);
		CHECK(DecodeMessage(NetProtocol::EncodeState(NetMessageType::ClientUpdate, many)));
		many.Extras.Missing.emplace_back(9999);
		CHECK_FALSE(DecodeMessage(NetProtocol::EncodeState(NetMessageType::ClientUpdate, many), &error));

		NetState snapshot;
		snapshot.Sequence = 1;
		snapshot.Extras.Predictions.push_back({ .Entity = UUID(9), .Scale = { 1.0f, 2.0f, 0.5f } });
		const auto sized = DecodeMessage(NetProtocol::EncodeState(NetMessageType::Snapshot, snapshot), &error);
		REQUIRE_MESSAGE(sized, error);
		CHECK(std::get<NetState>(sized->Body).Extras.Predictions.at(0).Scale == glm::vec3(1.0f, 2.0f, 0.5f));
		for (const float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 1.0e8f })
		{
			snapshot.Extras.Predictions[0].Scale.y = bad;
			CHECK_FALSE(NetProtocol::CheckPrediction(snapshot.Extras.Predictions[0]).empty());
			CHECK_FALSE(DecodeMessage(NetProtocol::EncodeState(NetMessageType::Snapshot, snapshot)));
		}
	}
}
