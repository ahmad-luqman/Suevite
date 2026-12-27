#include "Suevite/Asset/MaterialAsset.h"

#include "Suevite/Asset/AssetKey.h"
#include "Suevite/Asset/AssetManager.h"
#include "Suevite/Asset/AssetRegistry.h"
#include "Suevite/Asset/SurfaceShader.h"
#include "Suevite/Core/Assert.h"
#include "Suevite/Core/EnumNames.h"
#include "Suevite/Core/FileSystem.h"
#include "Suevite/Core/JsonUtils.h"
#include "Suevite/Math/Math.h"
#include "Suevite/Project/Project.h"
#include "Suevite/Scene/Components.h"

#include <spdlog/fmt/fmt.h>
#include <spdlog/fmt/ranges.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iterator>
#include <stdexcept>

namespace Suevite::MaterialAsset {

	using json = nlohmann::json;

	namespace {

		// The component's maps, in MaterialTextureSlot order (the component's field names are Slots' MapField names).
		constexpr std::string MaterialComponent::* ComponentMaps[] = { &MaterialComponent::AlbedoMap, &MaterialComponent::NormalMap, &MaterialComponent::MetallicRoughnessMap, &MaterialComponent::OcclusionMap, &MaterialComponent::EmissiveMap, &MaterialComponent::ClearcoatMap, &MaterialComponent::ClearcoatRoughnessMap, &MaterialComponent::ClearcoatNormalMap, &MaterialComponent::TransmissionMap };
		static_assert(std::size(ComponentMaps) == MaterialTextureSlotCount);

		template<size_t N>
		bool Contains(const char* const (&names)[N], std::string_view key)
		{
			return std::find(std::begin(names), std::end(names), key) != std::end(names);
		}

		bool IsTopLevelKey(std::string_view key)
		{
			return key == "Version" || key == "TextureTransforms" || key == "Shader" || key == "Parameters" || Contains(ScalarFields, key) || std::any_of(std::begin(Slots), std::end(Slots), [&](const SlotInfo& slot) { return key == slot.MapField; });
		}

		// Reads fields while tracking the location a failure reports, like the animation graph parser.
		class MaterialParser
		{
		public:
			MaterialParser(std::vector<std::string>* warnings, const AssetRegistry* registry)
				: m_Warnings(warnings)
				, m_Registry(registry)
			{
			}

