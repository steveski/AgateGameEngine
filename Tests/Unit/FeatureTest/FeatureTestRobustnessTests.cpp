#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/LogCapture.h"
#include "Unit/FeatureTest/FeatureTestProject.h"

#include <doctest/doctest.h>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The robustness cases of the Feature Test project's main scene (Arch Q2; Design/Scene.md §6.1, §15): 10,000 seeded
// mutations of FeatureTest.oxscene, split into five cases over consecutive ranges of iterations, each read strictly
// with the project's context, end either in a document error that names the source or in a scene that keeps its
// invariants and saves, and none asserts, aborts, throws or logs
namespace Onyx {

	namespace {

		// The mutated documents of the five cases together; never fewer (Scene.md §15)
		constexpr uint32_t MutationCount = 10'000;
		// Iteration i (1 to MutationCount) mutates with Random(BaseSeed + i - 1), a seed of i alone, so the seed that a
		// failure captures reproduces its document and each case's range runs on its own
		constexpr uint64_t BaseSeed = 1234;

		// The iterations of one case, 1-based and inclusive
		struct IterationRange
		{
			uint32_t First = 0;
			uint32_t Last = 0;
		};

		// The cases' consecutive, disjoint ranges, one per case in the order of the cases below. One case of all
		// 10,000 mutations takes about 23 s on linux-clang-debug, beyond the 10 s that a unit case may take, and a
		// quarter of them took up to 9.8 s in the parallel unit run, so each case runs a fifth.
		constexpr std::array<IterationRange, 5> IterationRanges = { IterationRange{ .First = 1, .Last = 2'000 },
			IterationRange{ .First = 2'001, .Last = 4'000 }, IterationRange{ .First = 4'001, .Last = 6'000 },
			IterationRange{ .First = 6'001, .Last = 8'000 }, IterationRange{ .First = 8'001, .Last = 10'000 } };

		// Whether IterationRanges runs iterations 1 to MutationCount, each exactly once
		consteval bool RunsEveryIterationOnce()
		{
			uint32_t next = 1;
			for (const IterationRange& range : IterationRanges)
			{
				if (range.First != next || range.Last < range.First)
					return false;
				next = range.Last + 1;
			}
			return next == MutationCount + 1;
		}
		static_assert(RunsEveryIterationOnce(), "The cases must run iterations 1 to MutationCount once each");

		// One code point more than the longest length limit of a scene string, the 256 code points of entity and scene
		// names (Scene.md §3.3, §6.1); UIText's Text has no limit. At most 514 bytes: no mutation adds more than that
		// or two empty colliders, so every mutated document stays far below twice the committed one.
		constexpr size_t OverlongCodePoints = 257;
		// The parent index of a root
		constexpr size_t NoParent = std::numeric_limits<size_t>::max();
		// A path that names no registered asset (the case checks that the registry has none at it)
		constexpr std::string_view UnregisteredPath = "Assets/Missing/Missing.oxmat";

		// One change of the committed scene per iteration. The root and entity kinds reach the reader's passes 1-4, the
		// component kinds pass 6 and the text kinds the parser in front of it (Scene.md §6.1); the kinds that change
		// any value or string land mostly in components, which hold most of the document's values.
		enum class MutationKind : uint8_t
		{
			RemoveKey = 0,      // An object member removed, anywhere below the root
			ReplaceType,        // A value replaced by a value of another JSON type
			ExtremeNumber,      // A number replaced by ±3.4e38, ±1e300, -0, 2^53, NaN or ±infinity, or made negative
			EmptyString,        // A string replaced by ""
			OverlongString,     // A string replaced by OverlongCodePoints code points
			MalformedString,    // A string replaced by text that the string, handle or path rule refuses
			DuplicateID,        // An entity's ID replaced by another entity's
			NullID,             // An entity's ID replaced by null or the all-zero UUID
			SelfParent,         // An entity's Parent replaced by its own ID
			UnknownParent,      // An entity's Parent replaced by an ID that no entity has
			ParentCycle,        // A root's Parent replaced by the ID of a descendant, which closes a cycle
			UnknownComponent,   // A component's name misspelled
			UnknownField,       // A field's name misspelled
			SecondCollider,     // A second collider added to an entity
			WrongEnumName,      // An enumerator replaced by a name that its enumeration lacks
			WrongFormatVersion, // FormatVersion 0, 2 or a huge value
			WrongType,          // Type replaced by another document type or a near miss
			WrongArrayLength,   // A fixed-length array (vector, color, axis locks) one element short or long, or empty
			AssetPath,          // An asset reference replaced by a path: its own, another type's or an unregistered one
			FlipBit,            // Text: one bit of one byte flipped
			InsertByte,         // Text: one byte inserted
			DeleteByte,         // Text: one byte deleted
			Truncate            // Text: the text cut short
		};

		// The kinds' names, index = value
		constexpr std::array<std::string_view, 23> MutationKindNames = { "RemoveKey", "ReplaceType", "ExtremeNumber",
			"EmptyString", "OverlongString", "MalformedString", "DuplicateID", "NullID", "SelfParent", "UnknownParent",
			"ParentCycle", "UnknownComponent", "UnknownField", "SecondCollider", "WrongEnumName", "WrongFormatVersion",
			"WrongType", "WrongArrayLength", "AssetPath", "FlipBit", "InsertByte", "DeleteByte", "Truncate" };
		static_assert(static_cast<size_t>(MutationKind::Truncate) + 1 == MutationKindNames.size(),
			"MutationKindNames names every MutationKind");

		std::string_view GetMutationKindName(MutationKind kind)
		{
			return MutationKindNames.at(static_cast<size_t>(kind));
		}

		// Whether kind edits the committed text rather than the parsed document
		constexpr bool IsTextKind(MutationKind kind)
		{
			return kind >= MutationKind::FlipBit;
		}

		// Whether the reads of kind's documents must fail in pass 6 at least once, at a pointer under an entity's
		// Components: the kinds that always change a component, and those that change any value or string, which lie
		// mostly in components. A removed component or field takes its default, so RemoveKey may never fail there.
		constexpr bool ReachesComponents(MutationKind kind)
		{
			switch (kind)
			{
				case MutationKind::ReplaceType:
				case MutationKind::ExtremeNumber:
				case MutationKind::EmptyString:
				case MutationKind::OverlongString:
				case MutationKind::MalformedString:
				case MutationKind::UnknownComponent:
				case MutationKind::UnknownField:
				case MutationKind::SecondCollider:
				case MutationKind::WrongEnumName:
				case MutationKind::WrongArrayLength:
				case MutationKind::AssetPath:
					return true;
				default:
					return false;
			}
		}

		// What one mutation changed, and what the read of its document must report
		struct Mutation
		{
			MutationKind Kind = MutationKind::RemoveKey;
			// The JSON Pointer of the changed member or value in the mutated document; empty for the text kinds
			std::string Target = {};
			// The read must fail with an error at this pointer or below it; empty when the document may still be valid
			std::string ExpectedPointer = {};
			// The code of the read's result, where the mutation decides it
			std::optional<ErrorCode> ExpectedCode = {};
			// The read must make the committed scene again, so that it saves as the committed bytes
			bool IsUnchanged = false;
		};

		// A component of one entity of the committed document
		struct ComponentTarget
		{
			std::string ComponentsPointer = {}; // "/Entities/7/Components"
			std::string Name = {};
		};

		// A field of one entity's component in the committed document
		struct FieldTarget
		{
			std::string ComponentPointer = {}; // "/Entities/7/Components/RigidBody"
			std::string Pointer = {};          // "/Entities/7/Components/RigidBody/BodyType"
			const TypeInfo* Type = nullptr;    // The component's
			const FieldInfo* Field = nullptr;
		};

		// An asset reference of the committed document: an AssetRef field or an element of an AssetRefList field
		struct AssetTarget
		{
			std::string Pointer = {};
			AssetType Type = AssetType::None; // The field's asset type; None accepts any
			std::string Path = {};            // The reference path of the asset that it names; empty for null
		};

		// A registered asset, by the path that a reference can name it with
		struct RegisteredAsset
		{
			std::string Path = {};
			AssetType Type = AssetType::None;
		};

		// The places of the committed document that the mutations change, found once by walking it in document order
		// (keys in byte order, elements in index order), and the names that misspellings and wrong enumerators avoid or
		// take, from the component registry and the project's asset registry; so one seed picks the same change on
		// every platform, and nothing is a fixed list that a later Feature Test change would leave behind
		struct MutationTargets
		{
			std::vector<std::string> Members = {}; // Every object member below the root
			std::vector<std::string> Values = {};  // Every value below the root
			std::vector<std::string> Numbers = {};
			std::vector<std::string> Strings = {};
			std::vector<std::string> IDs = {}; // Each entity's ID, in Entities order
			std::vector<size_t> Parents = {};  // Each entity's parent index, or NoParent
			std::vector<size_t> Children = {}; // The entities that have a parent
			std::vector<ComponentTarget> Components = {};
			std::vector<FieldTarget> Fields = {};
			std::vector<FieldTarget> Enums = {};  // The fields that hold an enumerator
			std::vector<FieldTarget> Arrays = {}; // The fields that hold a fixed-length array
			std::vector<AssetTarget> Assets = {};
			std::vector<std::string> EnumeratorNames = {}; // Every enumerator of every registered component
			std::vector<std::string> ColliderNames = {};   // The registered colliders, in name order
			std::vector<RegisteredAsset> RegisteredAssets = {};
		};

		// The outcomes of one kind's mutations
		struct KindCounts
		{
			uint32_t Occurred = 0;
			uint32_t ParseFailures = 0;     // Texts that no longer parse
			uint32_t ReadFailures = 0;      // Reads that failed
			uint32_t ComponentFailures = 0; // Failed reads with an error under /Entities/<i>/Components/
			uint32_t Scenes = 0;            // Reads that made a scene
		};

		// The value of result; an error fails the case with its text, so call it as a statement (rule S4)
		template<typename T>
		T RequireValue(Result<T> result)
		{
			if (!result.IsOk())
				FAIL(result.GetError().ToString());
			return std::move(result).GetValue();
		}

		size_t PickIndex(Random& random, size_t count)
		{
			return static_cast<size_t>(random.Integer(0, static_cast<int64_t>(count) - 1));
		}

		template<typename T>
		const T& PickElement(Random& random, const std::vector<T>& elements)
		{
			return elements[PickIndex(random, elements.size())];
		}

		// The value at pointer, which resolves in document: the targets were found in the committed document, which
		// every mutated document copies
		JSON& GetValueAt(JSON& document, const std::string& pointer)
		{
			return document[JSON::json_pointer(pointer)];
		}

		// "/Entities/7/ID"
		std::string GetEntityPointer(size_t index, std::string_view key)
		{
			return AppendJSONPointer(AppendJSONPointer("/Entities", index), key);
		}

		// "/Entities/<i>/Components/" when pointer lies below an object of one entity's Components, else ""
		std::string GetComponentsPrefix(std::string_view pointer)
		{
			constexpr std::string_view EntitiesPrefix = "/Entities/";
			constexpr std::string_view ComponentsKey = "/Components/";
			if (!pointer.starts_with(EntitiesPrefix))
				return {};
			size_t end = EntitiesPrefix.size();
			while (end < pointer.size() && pointer[end] >= '0' && pointer[end] <= '9')
				end++;
			if (end == EntitiesPrefix.size() || !pointer.substr(end).starts_with(ComponentsKey)
				|| pointer.size() == end + ComponentsKey.size())
			{
				return {};
			}
			return std::string(pointer.substr(0, end + ComponentsKey.size()));
		}

		// Whether pointer is expected or lies below it
		bool IsAtOrBelow(std::string_view pointer, std::string_view expected)
		{
			return pointer.starts_with(expected)
				&& (pointer.size() == expected.size() || pointer[expected.size()] == '/');
		}

		// Whether code is one that a document read fails with (Scene.md §6.1, §11): ParseError, NotFound for a path
		// that names no registered asset (docs/Decisions.md, 3.amend-5, Q-n) or VersionTooNew
		bool IsDocumentErrorCode(ErrorCode code)
		{
			return code == ErrorCode::ParseError || code == ErrorCode::NotFound || code == ErrorCode::VersionTooNew;
		}

		// Whether field holds an enumerator, also when wrapped in an Optional
		bool IsEnumField(const FieldInfo& field)
		{
			return field.Kind == FieldKind::Enum
				|| (field.Kind == FieldKind::Optional && field.OptionalKind == FieldKind::Enum);
		}

		// The element count of a field kind that is a fixed-length array (Core/Reflection.h); 0 for every other kind
		size_t GetFixedLength(FieldKind kind)
		{
			switch (kind)
			{
				case FieldKind::Vec2:
					return 2;
				case FieldKind::Vec3:
				case FieldKind::BVec3:
				case FieldKind::Color3:
					return 3;
				case FieldKind::Vec4:
				case FieldKind::Color4:
					return 4;
				default:
					return 0;
			}
		}

		// One line per error, the message of a failed check
		std::string DescribeErrors(std::span<const Error> errors)
		{
			std::string text;
			for (const Error& error : errors)
				text += error.ToString() + "\n";
			return text;
		}

		// One line per log entry, the message of a failed check
		std::string DescribeLogEntries(std::span<const LogEntry> entries)
		{
			std::string text;
			for (const LogEntry& entry : entries)
				text += fmt::format("logged: {}\n", entry.Message);
			return text;
		}

		// ---- The targets

		// Adds value's pointer (unless value is the root) and those of every value below it to targets' lists of
		// values, object members, numbers and strings
		void CollectValues(const JSON& value, const std::string& pointer, MutationTargets& targets)
		{
			if (!pointer.empty())
				targets.Values.push_back(pointer);
			if (value.is_number())
				targets.Numbers.push_back(pointer);
			else if (value.is_string())
				targets.Strings.push_back(pointer);
			else if (value.is_object())
			{
				for (const auto& [key, member] : value.get_ref<const JSON::object_t&>())
				{
					std::string memberPointer = AppendJSONPointer(pointer, key);
					targets.Members.push_back(memberPointer);
					CollectValues(member, memberPointer, targets);
				}
			}
			else if (value.is_array())
			{
				for (size_t index = 0; index < value.size(); index++)
					CollectValues(value[index], AppendJSONPointer(pointer, index), targets);
			}
		}

		// Adds the asset reference value at pointer, a value of field, to targets
		void AddAssetTarget(const JSON& value, std::string pointer, const FieldInfo& field,
			const AssetRegistry& registry, MutationTargets& targets)
		{
			AssetTarget target = { .Pointer = std::move(pointer),
				.Type = ParseAssetType(field.AssetType).value_or(AssetType::None) };
			if (value.is_string())
			{
				const std::optional<AssetHandle> handle = AssetHandle::Parse(value.get_ref<const std::string&>());
				if (handle.has_value())
					target.Path = registry.GetReferencePath(*handle);
			}
			targets.Assets.push_back(std::move(target));
		}

		// Adds the components of entity, the element at index of Entities, their fields, enumerators, fixed-length
		// arrays and asset references to targets. REQUIREs object components that the registry knows, so call it as a
		// statement (rule S4).
		void CollectComponentTargets(
			const JSON& entity, size_t index, const AssetRegistry& registry, MutationTargets& targets)
		{
			const auto components = entity.find("Components");
			if (components == entity.end())
				return;
			REQUIRE(components->is_object());
			const std::string componentsPointer = GetEntityPointer(index, "Components");
			for (const auto& [name, value] : components->get_ref<const JSON::object_t&>())
			{
				const ComponentDescriptor* descriptor = ComponentRegistry::Find(name);
				REQUIRE(descriptor != nullptr);
				REQUIRE(descriptor->Type != nullptr);
				REQUIRE(value.is_object());
				targets.Components.push_back({ .ComponentsPointer = componentsPointer, .Name = name });
				const std::string componentPointer = AppendJSONPointer(componentsPointer, name);
				for (const FieldInfo& field : descriptor->Type->GetFields())
				{
					const auto member = value.find(field.Name);
					if (member == value.end())
						continue;
					const FieldTarget target = { .ComponentPointer = componentPointer,
						.Pointer = AppendJSONPointer(componentPointer, field.Name),
						.Type = descriptor->Type,
						.Field = &field };
					targets.Fields.push_back(target);
					if (IsEnumField(field))
						targets.Enums.push_back(target);
					if (GetFixedLength(field.Kind) > 0 && member->is_array())
						targets.Arrays.push_back(target);
					if (field.Kind == FieldKind::AssetRef)
						AddAssetTarget(*member, target.Pointer, field, registry, targets);
					else if (field.Kind == FieldKind::AssetRefList && member->is_array())
					{
						for (size_t element = 0; element < member->size(); element++)
						{
							AddAssetTarget((*member)[element], AppendJSONPointer(target.Pointer, element), field,
								registry, targets);
						}
					}
				}
			}
		}

		// The targets of document, the committed scene, whose asset references registry resolves. REQUIREs the shape
		// that the case's clean read of document proved (an Entities array of objects with unique string IDs and
		// parents among them) and a target for every kind, so call it as a statement (rule S4).
		MutationTargets FindMutationTargets(const JSON& document, const AssetRegistry& registry)
		{
			MutationTargets targets;
			CollectValues(document, "", targets);

			const auto entities = document.find("Entities");
			REQUIRE(entities != document.end());
			REQUIRE(entities->is_array());
			std::map<std::string, size_t> indexByID; // Lookups only
			for (size_t index = 0; index < entities->size(); index++)
			{
				const JSON& entity = (*entities)[index];
				REQUIRE(entity.is_object());
				const auto id = entity.find("ID");
				REQUIRE(id != entity.end());
				REQUIRE(id->is_string());
				targets.IDs.push_back(id->get<std::string>());
				REQUIRE(indexByID.emplace(targets.IDs.back(), index).second);
			}
			for (size_t index = 0; index < entities->size(); index++)
			{
				const JSON& entity = (*entities)[index];
				size_t parentIndex = NoParent;
				const auto parent = entity.find("Parent");
				if (parent != entity.end() && parent->is_string())
				{
					const auto found = indexByID.find(parent->get<std::string>());
					REQUIRE(found != indexByID.end());
					parentIndex = found->second;
					targets.Children.push_back(index);
				}
				targets.Parents.push_back(parentIndex);
				CollectComponentTargets(entity, index, registry, targets);
			}

			for (const ComponentDescriptor& descriptor : ComponentRegistry::GetAll())
			{
				if (descriptor.IsCollider)
					targets.ColliderNames.emplace_back(descriptor.Name);
				for (const FieldInfo& field : descriptor.Type->GetFields())
				{
					if (IsEnumField(field))
						targets.EnumeratorNames.insert(
							targets.EnumeratorNames.end(), field.EnumNames.begin(), field.EnumNames.end());
				}
			}
			for (const AssetMetadata* record : registry.GetAll())
			{
				std::string path = registry.GetReferencePath(record->Handle);
				if (!path.empty())
					targets.RegisteredAssets.push_back({ .Path = std::move(path), .Type = record->Type });
			}
			REQUIRE_FALSE(registry.FindByPath(UnregisteredPath).IsValid());

			// Every kind finds something to change: two entities, a child, and components with fields, enumerators,
			// fixed-length arrays and asset references, as Scene.md §15's presence rule makes FeatureTest.oxscene hold
			REQUIRE(targets.IDs.size() >= 2);
			REQUIRE_FALSE(targets.Children.empty());
			REQUIRE_FALSE(targets.Numbers.empty());
			REQUIRE_FALSE(targets.Strings.empty());
			REQUIRE_FALSE(targets.Components.empty());
			REQUIRE_FALSE(targets.Fields.empty());
			REQUIRE_FALSE(targets.Enums.empty());
			REQUIRE_FALSE(targets.Arrays.empty());
			REQUIRE_FALSE(targets.Assets.empty());
			REQUIRE(targets.ColliderNames.size() >= 3);
			return targets;
		}

		// ---- The mutations of the parsed document

		// ASCII letter c in the other case; any other character as it is
		char FlipLetterCase(char c)
		{
			if (c >= 'a' && c <= 'z')
				return static_cast<char>(c - 'a' + 'A');
			if (c >= 'A' && c <= 'Z')
				return static_cast<char>(c - 'A' + 'a');
			return c;
		}

		std::string ToLowerASCII(std::string text)
		{
			for (char& c : text)
			{
				if (c >= 'A' && c <= 'Z')
					c = FlipLetterCase(c);
			}
			return text;
		}

		std::string ToUpperASCII(std::string text)
		{
			for (char& c : text)
			{
				if (c >= 'a' && c <= 'z')
					c = FlipLetterCase(c);
			}
			return text;
		}

		// name mistyped as people mistype names: one character dropped, two neighbours swapped, one letter in the
		// other case or one character doubled; an 'x' is appended while the result is name or isTaken(result)
		template<typename IsTaken>
		std::string MisspellName(const std::string& name, Random& random, IsTaken isTaken)
		{
			std::string misspelled = name;
			const size_t position = PickIndex(random, name.size());
			switch (random.Integer(0, 3))
			{
				case 0:
					if (name.size() > 1)
						misspelled.erase(position, 1);
					break;
				case 1:
					if (position + 1 < name.size())
						std::swap(misspelled[position], misspelled[position + 1]);
					break;
				case 2:
					misspelled[position] = FlipLetterCase(misspelled[position]);
					break;
				default:
					misspelled.insert(position, 1, name[position]);
					break;
			}
			while (misspelled == name || isTaken(misspelled))
				misspelled += 'x';
			return misspelled;
		}

		// An entity ID that no entity of the document has
		std::string MakeUnknownID(const MutationTargets& targets, Random& random)
		{
			while (true)
			{
				const UUID id(random.NextUInt64());
				std::string text = id.ToString();
				if (!id.IsNull() && std::ranges::find(targets.IDs, text) == targets.IDs.end())
					return text;
			}
		}

		// Removes one object member, anywhere below the root. Only an entity's ID and the root's Type and FormatVersion
		// are required; any other member takes its default when absent (Scene.md §6.1).
		void RemoveKey(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			mutation.Target = PickElement(random, targets.Members);
			const JSON::json_pointer member(mutation.Target);
			const std::string& key = member.back();
			const JSON::json_pointer parent = member.parent_pointer();
			const bool isEnvelope = parent.empty() && (key == "Type" || key == "FormatVersion");
			const bool isEntityID =
				key == "ID" && !parent.empty() && parent.parent_pointer().to_string() == "/Entities";
			GetValueAt(document, parent.to_string()).erase(key);
			if (isEnvelope || isEntityID)
			{
				mutation.ExpectedPointer = mutation.Target;
				mutation.ExpectedCode = ErrorCode::ParseError;
			}
		}

		// The JSON type of value as an index of MakeValueOfOtherType's values, the number types being one
		size_t GetJSONTypeIndex(const JSON& value)
		{
			switch (value.type())
			{
				case JSON::value_t::null:
					return 0;
				case JSON::value_t::boolean:
					return 1;
				case JSON::value_t::number_integer:
				case JSON::value_t::number_unsigned:
				case JSON::value_t::number_float:
					return 2;
				case JSON::value_t::string:
					return 3;
				case JSON::value_t::array:
					return 4;
				default:
					return 5;
			}
		}

		// A value of another JSON type than value's
		JSON MakeValueOfOtherType(const JSON& value, Random& random)
		{
			// One value of each JSON type, in GetJSONTypeIndex's order
			const std::array<JSON, 6> values = { JSON(), JSON(false), JSON(0.5), JSON("text"), JSON::array({ 1, 2, 3 }),
				JSON::object() };
			size_t index = PickIndex(random, values.size() - 1);
			if (index >= GetJSONTypeIndex(value))
				index++;
			return values.at(index);
		}

		// Replaces one value below the root by a value of another JSON type
		void ReplaceType(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			mutation.Target = PickElement(random, targets.Values);
			JSON& value = GetValueAt(document, mutation.Target);
			value = MakeValueOfOtherType(value, random);
		}

		// Replaces one number by an extreme or out-of-range value (Scene.md §3.2): ±3.4e38 near the float32 limit,
		// ±1e300, which no float32 holds, -0, 2^53, where doubles stop holding every integer, NaN and the infinities,
		// which no JSON text holds but a JSON value can, or the number made negative, as a size below zero
		void ReplaceWithExtremeNumber(
			JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			mutation.Target = PickElement(random, targets.Numbers);
			JSON& value = GetValueAt(document, mutation.Target);
			switch (random.Integer(0, 9))
			{
				case 0:
					value = 3.4e38;
					break;
				case 1:
					value = -3.4e38;
					break;
				case 2:
					value = 1.0e300;
					break;
				case 3:
					value = -1.0e300;
					break;
				case 4:
					value = -0.0;
					break;
				case 5:
					value = uint64_t{ 1 } << 53u;
					break;
				case 6:
					value = std::numeric_limits<double>::quiet_NaN();
					break;
				case 7:
					value = std::numeric_limits<double>::infinity();
					break;
				case 8:
					value = -std::numeric_limits<double>::infinity();
					break;
				default:
				{
					const auto number = value.get<double>();
					value = number > 0.0 ? -number : number - 1.0;
					break;
				}
			}
		}

		// Replaces one string by "", which is below the minimum length of names and tags and is no ID or reference
		void ReplaceWithEmptyString(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			mutation.Target = PickElement(random, targets.Strings);
			GetValueAt(document, mutation.Target) = "";
		}

		// Replaces one string by OverlongCodePoints code points: ASCII, or a two-byte code point, so that a limit that
		// counted bytes instead of code points would show
		void ReplaceWithOverlongString(
			JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			mutation.Target = PickElement(random, targets.Strings);
			const std::string_view codePoint = random.Integer(0, 1) == 0 ? "x" : "\xC3\xA9";
			std::string text;
			text.reserve(OverlongCodePoints * codePoint.size());
			for (size_t count = 0; count < OverlongCodePoints; count++)
				text += codePoint;
			GetValueAt(document, mutation.Target) = std::move(text);
		}

		// Replaces one string by text that a rule of the scene refuses where it applies (Scene.md §3.3; Assets.md
		// §2.4): ill-formed UTF-8 and an encoded surrogate in any string, a C0 or C1 control character in a name or
		// tag, uppercase hex in an ID or handle, a path that leaves Assets/ in an asset reference, and a word in place
		// of an ID or reference. Where no rule applies, as for a word in a name, the scene stays valid.
		void ReplaceWithMalformedString(
			JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			constexpr std::array<std::string_view, 7> Texts = { "\xFF\xFE", "\xED\xA0\x80", "Tab\there",
				"Next\xC2\x85Line", "0123456789ABCDEF", "Assets/../Escape.oxscene", "$Crate" };
			mutation.Target = PickElement(random, targets.Strings);
			GetValueAt(document, mutation.Target) = std::string(Texts.at(PickIndex(random, Texts.size())));
		}

		// Gives one entity another entity's ID: the later of the two fails at its ID (Scene.md §6.1, pass 3)
		void DuplicateID(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			const size_t entity = PickIndex(random, targets.IDs.size());
			size_t other = PickIndex(random, targets.IDs.size() - 1);
			if (other >= entity)
				other++;
			mutation.Target = GetEntityPointer(entity, "ID");
			GetValueAt(document, mutation.Target) = targets.IDs[other];
			mutation.ExpectedPointer = GetEntityPointer(std::max(entity, other), "ID");
			mutation.ExpectedCode = ErrorCode::ParseError;
		}

		// Gives one entity the ID null or the all-zero UUID, which names no entity (Scene.md §6.1, pass 3)
		void NullID(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			mutation.Target = GetEntityPointer(PickIndex(random, targets.IDs.size()), "ID");
			GetValueAt(document, mutation.Target) = random.Integer(0, 1) == 0 ? JSON() : JSON(UUID().ToString());
			mutation.ExpectedPointer = mutation.Target;
			mutation.ExpectedCode = ErrorCode::ParseError;
		}

		// Makes one entity its own parent, the shortest cycle (Scene.md §6.1, pass 4)
		void SelfParent(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			const size_t entity = PickIndex(random, targets.IDs.size());
			mutation.Target = GetEntityPointer(entity, "Parent");
			GetValueAt(document, mutation.Target) = targets.IDs[entity];
			mutation.ExpectedPointer = mutation.Target;
			mutation.ExpectedCode = ErrorCode::ParseError;
		}

		// Gives one entity a Parent that names no entity of the document (Scene.md §6.1, pass 4)
		void UnknownParent(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			mutation.Target = GetEntityPointer(PickIndex(random, targets.IDs.size()), "Parent");
			GetValueAt(document, mutation.Target) = MakeUnknownID(targets, random);
			mutation.ExpectedPointer = mutation.Target;
			mutation.ExpectedCode = ErrorCode::ParseError;
		}

		// Makes the root above a child the child's own child, which closes a cycle through the child and its
		// ancestors; it fails at its first member in file order (Scene.md §6.1, pass 4)
		void ParentCycle(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			const size_t child = PickElement(random, targets.Children);
			size_t root = child;
			size_t firstMember = child;
			while (targets.Parents[root] != NoParent)
			{
				root = targets.Parents[root];
				firstMember = std::min(firstMember, root);
			}
			mutation.Target = GetEntityPointer(root, "Parent");
			GetValueAt(document, mutation.Target) = targets.IDs[child];
			mutation.ExpectedPointer = GetEntityPointer(firstMember, "Parent");
			mutation.ExpectedCode = ErrorCode::ParseError;
		}

		// Misspells one component's name, which then names no registered component (Scene.md §6.1, pass 6)
		void UnknownComponent(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			const ComponentTarget& target = PickElement(random, targets.Components);
			JSON& components = GetValueAt(document, target.ComponentsPointer);
			const std::string misspelled = MisspellName(target.Name, random, [&components](const std::string& name) {
				return ComponentRegistry::Find(name) != nullptr || components.contains(name);
			});
			JSON value = std::move(components[target.Name]);
			components.erase(target.Name);
			components[misspelled] = std::move(value);
			mutation.Target = AppendJSONPointer(target.ComponentsPointer, misspelled);
			mutation.ExpectedPointer = mutation.Target;
			mutation.ExpectedCode = ErrorCode::ParseError;
		}

		// Misspells one field's name, which then names no field of its component (Scene.md §6.1, pass 6)
		void UnknownField(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			const FieldTarget& target = PickElement(random, targets.Fields);
			JSON& component = GetValueAt(document, target.ComponentPointer);
			const std::string misspelled =
				MisspellName(target.Field->Name, random, [&component, &target](const std::string& name) {
					return target.Type->FindField(name) != nullptr || component.contains(name);
				});
			JSON value = std::move(component[target.Field->Name]);
			component.erase(target.Field->Name);
			component[misspelled] = std::move(value);
			mutation.Target = AppendJSONPointer(target.ComponentPointer, misspelled);
			mutation.ExpectedPointer = mutation.Target;
			mutation.ExpectedCode = ErrorCode::ParseError;
		}

		// Adds colliders with their default values to one entity until it holds two: the read stores the first in name
		// order and fails at the other (Arch §10.4; Scene.md §6.1, pass 6)
		void SecondCollider(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			const std::string componentsPointer = GetEntityPointer(PickIndex(random, targets.IDs.size()), "Components");
			JSON& components = GetValueAt(document, componentsPointer);
			std::vector<std::string> held;
			for (const std::string& collider : targets.ColliderNames)
			{
				if (components.contains(collider))
					held.push_back(collider);
			}
			while (held.size() < 2)
			{
				const std::string& collider = PickElement(random, targets.ColliderNames);
				if (std::ranges::find(held, collider) != held.end())
					continue;
				components[collider] = JSON::object();
				held.push_back(collider);
				mutation.Target = AppendJSONPointer(componentsPointer, collider);
			}
			mutation.ExpectedPointer = AppendJSONPointer(componentsPointer, std::ranges::max(held));
			mutation.ExpectedCode = ErrorCode::ParseError;
		}

		// Replaces one enumerator by a name that its enumeration lacks: cut short, in lower or upper case, another
		// enumeration's enumerator or with a letter appended (Scene.md §6.1, pass 6; names are case-sensitive)
		void WrongEnumName(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			const FieldTarget& target = PickElement(random, targets.Enums);
			const std::vector<std::string>& names = target.Field->EnumNames;
			JSON& value = GetValueAt(document, target.Pointer);
			const std::string current = value.is_string() ? value.get<std::string>() : names.front();
			std::string wrong;
			switch (random.Integer(0, 4))
			{
				case 0:
					wrong = current.substr(0, current.size() - 1);
					break;
				case 1:
					wrong = ToLowerASCII(current);
					break;
				case 2:
					wrong = ToUpperASCII(current);
					break;
				case 3:
					wrong = PickElement(random, targets.EnumeratorNames);
					break;
				default:
					wrong = current + "s";
					break;
			}
			while (std::ranges::find(names, wrong) != names.end())
				wrong += 'x';
			value = std::move(wrong);
			mutation.Target = target.Pointer;
			mutation.ExpectedPointer = target.Pointer;
			mutation.ExpectedCode = ErrorCode::ParseError;
		}

		// Sets FormatVersion to 0, below the oldest version that this build reads (ParseError), or to 2 or a huge
		// value, above the current one (VersionTooNew; Scene.md §6.4)
		void WrongFormatVersion(JSON& document, const MutationTargets&, Random& random, Mutation& mutation)
		{
			mutation.Target = "/FormatVersion";
			JSON& version = GetValueAt(document, mutation.Target);
			switch (random.Integer(0, 3))
			{
				case 0:
					version = 0;
					break;
				case 1:
					version = SceneFormatVersion + 1;
					break;
				case 2:
					version = uint64_t{ 1 } << 32u;
					break;
				default:
					version = std::numeric_limits<uint64_t>::max();
					break;
			}
			mutation.ExpectedPointer = mutation.Target;
			mutation.ExpectedCode = version.get<uint64_t>() == 0 ? ErrorCode::ParseError : ErrorCode::VersionTooNew;
		}

		// Sets Type to another document type or a near miss of Scene, which fail at /Type. Prefab is the exception:
		// Deserialize reads Scene and Prefab documents alike, and a scene read as a prefab document is the same scene.
		void WrongType(JSON& document, const MutationTargets&, Random& random, Mutation& mutation)
		{
			constexpr std::array<std::string_view, 6> Types = { "Prefab", "Project", "scene", "Scenes", "Scene ", "" };
			const std::string_view type = Types.at(PickIndex(random, Types.size()));
			mutation.Target = "/Type";
			GetValueAt(document, mutation.Target) = std::string(type);
			if (type == "Prefab")
			{
				mutation.IsUnchanged = true;
				return;
			}
			mutation.ExpectedPointer = mutation.Target;
			mutation.ExpectedCode = ErrorCode::ParseError;
		}

		// Makes one fixed-length array one element short or long, or empty (Scene.md §6.1, pass 6)
		void WrongArrayLength(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			const FieldTarget& target = PickElement(random, targets.Arrays);
			JSON::array_t& elements = GetValueAt(document, target.Pointer).get_ref<JSON::array_t&>();
			switch (random.Integer(0, 2))
			{
				case 0:
					elements.pop_back();
					break;
				case 1:
				{
					JSON last = elements.back();
					elements.push_back(std::move(last));
					break;
				}
				default:
					elements.clear();
					break;
			}
			mutation.Target = target.Pointer;
			mutation.ExpectedPointer = target.Pointer;
			mutation.ExpectedCode = ErrorCode::ParseError;
		}

		// Replaces one asset reference by a path (Assets.md §2.4): its own asset's, which reads as the same handle, so
		// the scene is unchanged; a registered asset's of another type, a ParseError; or one that names no registered
		// asset, NotFound (Scene.md §6.1; docs/Decisions.md, 3.amend-5, Q-n). A reference that holds null, and one that
		// accepts any type, takes the unregistered path instead.
		void AssetPath(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			const AssetTarget& target = PickElement(random, targets.Assets);
			mutation.Target = target.Pointer;
			JSON& value = GetValueAt(document, target.Pointer);
			const int64_t variant = random.Integer(0, 2);
			if (variant == 0 && !target.Path.empty())
			{
				value = target.Path;
				mutation.IsUnchanged = true;
				return;
			}
			mutation.ExpectedPointer = target.Pointer;
			if (variant == 1 && target.Type != AssetType::None)
			{
				std::vector<const RegisteredAsset*> others;
				for (const RegisteredAsset& asset : targets.RegisteredAssets)
				{
					if (asset.Type != target.Type)
						others.push_back(&asset);
				}
				if (!others.empty())
				{
					value = PickElement(random, others)->Path;
					mutation.ExpectedCode = ErrorCode::ParseError;
					return;
				}
			}
			value = std::string(UnregisteredPath);
			mutation.ExpectedCode = ErrorCode::NotFound;
		}

		// Applies mutation.Kind, one of the kinds that change the parsed document, to document, a copy of the
		// committed scene, and records what changed and what the read must report in mutation
		void MutateDocument(JSON& document, const MutationTargets& targets, Random& random, Mutation& mutation)
		{
			using MutateFunction = void (*)(JSON&, const MutationTargets&, Random&, Mutation&);
			// Index = MutationKind value, for the kinds before the text kinds
			constexpr std::array<MutateFunction, static_cast<size_t>(MutationKind::FlipBit)> Mutations = { RemoveKey,
				ReplaceType, ReplaceWithExtremeNumber, ReplaceWithEmptyString, ReplaceWithOverlongString,
				ReplaceWithMalformedString, DuplicateID, NullID, SelfParent, UnknownParent, ParentCycle,
				UnknownComponent, UnknownField, SecondCollider, WrongEnumName, WrongFormatVersion, WrongType,
				WrongArrayLength, AssetPath };
			Mutations.at(static_cast<size_t>(mutation.Kind))(document, targets, random, mutation);
		}

		// ---- The mutations of the text

		// The bytes that an insertion adds: JSON's structural characters, a quote and a backslash, number characters, a
		// letter, whitespace, the C0 and DEL controls and bytes that are not UTF-8 on their own
		constexpr std::array<uint8_t, 20> InsertedBytes = { '{', '}', '[', ']', ',', ':', '"', '\\', '0', '7', '-', '.',
			'e', 'x', ' ', '\n', 0x00, 0x7F, 0x80, 0xFF };

		// Applies kind, a text kind, to text, the committed canonical text: one bit of one byte flipped, one byte
		// inserted or deleted, or the text cut short (empty included)
		void MutateText(std::string& text, MutationKind kind, Random& random)
		{
			switch (kind)
			{
				case MutationKind::FlipBit:
				{
					const size_t position = PickIndex(random, text.size());
					const auto bit = static_cast<uint8_t>(1u << static_cast<uint32_t>(random.Integer(0, 7)));
					text[position] = static_cast<char>(static_cast<uint8_t>(text[position]) ^ bit);
					break;
				}
				case MutationKind::InsertByte:
				{
					const auto position = static_cast<size_t>(random.Integer(0, static_cast<int64_t>(text.size())));
					text.insert(
						position, 1, static_cast<char>(InsertedBytes.at(PickIndex(random, InsertedBytes.size()))));
					break;
				}
				case MutationKind::DeleteByte:
					text.erase(PickIndex(random, text.size()), 1);
					break;
				default:
					text.resize(PickIndex(random, text.size()));
					break;
			}
		}

		// ---- The outcomes

		// A text that no longer parses fails with ParseJSON's ParseError, "<SourceName>:<line>:<column>: <reason>"
		void CheckParseFailure(const Error& error)
		{
			CHECK(error.Code == ErrorCode::ParseError);
			const bool namesSource = error.Message.starts_with(fmt::format("{}:", Testing::FeatureTestScenePath));
			CHECK_MESSAGE(namesSource, error.ToString());
		}

		// A failed read (Scene.md §6.1): no scene, the first of at most MaxErrors collected errors as the result, with
		// a document code and "(and N more)", every message named after the source; the error that the mutation
		// decides, at its pointer and with its code; and a mutation inside one entity's components fails only there
		void CheckReadFailure(const Error& failure, const ReadDiagnostics& diagnostics, const Mutation& mutation)
		{
			const std::vector<Error>& errors = diagnostics.Errors;
			const std::string_view sourceName = Testing::FeatureTestScenePath;
			CHECK(IsDocumentErrorCode(failure.Code));
			CHECK_MESSAGE(failure.Message.starts_with(sourceName), failure.ToString());
			CHECK_FALSE(errors.empty());
			CHECK(errors.size() <= ReadDiagnostics::MaxErrors);
			if (errors.empty())
				return;
			CHECK(failure.Code == errors.front().Code);
			CHECK(failure.Pointer == errors.front().Pointer);
			// The context was empty before the read, so it holds every error that the result counts
			const std::string expectedMessage = errors.size() == 1
				? errors.front().Message
				: fmt::format("{} (and {} more)", errors.front().Message, errors.size() - 1);
			CHECK(failure.Message == expectedMessage);
			const bool areNamed = std::ranges::all_of(errors, [sourceName](const Error& error) {
				return error.Message.starts_with(sourceName) && IsDocumentErrorCode(error.Code);
			});
			CHECK_MESSAGE(areNamed, DescribeErrors(errors));
			CHECK_FALSE(mutation.IsUnchanged);
			if (!mutation.ExpectedPointer.empty())
			{
				const bool isAtExpected = std::ranges::any_of(errors,
					[&mutation](const Error& error) { return IsAtOrBelow(error.Pointer, mutation.ExpectedPointer); });
				CHECK_MESSAGE(isAtExpected, DescribeErrors(errors));
			}
			if (mutation.ExpectedCode.has_value())
				CHECK(failure.Code == *mutation.ExpectedCode);
			const std::string componentsPrefix = GetComponentsPrefix(mutation.Target);
			if (!componentsPrefix.empty())
			{
				const bool areInComponents = std::ranges::all_of(errors,
					[&componentsPrefix](const Error& error) { return error.Pointer.starts_with(componentsPrefix); });
				CHECK_MESSAGE(areInComponents, DescribeErrors(errors));
			}
		}

		// A read that made a scene: the mutation allows one, the read collected no error, the scene keeps the
		// invariants of Scene.md §10, and Serialize then WriteJSON succeed, giving the committed bytes again where the
		// mutation changed nothing that a read keeps
		void CheckScene(const Scene& scene, const ReadDiagnostics& diagnostics, const Mutation& mutation,
			std::string_view committed)
		{
			CHECK_MESSAGE(mutation.ExpectedPointer.empty(), "the mutation must fail the read");
			CHECK_FALSE(mutation.ExpectedCode.has_value());
			CHECK_MESSAGE(diagnostics.Errors.empty(), DescribeErrors(diagnostics.Errors));
			std::string failure;
			const bool keepsInvariants = scene.CheckInvariants(failure);
			CHECK_MESSAGE(keepsInvariants, failure);
			const Result<std::string> saved = WriteJSON(SceneSerializer::Serialize(scene));
			CHECK_MESSAGE(saved.IsOk(), (saved.IsOk() ? std::string() : saved.GetError().ToString()));
			if (mutation.IsUnchanged && saved.IsOk())
			{
				const bool isCommitted = saved.GetValue() == committed;
				CHECK_MESSAGE(isCommitted, "the scene does not save as the committed bytes");
			}
		}

		// Nothing logged in capture's window: a read logs nothing apart from MigrateDocument's Info lines
		// (SceneSerializer.h), which the production tables, having no steps, never write; parsing, checking the
		// invariants and saving log nothing either
		void CheckNothingLogged(const Testing::LogCapture& capture)
		{
			const std::vector<LogEntry> entries = capture.GetEntries();
			CHECK_MESSAGE(entries.empty(), DescribeLogEntries(entries));
		}

		// ---- The run

		// Runs the iterations of range, one case's share of the 10,000 (Arch Q2, run under ASan and UBSan by the phase
		// gate), and checks that every kind occurred in it and every outcome with it. REQUIREs the clean read of the
		// committed scene and the targets, so call it as a statement (rule S4).
		void RunSeededMutations(const IterationRange& range)
		{
			// The committed scene, parsed once, reads cleanly with the context of the project, copied for a read-only
			// scan, so every failure below comes from a mutation
			const Testing::FeatureTestProject project;
			const std::string committed = Testing::ReadFeatureTestFile(Testing::FeatureTestScenePath);
			const JSON original =
				RequireValue(ParseJSON(committed, { .SourceName = std::string(Testing::FeatureTestScenePath) }));
			const SceneReadContext baseContext = project.MakeReadContext(Testing::FeatureTestScenePath);
			{
				SceneReadContext context = baseContext;
				const Result<Scope<Scene>> scene = SceneSerializer::Deserialize(original, context);
				REQUIRE_MESSAGE(scene.IsOk(), DescribeErrors(context.Diagnostics.Errors));
				REQUIRE(context.Diagnostics.Warnings.empty());
			}
			const MutationTargets targets = FindMutationTargets(original, project.GetRegistry());

			std::array<KindCounts, MutationKindNames.size()> counts = {};
			uint32_t notFoundCount = 0;
			uint32_t versionTooNewCount = 0;
			for (uint32_t iteration = range.First; iteration <= range.Last; iteration++)
			{
				const uint64_t seed = BaseSeed + iteration - 1;
				CAPTURE(iteration);
				CAPTURE(seed);
				Random random(seed);
				Mutation mutation;
				mutation.Kind = static_cast<MutationKind>(PickIndex(random, MutationKindNames.size()));
				const std::string_view kind = GetMutationKindName(mutation.Kind);
				CAPTURE(kind);
				CAPTURE(mutation.Target);
				KindCounts& kindCounts = counts.at(static_cast<size_t>(mutation.Kind));
				kindCounts.Occurred++;

				// One capture per document, so the log ring's 10,000 entries never evict an entry that a capture has to
				// judge; and a fresh copy of the context, whose diagnostics each read appends to
				const Testing::LogCapture capture;
				SceneReadContext context = baseContext;
				JSON document;
				if (IsTextKind(mutation.Kind))
				{
					std::string text = committed;
					MutateText(text, mutation.Kind, random);
					Result<JSON> parsed = ParseJSON(text, { .SourceName = std::string(Testing::FeatureTestScenePath) });
					if (!parsed.IsOk())
					{
						CheckParseFailure(parsed.GetError());
						CheckNothingLogged(capture);
						kindCounts.ParseFailures++;
						continue;
					}
					document = std::move(parsed).GetValue();
				}
				else
				{
					document = original;
					MutateDocument(document, targets, random, mutation);
				}

				const Result<Scope<Scene>> scene = SceneSerializer::Deserialize(document, context);
				if (scene.IsOk())
				{
					CheckScene(*scene.GetValue(), context.Diagnostics, mutation, committed);
					kindCounts.Scenes++;
				}
				else
				{
					CheckReadFailure(scene.GetError(), context.Diagnostics, mutation);
					kindCounts.ReadFailures++;
					const bool isInComponents = std::ranges::any_of(context.Diagnostics.Errors,
						[](const Error& error) { return !GetComponentsPrefix(error.Pointer).empty(); });
					if (isInComponents)
						kindCounts.ComponentFailures++;
					if (scene.GetError().Code == ErrorCode::NotFound)
						notFoundCount++;
					else if (scene.GetError().Code == ErrorCode::VersionTooNew)
						versionTooNewCount++;
				}
				CheckNothingLogged(capture);
			}

			// The proof that the reads went past the document's structure: every kind ran, every outcome occurred, and
			// the kinds that change components failed in pass 6 at pointers under /Entities/<i>/Components/
			uint32_t parseFailureCount = 0;
			uint32_t sceneCount = 0;
			for (size_t index = 0; index < counts.size(); index++)
			{
				const auto mutationKind = static_cast<MutationKind>(index);
				const KindCounts& kindCounts = counts.at(index);
				const std::string_view kind = GetMutationKindName(mutationKind);
				CAPTURE(kind);
				CAPTURE(kindCounts.Occurred);
				CAPTURE(kindCounts.ParseFailures);
				CAPTURE(kindCounts.ReadFailures);
				CAPTURE(kindCounts.ComponentFailures);
				CAPTURE(kindCounts.Scenes);
				CHECK(kindCounts.Occurred > 0);
				CHECK(kindCounts.ParseFailures + kindCounts.ReadFailures + kindCounts.Scenes == kindCounts.Occurred);
				if (ReachesComponents(mutationKind))
					CHECK(kindCounts.ComponentFailures > 0);
				parseFailureCount += kindCounts.ParseFailures;
				sceneCount += kindCounts.Scenes;
			}
			CHECK(parseFailureCount > 0);
			CHECK(notFoundCount > 0);
			CHECK(versionTooNewCount > 0);
			CHECK(sceneCount > 0);
		}

	}

	TEST_SUITE("Scene")
	{
		// The five cases run IterationRanges in order, all 10,000 mutations together; each stands alone
		TEST_CASE("Robustness: seeded mutations 1 to 2,000 of FeatureTest.oxscene fail without crashing")
		{
			RunSeededMutations(IterationRanges[0]);
		}

		TEST_CASE("Robustness: seeded mutations 2,001 to 4,000 of FeatureTest.oxscene fail without crashing")
		{
			RunSeededMutations(IterationRanges[1]);
		}

		TEST_CASE("Robustness: seeded mutations 4,001 to 6,000 of FeatureTest.oxscene fail without crashing")
		{
			RunSeededMutations(IterationRanges[2]);
		}

		TEST_CASE("Robustness: seeded mutations 6,001 to 8,000 of FeatureTest.oxscene fail without crashing")
		{
			RunSeededMutations(IterationRanges[3]);
		}

		TEST_CASE("Robustness: seeded mutations 8,001 to 10,000 of FeatureTest.oxscene fail without crashing")
		{
			RunSeededMutations(IterationRanges[4]);
		}
	}

}
