#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Reflection/AggregateMembers.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/EnTT.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	namespace {

		bool IsPascalCase(std::string_view name)
		{
			if (name.empty() || name.front() < 'A' || name.front() > 'Z')
				return false;
			return std::ranges::all_of(name, [](char character) {
				return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z')
					|| (character >= '0' && character <= '9');
			});
		}

		// The completeness rule of Core.md C7: one field per aggregate member, no member described twice
		template<typename T>
		void CheckDescribedOnce()
		{
			const TypeInfo& type = GetTypeInfo<T>();
			CAPTURE(type.GetName());
			CHECK(ComponentRegistry::Get<T>().Type == &type);
			CHECK(type.GetFields().size() == CountAggregateMembers<T>());
			std::set<std::string> names;
			std::set<size_t> offsets;
			for (const FieldInfo& field : type.GetFields())
			{
				CHECK(names.insert(field.Name).second);
				CHECK(offsets.insert(field.Offset).second);
				CHECK_FALSE(field.Documentation.empty());
			}
		}

		template<typename... Component>
		void CheckEveryComponentDescribedOnce(ComponentList<Component...>)
		{
			(CheckDescribedOnce<Component>(), ...);
		}

		// Arch §10.1: the component name is the C++ type name minus "Component", and every name is PascalCase
		template<typename T>
		void CheckNames()
		{
			const ComponentDescriptor& descriptor = ComponentRegistry::Get<T>();
			const TypeInfo& type = GetTypeInfo<T>();
			std::string_view typeName = entt::type_name<T>::value();
			const size_t separator = typeName.rfind("::");
			if (separator != std::string_view::npos)
				typeName.remove_prefix(separator + 2);
			CAPTURE(typeName);
			REQUIRE(typeName.ends_with("Component"));
			typeName.remove_suffix(std::string_view("Component").size());

			CHECK(descriptor.Name == typeName);
			CHECK(type.GetName() == descriptor.Name);
			CHECK(IsPascalCase(descriptor.Name));
			CHECK(ComponentRegistry::Find(descriptor.Name) == &descriptor);
			for (const FieldInfo& field : type.GetFields())
			{
				CAPTURE(field.Name);
				CHECK(IsPascalCase(field.Name));
				std::set<std::string> enumerators;
				for (const std::string& enumerator : field.EnumNames)
				{
					CHECK(IsPascalCase(enumerator));
					CHECK(enumerators.insert(enumerator).second);
				}
			}
		}

		template<typename... Component>
		void CheckEveryComponentName(ComponentList<Component...>)
		{
			(CheckNames<Component>(), ...);
		}

		// The synonyms of Design/Scene.md §3.1: suggestion-only names for did-you-mean messages
		struct SynonymCase
		{
			std::string_view Component;
			std::string_view Field;
			std::string_view Synonym;
		};

		constexpr std::array<SynonymCase, 15> SynonymCases = { {
			{ "Transform", "Translation", "Position" },
			{ "Transform", "Translation", "Location" },
			{ "Transform", "Rotation", "Orientation" },
			{ "Transform", "Rotation", "EulerAngles" },
			{ "Transform", "Scale", "Size" },
			{ "Camera", "VerticalFieldOfView", "FieldOfView" },
			{ "Camera", "VerticalFieldOfView", "Fov" },
			{ "Camera", "NearClip", "Near" },
			{ "Camera", "NearClip", "NearPlane" },
			{ "Camera", "FarClip", "Far" },
			{ "Camera", "FarClip", "FarPlane" },
			{ "RigidBody", "BodyType", "Type" },
			{ "RigidBody", "BodyType", "MotionType" },
			{ "AudioSource", "Clip", "Sound" },
			{ "UIText", "FontSize", "Size" },
		} };

		// The units and ranges of Design/Scene.md section 3.2 (Arch section 10.3); every other field has neither
		struct RangeCase
		{
			std::string_view Component;
			std::string_view Field;
			std::string_view Units;
			std::optional<double> Minimum;
			std::optional<double> Maximum;
			bool MinimumExclusive;
		};

		constexpr std::array<RangeCase, 52> RangeCases = { {
			{ "Transform", "Translation", "m", {}, {}, false },
			{ "Transform", "Rotation", "deg", {}, {}, false },
			{ "Camera", "VerticalFieldOfView", "deg", 1.0, 179.0, false },
			{ "Camera", "OrthographicSize", "m", 0.0, {}, true },
			{ "Camera", "NearClip", "m", 0.0, {}, true },
			{ "Camera", "FarClip", "m", {}, {}, false },
			{ "DirectionalLight", "Intensity", "lux", 0.0, 1.0e6, false },
			{ "DirectionalLight", "ShadowDistance", "m", 1.0, 2000.0, false },
			{ "DirectionalLight", "ShadowDepthBias", "", 0.0, 10.0, false },
			{ "DirectionalLight", "ShadowNormalBias", "texels", 0.0, 10.0, false },
			{ "PointLight", "Intensity", "cd", 0.0, 1.0e7, false },
			{ "PointLight", "Range", "m", 0.0, {}, true },
			{ "SpotLight", "Intensity", "cd", 0.0, 1.0e7, false },
			{ "SpotLight", "Range", "m", 0.0, {}, true },
			{ "SpotLight", "InnerConeAngle", "deg", 0.0, 89.0, false },
			{ "SpotLight", "OuterConeAngle", "deg", 0.0, 89.0, false },
			{ "SpotLight", "ShadowDepthBias", "", 0.0, 10.0, false },
			{ "SpotLight", "ShadowNormalBias", "texels", 0.0, 10.0, false },
			{ "Environment", "Intensity", "cd/m²", 0.0, 1.0e6, false },
			{ "Environment", "Rotation", "deg", {}, {}, false },
			{ "PostProcess", "EV100", "", -10.0, 25.0, false },
			{ "PostProcess", "ExposureCompensation", "EV", -10.0, 10.0, false },
			{ "PostProcess", "AutoExposureMinEV100", "", -10.0, 25.0, false },
			{ "PostProcess", "AutoExposureMaxEV100", "", -10.0, 25.0, false },
			{ "PostProcess", "BloomIntensity", "", 0.0, 1.0, false },
			{ "PostProcess", "AmbientOcclusionRadius", "m", 0.05, 5.0, false },
			{ "UIText", "FontSize", "px", 1.0, 1000.0, false },
			{ "UIText", "OutlineWidth", "em", 0.0, 0.12, false },
			{ "UIText", "Position", "px", {}, {}, false },
			{ "UIImage", "Size", "px", 0.0, {}, false },
			{ "UIImage", "Position", "px", {}, {}, false },
			{ "RigidBody", "Mass", "kg", 0.001, 1.0e6, false },
			{ "RigidBody", "Friction", "", 0.0, 10.0, false },
			{ "RigidBody", "Restitution", "", 0.0, 1.0, false },
			{ "RigidBody", "LinearDamping", "", 0.0, 100.0, false },
			{ "RigidBody", "AngularDamping", "", 0.0, 100.0, false },
			{ "RigidBody", "GravityFactor", "", -100.0, 100.0, false },
			{ "BoxCollider", "HalfExtents", "m", 0.0, {}, true },
			{ "BoxCollider", "Offset", "m", {}, {}, false },
			{ "SphereCollider", "Radius", "m", 0.0, {}, true },
			{ "SphereCollider", "Offset", "m", {}, {}, false },
			{ "CapsuleCollider", "Radius", "m", 0.0, {}, true },
			{ "CapsuleCollider", "HalfHeight", "m", 0.0, {}, false },
			{ "CapsuleCollider", "Offset", "m", {}, {}, false },
			{ "CylinderCollider", "Radius", "m", 0.0, {}, true },
			{ "CylinderCollider", "HalfHeight", "m", 0.0, {}, true },
			{ "CylinderCollider", "Offset", "m", {}, {}, false },
			{ "AudioSource", "Volume", "", 0.0, 4.0, false },
			{ "AudioSource", "Pitch", "", 0.1, 4.0, false },
			{ "AudioSource", "MinDistance", "m", 0.0, {}, true },
			{ "AudioSource", "MaxDistance", "m", {}, {}, false },
			{ "AudioSource", "Rolloff", "", 0.0, 10.0, false },
		} };

		// The one error of reading {key: null} with type, which must be an unknown key
		Error ReadUnknownKey(const TypeInfo& type, std::string_view key)
		{
			const std::vector<Error> errors = ValidateJSON(type, JSON{ { std::string(key), nullptr } });
			REQUIRE(errors.size() == 1);
			return errors.front();
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("ComponentTypes: every data member is described exactly once")
		{
			CheckEveryComponentDescribedOnce(AllComponents{});
			// The registry holds one descriptor per component, in ordinal name order
			const std::span<const ComponentDescriptor> descriptors = ComponentRegistry::GetAll();
			CHECK(descriptors.size() == GetComponentCount(AllComponents{}));
			CHECK(std::ranges::is_sorted(descriptors, {}, &ComponentDescriptor::Name));
		}

		TEST_CASE("ComponentTypes: names follow Arch section 10.1")
		{
			CheckEveryComponentName(AllComponents{});
			CHECK(ComponentRegistry::Find("RigidBodyComponent") == nullptr);
			CHECK(ComponentRegistry::Find("rigidBody") == nullptr);

			// Scene's own enums serialize by enumerator name, index = value
			const std::span<const std::string_view> bodyTypes = GetEnumNames<BodyType>();
			CHECK(std::vector<std::string_view>(bodyTypes.begin(), bodyTypes.end())
				== std::vector<std::string_view>{ "Static", "Dynamic", "Kinematic" });
			const std::span<const std::string_view> fieldTypes = GetEnumNames<ScriptFieldType>();
			CHECK(std::vector<std::string_view>(fieldTypes.begin(), fieldTypes.end())
				== std::vector<std::string_view>{ "Unknown", "Number", "Integer", "Boolean", "String", "Vec2", "Vec3",
					"Vec4", "Color", "Entity", "Asset" });
		}

		TEST_CASE("ComponentTypes: every synonym of section 3.1 suggests its field")
		{
			for (const SynonymCase& synonymCase : SynonymCases)
			{
				CAPTURE(synonymCase.Component);
				CAPTURE(synonymCase.Synonym);
				const ComponentDescriptor* descriptor = ComponentRegistry::Find(synonymCase.Component);
				REQUIRE(descriptor != nullptr);
				REQUIRE(descriptor->Type != nullptr);
				const FieldInfo* field = descriptor->Type->FindField(synonymCase.Field);
				REQUIRE(field != nullptr);
				CHECK(std::find(field->Synonyms.begin(), field->Synonyms.end(), synonymCase.Synonym)
					!= field->Synonyms.end());

				// Never accepted as a key: it fails at its own pointer and suggests the field
				const Error error = ReadUnknownKey(*descriptor->Type, synonymCase.Synonym);
				CHECK(error.Pointer == "/" + std::string(synonymCase.Synonym));
				CHECK(
					error.Message.find("did you mean '" + std::string(synonymCase.Field) + "'?") != std::string::npos);
			}

			// The Arch §8.2 example: "Postion" is one edit from the synonym Position
			const Error postion = ReadUnknownKey(GetTypeInfo<TransformComponent>(), "Postion");
			CHECK(postion.Pointer == "/Postion");
			CHECK(postion.Message.find("did you mean 'Translation'?") != std::string::npos);
		}

		TEST_CASE("ComponentTypes: the synonyms are exactly those of section 3.1")
		{
			size_t synonymCount = 0;
			for (const ComponentDescriptor& descriptor : ComponentRegistry::GetAll())
			{
				for (const FieldInfo& field : descriptor.Type->GetFields())
				{
					for (const std::string& synonym : field.Synonyms)
					{
						CAPTURE(descriptor.Name);
						CAPTURE(synonym);
						const bool isListed = std::ranges::any_of(SynonymCases, [&](const SynonymCase& synonymCase) {
							return synonymCase.Component == descriptor.Name && synonymCase.Field == field.Name
								&& synonymCase.Synonym == synonym;
						});
						CHECK(isListed);
						synonymCount++;
					}
				}
			}
			CHECK(synonymCount == SynonymCases.size());
		}

		TEST_CASE("ComponentTypes: every string field documents the control-character rule")
		{
			// Core's schema states no string rule beyond lengths, so each string field's documentation, which is its
			// schema description, states the rule of Arch section 10.3 (docs/Decisions.md Q-m)
			size_t stringFieldCount = 0;
			for (const ComponentDescriptor& descriptor : ComponentRegistry::GetAll())
			{
				const JSON properties = GenerateJSONSchema(*descriptor.Type).value("properties", JSON::object());
				for (const FieldInfo& field : descriptor.Type->GetFields())
				{
					if (field.Kind != FieldKind::String && field.Kind != FieldKind::StringList)
						continue;
					CAPTURE(descriptor.Name);
					CAPTURE(field.Name);
					stringFieldCount++;
					CHECK(field.Documentation.find("control character") != std::string::npos);
					const JSON property = properties.value(field.Name, JSON::object());
					const std::string description = property.value("description", std::string());
					CHECK(description.find("control character") != std::string::npos);
				}
			}
			// UIText.Text, RigidBody.Layer and Tag.Tags
			CHECK(stringFieldCount == 3);
		}

		TEST_CASE("ComponentTypes: units and ranges follow section 3.2")
		{
			size_t matchedCount = 0;
			for (const ComponentDescriptor& descriptor : ComponentRegistry::GetAll())
			{
				for (const FieldInfo& field : descriptor.Type->GetFields())
				{
					CAPTURE(descriptor.Name);
					CAPTURE(field.Name);
					const auto found = std::ranges::find_if(RangeCases, [&](const RangeCase& rangeCase) {
						return rangeCase.Component == descriptor.Name && rangeCase.Field == field.Name;
					});
					if (found == RangeCases.end())
					{
						// Colors keep their channels in [0, 1] (section 3.3); nothing else has a range or units
						const bool isColor = field.Kind == FieldKind::Color3 || field.Kind == FieldKind::Color4;
						CHECK(field.Units.empty());
						CHECK(field.Minimum == (isColor ? std::optional<double>(0.0) : std::nullopt));
						CHECK(field.Maximum == (isColor ? std::optional<double>(1.0) : std::nullopt));
						CHECK_FALSE(field.MinimumExclusive);
						continue;
					}
					matchedCount++;
					CHECK(field.Units == found->Units);
					CHECK(field.Minimum == found->Minimum);
					CHECK(field.Maximum == found->Maximum);
					CHECK(field.MinimumExclusive == found->MinimumExclusive);
				}
			}
			CHECK(matchedCount == RangeCases.size());
		}
	}

}