			MaterialData Parse(const json& data)
			{
				if (!data.is_object())
					throw std::runtime_error("expected an object");
				for (const auto& [key, value] : data.items())
					if (!IsTopLevelKey(key))
						throw std::runtime_error("material: unknown key '" + key + "'");
				m_Location = "Version";
				uint32_t version = 0;
				if (!data.contains("Version") || !JsonToUInt32(data["Version"], version))
					throw std::runtime_error("required, a nonnegative integer");
				if (version != FormatVersion)
					throw std::runtime_error(fmt::format("unsupported version {} (expected {})", version, FormatVersion));

				MaterialData material;
				Vector(data, "AlbedoColor", material.AlbedoColor);
				Number(data, "Metallic", material.Metallic);
				Number(data, "Roughness", material.Roughness);
				Vector(data, "EmissiveColor", material.EmissiveColor);
				Number(data, "EmissiveIntensity", material.EmissiveIntensity);
				if (const auto* mode = Find(data, "AlphaMode"))
				{
					const auto parsed = mode->is_string() ? EnumFromName<AlphaMode>(AlphaModeNames, mode->get_ref<const std::string&>()) : std::nullopt;
					if (!parsed)
						throw std::runtime_error("expected \"Opaque\", \"Mask\" or \"Blend\"");
					material.Alpha = *parsed;
				}
				Number(data, "AlphaCutoff", material.AlphaCutoff);
				if (const auto* doubleSided = Find(data, "DoubleSided"))
				{
					if (!doubleSided->is_boolean())
						throw std::runtime_error("expected a boolean");
					material.DoubleSided = doubleSided->get<bool>();
				}
				Number(data, "NormalScale", material.NormalScale);
				Number(data, "OcclusionStrength", material.OcclusionStrength);
				Number(data, "Clearcoat", material.Clearcoat);
				Number(data, "ClearcoatRoughness", material.ClearcoatRoughness);
				Number(data, "ClearcoatNormalScale", material.ClearcoatNormalScale);
				Number(data, "Transmission", material.Transmission);
				for (const SlotInfo& slot : Slots)
					if (const auto* reference = Find(data, slot.MapField))
						material.*slot.Map = Reference(*reference);
				if (const auto* shader = Find(data, "Shader"))
					material.Shader = Reference(*shader);
				if (const auto* parameters = Find(data, "Parameters"))
				{
					if (!parameters->is_object())
						throw std::runtime_error("expected an object");
					// In name order, as the object keeps them.
					for (const auto& [name, value] : parameters->items())
						material.Parameters.push_back(Parameter(name, value));
				}
				if (const auto* transforms = Find(data, "TextureTransforms"))
				{
					if (!transforms->is_object())
						throw std::runtime_error("expected an object");
					for (const auto& [key, value] : transforms->items())
						if (std::none_of(std::begin(Slots), std::end(Slots), [&](const SlotInfo& slot) { return key == slot.Name; }))
						{
							m_Location.clear();
							std::vector<std::string_view> names;
							for (const SlotInfo& slot : Slots)
								names.emplace_back(slot.Name);
							throw std::runtime_error(fmt::format("TextureTransforms: unknown slot '{}' (expected {})", key, fmt::join(names, ", ")));
						}
					for (size_t slot = 0; slot < MaterialTextureSlotCount; slot++)
						if (const auto* transform = Find(*transforms, Slots[slot].Name))
						{
							const std::string location = "TextureTransforms." + std::string(Slots[slot].Name);
							m_Location = location;
							if (!transform->is_object())
								throw std::runtime_error("expected an object");
							for (const auto& [key, value] : transform->items())
								if (!Contains(TransformFields, key))
								{
									m_Location.clear();
									throw std::runtime_error(fmt::format("{}: unknown key '{}'", location, key));
								}
							auto& value = material.TextureTransforms[slot];
							Vector(*transform, "Offset", value.Offset, location + ".");
							Vector(*transform, "Scale", value.Scale, location + ".");
							Number(*transform, "Rotation", value.Rotation, location + ".");
							if (const auto* texCoord = Find(*transform, "TexCoord", location + "."); texCoord && (!JsonToUInt32(*texCoord, value.TexCoord) || value.TexCoord > 1))
								throw std::runtime_error("expected 0 or 1");
						}
				}
				m_Location.clear();
				if (auto problem = Validate(material))
					throw std::runtime_error(*problem);
				return material;
			}

			const std::string& GetLocation() const { return m_Location; }

		private:
			const json* Find(const json& object, const char* key, const std::string& prefix = {})
			{
				const auto it = object.find(key);
				if (it == object.end())
					return nullptr;
				m_Location = prefix + key;
				return &*it;
			}

			void Number(const json& object, const char* key, float& value, const std::string& prefix = {})
			{
				if (const auto* element = Find(object, key, prefix); element && !JsonToFloat(*element, value))
					throw std::runtime_error("expected a finite float");
			}

			template<glm::length_t N>
			void Vector(const json& object, const char* key, glm::vec<N, float>& value, const std::string& prefix = {})
			{
				const auto* element = Find(object, key, prefix);
				if (!element)
					return;
				if (!element->is_array() || element->size() != N)
					throw std::runtime_error(fmt::format("expected an array of {} numbers", N));
				for (glm::length_t i = 0; i < N; i++)
					if (!JsonToFloat((*element)[i], value[i]))
						throw std::runtime_error(fmt::format("expected an array of {} finite floats", N));
			}

			MaterialParameter Parameter(const std::string& name, const json& value)
			{
				m_Location = "Parameters." + name;
				MaterialParameter parameter{ name };
				if (value.is_boolean())
				{
					parameter.Type = MaterialParameter::Kind::Bool;
					parameter.Value.x = value.get<bool>() ? 1.0f : 0.0f;
				}
				else if (value.is_number())
				{
					if (!JsonToFloat(value, parameter.Value.x))
						throw std::runtime_error("expected a finite float");
				}
				else if (value.is_array())
				{
					if (value.size() < 2 || value.size() > 4)
						throw std::runtime_error("expected 2 to 4 numbers");
					parameter.Components = static_cast<uint32_t>(value.size());
					for (size_t i = 0; i < value.size(); i++)
						if (!JsonToFloat(value[i], parameter.Value[static_cast<glm::length_t>(i)]))
							throw std::runtime_error("expected finite floats");
				}
				else if (value.is_string() || value.is_object())
				{
					parameter.Type = MaterialParameter::Kind::Texture;
					parameter.Texture = Reference(value);
				}
				else
					throw std::runtime_error("expected a number, an array of numbers, a boolean or a texture reference");
				return parameter;
			}

