#pragma once

#include "Suevite/Core/UUID.h"
#include "Suevite/Network/NetBuffer.h"
#include "Suevite/Network/NetToken.h"
#include "Suevite/Physics/CharacterState.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Suevite {

	class ReplicationSchema;

	// Why a connection ended. Sent as the transport's disconnect code, so a peer learns it with the disconnect (unless that
	// datagram is lost: then it times out).
	enum class NetDisconnectReason : uint32_t
	{
		None = 0,
		// The client left (Scene::StopNetwork, or the end of Play).
		ClientQuit,
		// The host stopped its session.
		ServerShutdown,
		// The two peers speak different protocol versions (NetProtocol::Version).
		ProtocolMismatch,
		// They replicate different components or fields (ReplicationSchema::GetHash).
		SchemaMismatch,
		// The client plays another game, or another version of it (the project's Name and Version).
		GameMismatch,
		ServerFull,
		// Nothing arrived from the peer for the session's timeout.
		Timeout,
		// The handshake did not finish within the session's timeout: a client connected but sent no Hello (the host's side),
		// or the host never answered a client's Hello (the client's side).
		HandshakeTimeout,
		// The peer sent something that does not decode, a message it must not send (a client's over 64 KiB among them), or
		// an acknowledgement of a message never sent.
		InvalidPacket,
		// The host could not be reached, or refused the connection at the transport level.
		ConnectionFailed,
		// The client could not load the scene the host plays (missing from its copy of the game, or invalid).
		SceneUnavailable,
		// The same client connected again (its reconnect token), before the host noticed that this connection had ended.
		Replaced,
		// A code this build does not know (a newer peer's); never sent.
		Unknown,
		Count
	};

	// "the client left", "the connection timed out", ...
	const char* DescribeDisconnectReason(NetDisconnectReason reason);
	// The enumerator's name: "ClientQuit", "Timeout", ... (Lua, automation).
	const char* NetDisconnectReasonName(NetDisconnectReason reason);
	// Reads a transport disconnect code: 0 is None, codes this build does not know are Unknown.
	NetDisconnectReason DisconnectReasonFromCode(uint32_t code);

	enum class NetMessageType : uint8_t
	{
		// Client to host, reliable: who is connecting.
		Hello = 1,
		// Host to client, reliable: the client's peer ID, and the scene to load when it is in another one.
		Welcome,
		// Host to client, unreliable: entity state.
		Snapshot,
		// Client to host, unreliable: acknowledgements, the state of entities it has authority over, and the inputs of the
		// characters it predicts.
		ClientUpdate,
		// Either way, reliable or not: a script's message or RPC (Lua Network.Send, Network.Rpc).
		Script,
		// Host to client, reliable: the host changed its scene; the client loads it too.
		LoadScene,
		// Client to host, reliable: it is in the scene the Welcome or a LoadScene named.
		SceneLoaded
	};

	struct NetHello
	{
		uint32_t ProtocolVersion = 0;
		// Only meaningful when ProtocolVersion is this build's: a newer peer's Hello may hold anything after it.
		uint64_t SchemaHash = 0;
		std::string Game;
		std::string GameVersion;
		// The scene the client is in (project-relative; empty for one that is no file of the project).
		std::string Scene;
		// What an earlier Welcome of this host gave it, to come back as the same peer (not valid: it is new), and the scene
		// epoch it was in then.
		NetToken Token;
		uint32_t SceneEpoch = 0;
	};

	struct NetWelcome
	{
		uint32_t PeerId = 0;
		// Snapshots per second the host sends; the client sends its updates at the same rate.
		float TickRate = 0.0f;
		// The host's scene epoch, and the scene to load first (empty: the client is in it already, or the host's is no file
		// of the project).
		uint32_t SceneEpoch = 1;
		std::string Scene;
		// Lets the client come back as this peer after its connection ended (not valid: the host does not allow it).
		NetToken Token;
		// The client's token was known: it has the peer ID it had before.
		bool Returning = false;
	};

	// The host plays another scene, or the same one from the start.
	struct NetLoadScene
	{
		// Counts the scenes of the session, from 1: state messages of another epoch are about entities that are gone, whose
		// IDs a restarted scene uses again.
		uint32_t SceneEpoch = 0;
		std::string Scene;
	};

	struct NetSceneLoaded
	{
		uint32_t SceneEpoch = 0;
	};

	struct NetFieldValue
	{
		// Index into the component's ComponentInfo::ReplicatedFields.
		uint32_t Field = 0;
		nlohmann::json Value;
	};

	// What happened to a component of an updated entity.
	enum class NetComponentChange : uint8_t
	{
		// Some of its replicated fields changed (at least one is listed).
		Changed = 0,
		// It is gone from the entity (no fields).
		Removed,
		// It is new on the entity (every replicated field is listed).
		Added
	};

	// One component of an updated entity. Only components that declare replicated fields appear.
	struct NetComponentUpdate
	{
		// Index into ReplicationSchema::GetComponents.
		uint32_t Component = 0;
		NetComponentChange Change = NetComponentChange::Changed;
		std::vector<NetFieldValue> Fields;
	};

	struct NetEntityUpdate
	{
		UUID Entity = 0;
		// Set when the entity's parent changed (0: a root).
		std::optional<UUID> Parent;
		std::vector<NetComponentUpdate> Components;
	};

	// A networked entity appearing on a client: its tree as scene-file entity records (SceneSerializer), root first.
	struct NetEntitySpawn
	{
		UUID Entity = 0;
		UUID Parent = 0;
		nlohmann::json Entities;
	};

	// The host's state of a character the receiving client predicts: after the newest of its inputs the host applied.
	struct NetPrediction
	{
		UUID Entity = 0;
		// The client's input sequence number (0: none applied yet).
		uint32_t Input = 0;
		CharacterState State;
		// The entity's local scale, which sizes the character: the owner hears of a change only here, as the host withholds
		// its Transform.
		glm::vec3 Scale = glm::vec3(1.0f);
	};

	// Fixed steps of a character a client predicts, numbered from First (consecutive), oldest first.
	struct NetInputs
	{
		UUID Entity = 0;
		uint32_t First = 0;
		std::vector<CharacterInput> Steps;
	};

	// What a state message carries besides entity records, sent whole in every message (never tracked as deltas).
	struct NetStateExtras
	{
		// Snapshot: the host's clock, in seconds since its session started, when it was sent (interpolation and lag
		// compensation run on it). Not sent in a ClientUpdate.
		double Time = 0.0;
		// Snapshot: the receiving client's predicted characters. Empty in a ClientUpdate.
		std::vector<NetPrediction> Predictions;
		// ClientUpdate: the inputs of the characters the client predicts that the host may not have yet. Empty in a
		// Snapshot.
		std::vector<NetInputs> Inputs;
		// ClientUpdate: entities the host spawned that the client lost (a script of its own destroyed them), which the host
		// spawns again. Empty in a Snapshot.
		std::vector<UUID> Missing;
	};

	// A Snapshot (host to client) or a ClientUpdate (client to host, which never holds spawns or despawns). Each entity
	// appears at most once across the three record lists, and at most once in each extras list.
	struct NetState
	{
		uint32_t Sequence = 0;
		// The newest message of the other direction the sender applied (0: none yet).
		uint32_t Acknowledged = 0;
		// The scene the records are about (NetLoadScene): the receiver drops a message of another one.
		uint32_t SceneEpoch = 1;
		std::vector<NetEntitySpawn> Spawns;
		std::vector<NetEntityUpdate> Updates;
		std::vector<UUID> Despawns;
		NetStateExtras Extras;
	};

	// What a Script message asks of the receiver's scripts.
	enum class NetScriptKind : uint8_t
	{
		// A named message for the receiver's Network.On handlers.
		Message = 0,
		// A call of a method an entity's script declares in its Rpcs table.
		Rpc
	};

	// A script message or RPC. A client's go to the host only; the host knows who sent it from the connection.
	struct NetScriptMessage
	{
		NetScriptKind Kind = NetScriptKind::Message;
		// The entity whose script the RPC calls; 0 for a message.
		UUID Entity = 0;
		// The message name, or the method an RPC calls: 1 to MaxScriptNameLength bytes of UTF-8.
		std::string Name;
		// The handler's arguments after the sender: a JSON array (Lua values: nil, booleans, numbers, strings, tables).
		nlohmann::json Arguments = nlohmann::json::array();
		// The scene its sender was in (NetworkSystem::SendScript sets it; 0: a client still on its way to the host's). An RPC
		// names an entity of that scene, and one in another may have the same ID; nothing else tells, as the channels promise
		// no order between them.
		uint32_t SceneEpoch = 1;
	};

	struct NetMessage
	{
		NetMessageType Type = NetMessageType::Hello;
		std::variant<NetHello, NetWelcome, NetState, NetScriptMessage, NetLoadScene, NetSceneLoaded> Body;
	};

	// The wire format of every message: a type byte, then the body. Decoders treat their input as hostile (NetReader),
	// bound every count and check every record with CheckUpdate and CheckSpawn; encoders write whatever they are given (the
	// tests encode invalid records on purpose), so producers check their records with the same functions.
	namespace NetProtocol {

		// "SVNT", first in a Hello: anything else is not a Suevite client.
		inline constexpr uint32_t Magic = 0x544E5653u;
		// Bump with every change to the format below.
		inline constexpr uint32_t Version = 4;
		// Longest game name or version in a Hello (ProjectConfig::MaxTextLength, checked where both are known).
		inline constexpr size_t MaxTextLength = 256;
		// Longest scene path (a client in one with a longer path says it is in none; a host cannot load one in a session).
		inline constexpr size_t MaxScenePathLength = 1024;
		inline constexpr uint32_t MaxRecords = 4096;
		inline constexpr uint32_t MaxComponentsPerEntity = 256;
		inline constexpr uint32_t MaxFieldsPerComponent = 256;
		inline constexpr uint32_t MaxSpawnEntities = 4096;
		// Characters one client may predict, and steps of each one ClientUpdate carries (the newest ones not acknowledged).
		inline constexpr uint32_t MaxPredictedCharacters = 64;
		inline constexpr uint32_t MaxInputsPerCharacter = 32;
		// Entities a ClientUpdate may ask for again (NetStateExtras::Missing).
		inline constexpr uint32_t MaxMissingEntities = 256;
		// The fastest a predicted character may be asked to move (m/s, the length of an input's velocity): faster inputs are
		// refused as invalid, and so are predicted states with a velocity component (on any axis) beyond it. A client's
		// characters stay below it and below their Networked.MaxInputSpeed (NetworkSystem::SyncPredictedCharacters).
		inline constexpr float MaxInputSpeed = 1000.0f;
		// The farthest from the origin (meters, on each axis) a predicted state may put a character.
		inline constexpr float MaxPredictedCoordinate = 1.0e7f;
		// The connection events Network.On delivers, which no script message may be named.
		inline constexpr const char* ConnectedEvent = "Connected";
		inline constexpr const char* DisconnectedEvent = "Disconnected";
		inline constexpr const char* PeerConnectedEvent = "PeerConnected";
		inline constexpr const char* PeerDisconnectedEvent = "PeerDisconnected";
		inline constexpr const char* PeerReadyEvent = "PeerReady";
		// A script message's name, its arguments and its whole encoding at most.
		inline constexpr size_t MaxScriptNameLength = 64;
		inline constexpr uint32_t MaxScriptArguments = 32;
		inline constexpr size_t MaxScriptMessageBytes = size_t{ 32 } * 1024;

		std::vector<uint8_t> EncodeHello(const NetHello& hello);
		std::vector<uint8_t> EncodeWelcome(const NetWelcome& welcome);
		std::vector<uint8_t> EncodeLoadScene(const NetLoadScene& load);
		std::vector<uint8_t> EncodeSceneLoaded(const NetSceneLoaded& loaded);
		// False when a value cannot be encoded (NetValue::Encode).
		bool WriteSpawn(NetWriter& writer, const NetEntitySpawn& spawn);
		bool WriteUpdate(NetWriter& writer, const NetEntityUpdate& update);
		// A Snapshot or ClientUpdate from records WriteSpawn and WriteUpdate wrote.
		std::vector<uint8_t> AssembleState(NetMessageType type, uint32_t sequence, uint32_t acknowledged, uint32_t sceneEpoch, std::span<const std::vector<uint8_t>> spawns, std::span<const std::vector<uint8_t>> updates, std::span<const UUID> despawns, const NetStateExtras& extras);
		// The bytes a type's extras take in its message (the sender keeps its records within what is left).
		size_t ExtrasBytes(NetMessageType type, const NetStateExtras& extras);
		// Whether a name is one of the connection events above.
		bool IsReservedScriptName(std::string_view name);
		// What is wrong with a predicted character's state on the wire, or an empty string: an input number past the last
		// (a client would number its next input 0), a time in the air outside [0, MaxSinceGrounded], a velocity component
		// beyond MaxInputSpeed, or a coordinate or scale beyond MaxPredictedCoordinate. The decoder and the host share it.
		std::string CheckPrediction(const NetPrediction& prediction);
		// Empty when the arguments cannot be encoded (NetValue::Encode) or the message would exceed MaxScriptMessageBytes.
		std::vector<uint8_t> EncodeScript(const NetScriptMessage& message);
		// What is wrong with a script message, or an empty string: a name that is empty, too long or not UTF-8, a message
		// named like a connection event, arguments that are not an array or too many, an RPC without
		// an entity or a message with one.
		std::string CheckScript(const NetScriptMessage& message);
		// Empty when a value cannot be encoded.
		std::vector<uint8_t> EncodeState(NetMessageType type, const NetState& state);

		// What is wrong with a record, or an empty string: an entity ID of 0 or its own parent, nothing to say, a component
		// the schema does not have or that declares no replicated fields, a core component added or removed, a removed one
		// with fields, an added one without every replicated field, a changed one without any, a component listed twice or
		// more than MaxComponentsPerEntity, a field index out of range or repeated. In a ClientUpdate also a parent, a component added or removed, or a Networked change: those are the
		// host's to decide.
		std::string CheckUpdate(const NetEntityUpdate& update, const ReplicationSchema& schema, NetMessageType type = NetMessageType::Snapshot);
		// The same for a spawn: its IDs, and 1 to MaxSpawnEntities records (whose contents SceneSerializer checks).
		std::string CheckSpawn(const NetEntitySpawn& spawn);

		// Decodes one message, checking component and field indices against the schema. A Hello whose version is not
		// Version decodes with only ProtocolVersion set, so the host can answer ProtocolMismatch. nullopt (with
		// outError) for anything malformed, including trailing bytes.
		std::optional<NetMessage> Decode(std::span<const uint8_t> bytes, const ReplicationSchema& schema, std::string& outError);

	}

}
