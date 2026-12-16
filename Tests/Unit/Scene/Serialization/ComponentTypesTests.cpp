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
		TEST_CASE("ComponentTypes: every data member is described exactly once" * OX_TEST_PENDING("3.4"))
		{
			CheckEveryComponentDescribedOnce(AllComponents{});
			// The registry holds one descriptor per component, in ordinal name order
			const std::span<const ComponentDescriptor> descriptors = ComponentRegistry::GetAll();
			CHECK(descriptors.size() == GetComponentCount(AllComponents{}));
			CHECK(std::ranges::is_sorted(descriptors, {}, &ComponentDescriptor::Name));
		}

		TEST_CASE("ComponentTypes: names follow Arch section 10.1" * OX_TEST_PENDING("3.4"))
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

		TEST_CASE("ComponentTypes: every synonym of section 3.1 suggests its field" * OX_TEST_PENDING("3.4"))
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
	}

}