			std::string Reference(const json& value)
			{
				if (value.is_string())
					return value.get<std::string>();
				if (!value.is_object())
					throw std::runtime_error("asset reference must be a path string or {UUID, Path} strings");
				const AssetRegistry* registry = m_Registry;
				if (!registry && Project::GetActive())
					registry = &Project::GetActive()->GetAssets();
				if (!registry)
					throw std::runtime_error("UUID asset references require an active project");
				std::string path, error;
				if (!registry->Decode(value, path, error, true))
					throw std::runtime_error(error);
				if (!error.empty() && m_Warnings)
					m_Warnings->push_back(m_Location + ": " + error);
				return path;
			}

			std::vector<std::string>* m_Warnings = nullptr;
			const AssetRegistry* m_Registry = nullptr;
			std::string m_Location;
		};

		// The shortest decimal that reads back as the same float: files are written by people and agents too, and 0.6
		// should not read 0.6000000238418579.
		json Shortest(float value)
		{
			// Read back by the JSON parser, which ignores the C locale's decimal separator (strtod would not).
			const json shortest = ParseJson(fmt::format("{}", value));
			// Near FLT_MAX the shortest decimal exceeds the float range as a double, which JsonToFloat would reject.
			float check = 0;
			return shortest.is_number() && JsonToFloat(shortest, check) && check == value ? shortest : json(static_cast<double>(value));
		}
		json ToJson(const glm::vec2& v)
		{
			return json::array({ Shortest(v.x), Shortest(v.y) });
		}
		json ToJson(const glm::vec3& v)
		{
			return json::array({ Shortest(v.x), Shortest(v.y), Shortest(v.z) });
		}
		json ToJson(const glm::vec4& v)
		{
			return json::array({ Shortest(v.x), Shortest(v.y), Shortest(v.z), Shortest(v.w) });
		}

		json ToJson(const MaterialParameter& parameter)
		{
			switch (parameter.Type)
			{
				case MaterialParameter::Kind::Bool:
					return parameter.Value.x != 0.0f;
				case MaterialParameter::Kind::Texture:
					return parameter.Texture;
				case MaterialParameter::Kind::Number:
					break;
			}
			if (parameter.Components == 1)
				return Shortest(parameter.Value.x);
			json values = json::array();
			for (uint32_t i = 0; i < parameter.Components; i++)
				values.push_back(Shortest(parameter.Value[static_cast<glm::length_t>(i)]));
			return values;
		}

		// Turns a path string into a {UUID, Path} object; one that is not onlyPath's (when given) stays.
		bool EncodeReference(AssetRegistry& assets, const std::string& field, json& value, const std::string& onlyPath, std::string& outError)
		{
			if (!value.is_string())
				return true;
			const std::string path = value.get<std::string>();
			if (!onlyPath.empty() && !assets.ReferencesFolder(path, onlyPath))
				return true;
			json reference;
			if (!assets.Encode(path, reference, outError))
			{
				outError.insert(0, field + ": ");
				return false;
			}
			value = std::move(reference);
			return true;
		}

		bool IsIdentity(const TextureTransform& transform)
		{
			return transform.Offset == glm::vec2(0) && transform.Scale == glm::vec2(1) && transform.Rotation == 0 && transform.TexCoord == 0;
		}

	}

	bool IsMaterialFile(std::string_view path)
	{
		return FileSystem::GetLowercaseExtension(FileSystem::PathFromUtf8(path)) == Extension;
	}

	bool IsMaterialKey(std::string_view key)
	{
		if (ParseSubAssetIndex(key, ImportedMaterialMarker))
			return AssetManager::IsMeshFile(std::string(GetAssetSource(key)));
		return GetSubAssetFragment(key).empty() && IsMaterialFile(key);
	}

	bool IsTextureKey(std::string_view key)
	{
		if (ParseSubAssetIndex(key, EmbeddedImageMarker))
			return AssetManager::IsMeshFile(std::string(GetAssetSource(key)));
		return GetSubAssetFragment(key).empty() && AssetManager::IsTextureFile(std::string(key));
	}

	std::optional<std::string> Validate(const MaterialData& material)
	{
		// The glTF importer's rules (and the Material component's), plus finiteness everywhere: materials from files,
		// models and components are interchangeable, so none may be valid in one form and not another.
		for (glm::length_t i = 0; i < 4; i++)
			if (!std::isfinite(material.AlbedoColor[i]))
				return fmt::format("AlbedoColor must be finite (got {})", material.AlbedoColor[i]);
		for (glm::length_t i = 0; i < 3; i++)
			if (!std::isfinite(material.EmissiveColor[i]))
				return fmt::format("EmissiveColor must be finite (got {})", material.EmissiveColor[i]);
		const std::pair<const char*, float> finiteFields[] = { { "Metallic", material.Metallic }, { "Roughness", material.Roughness }, { "AlphaCutoff", material.AlphaCutoff }, { "NormalScale", material.NormalScale }, { "ClearcoatNormalScale", material.ClearcoatNormalScale } };
		for (const auto& [name, value] : finiteFields)
			if (!std::isfinite(value))
				return fmt::format("{} {} must be finite", name, value);
		const std::pair<const char*, float> unitFields[] = { { "OcclusionStrength", material.OcclusionStrength }, { "Clearcoat", material.Clearcoat }, { "ClearcoatRoughness", material.ClearcoatRoughness }, { "Transmission", material.Transmission } };
		for (const auto& [name, value] : unitFields)
			if (!std::isfinite(value) || value < 0 || value > 1)
				return fmt::format("{} {} must be in [0, 1]", name, value);
		if (!std::isfinite(material.EmissiveIntensity) || material.EmissiveIntensity < 0)
			return fmt::format("EmissiveIntensity {} must be finite and nonnegative", material.EmissiveIntensity);
		if (static_cast<uint32_t>(material.Alpha) > static_cast<uint32_t>(AlphaMode::Blend))
			return "AlphaMode is not Opaque, Mask or Blend";
		for (size_t slot = 0; slot < MaterialTextureSlotCount; slot++)
		{
			const auto& transform = material.TextureTransforms[slot];
			if (!Math::IsFinite(transform.Offset) || !Math::IsFinite(transform.Scale) || !std::isfinite(transform.Rotation))
				return fmt::format("TextureTransforms.{} must be finite", Slots[slot].Name);
			if (transform.TexCoord > 1)
				return fmt::format("TextureTransforms.{}.TexCoord {} must be 0 or 1", Slots[slot].Name, transform.TexCoord);
		}
		if (!material.Shader.empty() && !SurfaceShaderCompiler::IsShaderFile(material.Shader) && !AssetRegistry::IsUnresolvedKey(material.Shader))
			return fmt::format("Shader '{}' is not a {} file", material.Shader, SurfaceShaderCompiler::Extension);
		if (material.Parameters.size() > MaxParameters)
			return fmt::format("Parameters holds at most {} values", MaxParameters);
		for (size_t i = 0; i < material.Parameters.size(); i++)
		{
			const MaterialParameter& parameter = material.Parameters[i];
			if (!SurfaceShaderCompiler::IsParameterName(parameter.Name))
				return fmt::format("Parameters: '{}' cannot name a parameter (a capital letter, then letters, digits and single '_')", parameter.Name);
			if (i > 0 && material.Parameters[i - 1].Name >= parameter.Name)
				return "Parameters must be sorted by name, each name once";
			if (!Math::IsFinite(glm::vec3(parameter.Value)) || !std::isfinite(parameter.Value.w) || parameter.Components < 1 || parameter.Components > 4)
				return fmt::format("Parameters.{} must be 1 to 4 finite numbers", parameter.Name);
		}
		return std::nullopt;
	}

	std::optional<MaterialData> FromJson(const json& data, std::string& outError, std::vector<std::string>* outWarnings, const AssetRegistry* registry)
	{
		MaterialParser parser(outWarnings, registry);
		try
		{
			return parser.Parse(data);
		}
		catch (const std::exception& error)
		{
			outError = parser.GetLocation().empty() ? std::string(error.what()) : parser.GetLocation() + ": " + error.what();
		}
		return std::nullopt;
	}

	std::optional<MaterialData> FromText(std::string_view text, std::string& outError, std::vector<std::string>* outWarnings, const AssetRegistry* registry)
	{
		const json data = ParseJson(text, outError);
		if (data.is_discarded())
			return std::nullopt;
		return FromJson(data, outError, outWarnings, registry);
	}

	std::optional<json> ToJson(const MaterialData& material, bool encodeReferences, std::string& outError)
	{
		if (auto problem = Validate(material))
		{
			outError = *problem;
			return std::nullopt;
		}
		if (encodeReferences && !Project::GetActive())
		{
			outError = "encoding material references requires an active project";
			return std::nullopt;
		}
		json data = {
			{ "Version", FormatVersion },
			{ "AlbedoColor", ToJson(material.AlbedoColor) },
			{ "Metallic", Shortest(material.Metallic) },
			{ "Roughness", Shortest(material.Roughness) },
			{ "EmissiveColor", ToJson(material.EmissiveColor) },
			{ "EmissiveIntensity", Shortest(material.EmissiveIntensity) },
			{ "AlphaMode", AlphaModeNames[static_cast<size_t>(material.Alpha)] },
			{ "AlphaCutoff", Shortest(material.AlphaCutoff) },
			{ "DoubleSided", material.DoubleSided },
			{ "NormalScale", Shortest(material.NormalScale) },
			{ "OcclusionStrength", Shortest(material.OcclusionStrength) },
			{ "Clearcoat", Shortest(material.Clearcoat) },
			{ "ClearcoatRoughness", Shortest(material.ClearcoatRoughness) },
			{ "ClearcoatNormalScale", Shortest(material.ClearcoatNormalScale) },
			{ "Transmission", Shortest(material.Transmission) },
		};
		for (const SlotInfo& slot : Slots)
			data[slot.MapField] = material.*slot.Map;
		if (!material.Shader.empty() || !material.Parameters.empty())
		{
			data["Shader"] = material.Shader;
			json& parameters = data["Parameters"] = json::object();
			for (const MaterialParameter& parameter : material.Parameters)
				parameters[parameter.Name] = ToJson(parameter);
		}
		if (encodeReferences && !EncodeReferences(data, outError))
			return std::nullopt;
		json transforms = json::object();
		for (size_t slot = 0; slot < MaterialTextureSlotCount; slot++)
		{
			const auto& transform = material.TextureTransforms[slot];
			if (!IsIdentity(transform))
				transforms[Slots[slot].Name] = { { "Offset", ToJson(transform.Offset) }, { "Scale", ToJson(transform.Scale) }, { "Rotation", Shortest(transform.Rotation) }, { "TexCoord", transform.TexCoord } };
		}
		if (!transforms.empty())
			data["TextureTransforms"] = std::move(transforms);
		return data;
	}

	bool EncodeReferences(json& data, std::string& outError, const std::string& onlyPath)
	{
		const auto& project = Project::GetActive();
		if (!project || !data.is_object())
			return true;
		AssetRegistry& assets = project->GetAssets();
		for (const SlotInfo& slot : Slots)
			if (const auto value = data.find(slot.MapField); value != data.end() && !EncodeReference(assets, slot.MapField, *value, onlyPath, outError))
				return false;
		if (const auto shader = data.find("Shader"); shader != data.end() && !EncodeReference(assets, "Shader", *shader, onlyPath, outError))
			return false;
		if (const auto parameters = data.find("Parameters"); parameters != data.end() && parameters->is_object())
			for (auto& [name, value] : parameters->items())
				if (!EncodeReference(assets, "Parameters." + name, value, onlyPath, outError))
					return false;
		return true;
	}

	MaterialData FromComponent(const MaterialComponent& component)
	{
		MaterialData material = ScalarsFromComponent(component);
		for (size_t slot = 0; slot < MaterialTextureSlotCount; slot++)
			material.*Slots[slot].Map = component.*ComponentMaps[slot];
		return material;
	}

	MaterialData ScalarsFromComponent(const MaterialComponent& component)
	{
		MaterialData material;
		material.AlbedoColor = component.AlbedoColor;
		material.Metallic = component.Metallic;
		material.Roughness = component.Roughness;
		material.EmissiveColor = component.EmissiveColor;
		material.EmissiveIntensity = component.EmissiveIntensity;
		material.Clearcoat = component.Clearcoat;
		material.ClearcoatRoughness = component.ClearcoatRoughness;
		material.Transmission = component.Transmission;
		// Overrides have no alpha mode: alpha below one blends and is coverage.
		material.Alpha = component.AlbedoColor.a < 0.999f ? AlphaMode::Blend : AlphaMode::Opaque;
		material.TextureTransforms.fill({ component.UVOffset, component.UVScale, component.UVRotation, 0 });
		return material;
	}

	std::array<const std::string*, MaterialTextureSlotCount> GetMaps(const MaterialData& material)
	{
		std::array<const std::string*, MaterialTextureSlotCount> maps{};
		for (size_t slot = 0; slot < MaterialTextureSlotCount; slot++)
			maps[slot] = &(material.*Slots[slot].Map);
		return maps;
	}

	std::array<const std::string*, MaterialTextureSlotCount> GetMaps(const MaterialComponent& component)
	{
		std::array<const std::string*, MaterialTextureSlotCount> maps{};
		for (size_t slot = 0; slot < MaterialTextureSlotCount; slot++)
			maps[slot] = &(component.*ComponentMaps[slot]);
		return maps;
	}

	std::vector<std::string> GetTextures(const MaterialData& material)
	{
		std::vector<std::string> textures;
		for (const SlotInfo& slot : Slots)
			if (const std::string& map = material.*slot.Map; !map.empty())
				textures.push_back(map);
		for (const MaterialParameter& parameter : material.Parameters)
			if (!parameter.Texture.empty())
				textures.push_back(parameter.Texture);
		return textures;
	}

	std::vector<AssetUse> GetAssetUses(const MaterialData& material)
	{
		std::vector<AssetUse> uses;
		for (const SlotInfo& slot : Slots)
			if (const std::string& map = material.*slot.Map; !map.empty())
				uses.push_back({ slot.MapField, &map });
		for (const MaterialParameter& parameter : material.Parameters)
			if (!parameter.Texture.empty())
				uses.push_back({ "Parameters." + parameter.Name, &parameter.Texture });
		if (!material.Shader.empty())
			uses.push_back({ "Shader", &material.Shader, true });
		return uses;
	}

	std::vector<std::string> CheckParameters(const MaterialData& material, const SurfaceShader& shader)
	{
		std::vector<std::string> problems;
		for (const MaterialParameter& parameter : material.Parameters)
		{
			const bool isTexture = parameter.Type == MaterialParameter::Kind::Texture;
			if (shader.FindTexture(parameter.Name))
			{
				if (!isTexture)
					problems.push_back(fmt::format("Parameters.{} must be a texture reference: '{}' declares it as a texture", parameter.Name, material.Shader));
				continue;
			}
			const SurfaceShader::Parameter* declared = shader.FindParameter(parameter.Name);
			if (!declared)
			{
				problems.push_back(fmt::format("Parameters.{} does nothing: '{}' declares no such parameter", parameter.Name, material.Shader));
				continue;
			}
			const bool wantsBool = declared->Type == ShaderParameterType::Bool;
			const uint32_t components = SurfaceShaderCompiler::GetComponentCount(declared->Type);
			if (isTexture || wantsBool != (parameter.Type == MaterialParameter::Kind::Bool) || components != parameter.Components)
				problems.push_back(fmt::format("Parameters.{} must be {}: '{}' declares it as {}", parameter.Name, wantsBool ? std::string("true or false") : (components == 1 ? std::string("a number") : fmt::format("an array of {} numbers", components)), material.Shader, SurfaceShaderCompiler::GetTypeName(declared->Type)));
			else if (declared->Type == ShaderParameterType::Int && parameter.Value.x != std::round(parameter.Value.x))
				problems.push_back(fmt::format("Parameters.{} must be a whole number: '{}' declares it as int", parameter.Name, material.Shader));
		}
		return problems;
	}

	std::string MakeFileName(std::string_view name)
	{
		constexpr size_t MaxLength = 64;
		std::string result;
		for (const char c : name.substr(0, MaxLength))
			result += std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '.' || c == '_' || c == '-' ? c : '_';
		const size_t first = result.find_first_not_of(". ");
		if (first == std::string::npos)
			return {};
		result = result.substr(first, result.find_last_not_of(". ") - first + 1);
		// Windows reserves these device names with any extension ("NUL.001.bmaterial" is NUL): the part before the first
		// dot must not be one, so a suffix goes right after it.
		static constexpr std::string_view Reserved[] = { "con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9" };
		const size_t stem = std::min(result.find('.'), result.size());
		if (std::find(std::begin(Reserved), std::end(Reserved), FileSystem::ToLowerAscii(result.substr(0, stem))) != std::end(Reserved))
		{
			result.insert(stem, "_");
			if (result.size() > MaxLength)
				result.resize(MaxLength);
		}
		return result;
	}

}
