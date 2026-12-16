#include "oxpch.h"

#include "Onyx/Scene/Internal/Serialization/SceneDocumentReader.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/JSONReader.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Internal/Core/SceneStringRule.h"
#include "Onyx/Scene/SceneMigrations.h"
#include "Onyx/Scene/SceneSerializer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The passes of Design/Scene.md §6.1 over one document. Every message names its field the way Core's readers do
// ("Entity.ID must be ..."), every pointer is an RFC 6901 pointer into the migrated document, and every content error
// carries the context's code (Arch D33). A large scene has many entities and few errors, so the per-entity work
// builds no pointer or message unless it reports something.
namespace Onyx::Utils {

	namespace {

		// The name of a document without a Name, and of an entity without one (NameComponent's default)
		constexpr std::string_view DefaultSceneName = "Untitled";
		constexpr std::string_view DefaultEntityName = "Entity";

		// What MigrateDocument's messages call a document whose context names no source
		constexpr std::string_view UnnamedSource = "The document";

		// The keys of an element of Entities, in key order
		constexpr std::array<std::string_view, 5> EntityKeys = { "Active", "Components", "ID", "Name", "Parent" };

		// The most entities or pointers that one hint lists
		constexpr size_t MaxListedItems = 8;

		// What the text of a message quotes as it is: input that passes this rule; other input is escaped
		constexpr SceneStringRule QuotableText = { .MaximumLength = 64 };

		constexpr std::string_view EntityHint =
			"Each element of Entities is an object with the keys Active, Components, ID, Name and Parent";
		constexpr std::string_view ComponentsHint =
			"Components maps component names to objects of their fields, such as {\"Transform\": {\"Translation\": "
			"[0, 1, 0]}}";
		constexpr std::string_view IDHint =
			"An entity ID is 16 lowercase hex digits, not all zeros, and unique in its document";
		constexpr std::string_view ParentHint =
			"Parent is null for a root, or the ID of another entity of the document";
		constexpr std::string_view NameHint =
			"A scene or prefab name is 1 to 256 Unicode code points of UTF-8 without control characters "
			"(U+0000-U+001F, U+007F-U+009F)";

		// "null", "a boolean", "an integer", "a number", "a string", "an array" or "an object", as Core's readers say
		std::string_view DescribeJSONType(const JSON& value)
		{
			switch (value.type())
			{
				case JSON::value_t::null:
					return "null";
				case JSON::value_t::boolean:
					return "a boolean";
				case JSON::value_t::number_integer:
				case JSON::value_t::number_unsigned:
					return "an integer";
				case JSON::value_t::number_float:
					return "a number";
				case JSON::value_t::string:
					return "a string";
				case JSON::value_t::array:
					return "an array";
				case JSON::value_t::object:
					return "an object";
				case JSON::value_t::binary:
					return "binary data";
				case JSON::value_t::discarded:
				default:
					return "a discarded value";
			}
		}

		// Input text for a message: in single quotes when it is short, well-formed UTF-8 without control characters,
		// else escaped by fmt's debug form, so a message never copies ill-formed bytes, which the canonical writer
		// refuses
		std::string QuoteInput(std::string_view text)
		{
			if (ValidateSceneString(text, QuotableText, {}, ErrorCode::InvalidArgument).IsOk())
				return fmt::format("'{}'", text);
			constexpr size_t MaxEscapedBytes = 64;
			if (text.size() <= MaxEscapedBytes)
				return fmt::format("{:?}", text);
			return fmt::format("{:?}...", text.substr(0, MaxEscapedBytes));
		}

		// "a, b and c"
		std::string JoinNames(std::span<const std::string> names)
		{
			std::string joined;
			for (size_t index = 0; index < names.size(); index++)
			{
				if (index > 0)
					joined += index + 1 == names.size() ? " and " : ", ";
				joined += names[index];
			}
			return joined;
		}

		// "/Entities/7"
		std::string GetEntityPointer(size_t index)
		{
			return AppendJSONPointer("/Entities", index);
		}

		// "/Entities/7/ID"
		std::string GetEntityPointer(size_t index, std::string_view key)
		{
			return AppendJSONPointer(GetEntityPointer(index), key);
		}

		// "'Crate' (0a9b8c7d6e5f4a3b)"; an entity's name always passes the string rule
		std::string DescribeEntity(Entity entity)
		{
			return fmt::format("'{}' ({})", entity.GetName(), entity.GetUUID().ToString());
		}

		// Whether document is an object whose Type is migrations.Type and whose FormatVersion is the integer
		// migrations.CurrentVersion: MigrateDocument would check it, run no step and return it unchanged
		bool IsCurrentDocument(const JSON& document, const DocumentMigrations& migrations)
		{
			if (!document.is_object())
				return false;
			const JSON::object_t& object = document.get_ref<const JSON::object_t&>();
			const auto type = object.find("Type");
			const auto version = object.find("FormatVersion");
			if (type == object.end() || version == object.end())
				return false;
			return type->second.is_string() && type->second.get_ref<const std::string&>() == migrations.Type
				&& version->second.is_number_integer()
				&& version->second.get<int64_t>() == static_cast<int64_t>(migrations.CurrentVersion);
		}

		// "Entity has no field 'Componets'; did you mean 'Components'?", as Core's JSONObjectReader words it
		Error MakeUnknownEntityKeyError(const std::string& key, size_t index, ErrorCode code)
		{
			std::string message = fmt::format("Entity has no field {}", QuoteInput(key));
			if (const std::optional<std::string_view> closest = FindClosestName(key, EntityKeys); closest.has_value())
				message += fmt::format("; did you mean '{}'?", *closest);
			return Error{ .Code = code,
				.Message = std::move(message),
				.Pointer = GetEntityPointer(index, key),
				.Hint = "An entity has the keys Active, Components, ID, Name and Parent" };
		}

		// "Entity.Active must be true or false, not a string", as Core's JSONObjectReader words it
		Error MakeEntityTypeError(std::string_view key, std::string_view expected, const JSON& value, size_t index,
			ErrorCode code, std::string_view hint = {})
		{
			return Error{ .Code = code,
				.Message = fmt::format("Entity.{} must be {}, not {}", key, expected, DescribeJSONType(value)),
				.Pointer = GetEntityPointer(index, key),
				.Hint = std::string(hint) };
		}

		// "There is no component 'PointLigth'; did you mean 'PointLight'?", worded as ComponentRegistry's patches
		// word it, with the suggestion within Core.md C8's distance of 2 (FindClosestName)
		Error MakeUnknownComponentError(std::string_view name, std::string pointer, ErrorCode code)
		{
			std::vector<std::string_view> names;
			std::vector<std::string> listed;
			for (const ComponentDescriptor& descriptor : ComponentRegistry::GetAll())
			{
				names.push_back(descriptor.Name);
				listed.emplace_back(descriptor.Name);
			}
			std::string message = fmt::format("There is no component {}", QuoteInput(name));
			if (const std::optional<std::string_view> closest = FindClosestName(name, names); closest.has_value())
				message += fmt::format("; did you mean '{}'?", *closest);
			return Error{ .Code = code,
				.Message = std::move(message),
				.Pointer = std::move(pointer),
				.Hint = fmt::format("The components are {}", JoinNames(listed)) };
		}

		// The ID of the element at index from its ID value, which may be absent (Scene.md §6.1): required, 16
		// lowercase hex digits and not all zeros
		Result<UUID> ReadEntityID(const JSON* value, size_t index, ErrorCode code)
		{
			if (value == nullptr)
			{
				return Error{ .Code = code,
					.Message = "Entity needs 'ID'",
					.Pointer = GetEntityPointer(index, "ID"),
					.Hint = std::string(IDHint) };
			}
			std::string actual;
			if (value->is_string())
			{
				const std::string& text = value->get_ref<const std::string&>();
				if (const std::optional<UUID> id = UUID::Parse(text); id.has_value())
					return *id;
				if (text == UUID().ToString())
				{
					return Error{ .Code = code,
						.Message = "Entity.ID is all zeros, the null UUID, which names no entity",
						.Pointer = GetEntityPointer(index, "ID"),
						.Hint = std::string(IDHint) };
				}
				actual = QuoteInput(text);
			}
			else
				actual = DescribeJSONType(*value);
			return Error{ .Code = code,
				.Message = fmt::format("Entity.ID must be 16 lowercase hex digits, not {}", actual),
				.Pointer = GetEntityPointer(index, "ID"),
				.Hint = std::string(IDHint) };
		}

		// The parent's ID from the Parent value of the element at index, which may be absent: null (or absent) for a
		// root, else an ID
		Result<UUID> ReadParentID(const JSON* value, size_t index, ErrorCode code)
		{
			if (value == nullptr || value->is_null())
				return UUID();
			std::string actual;
			if (value->is_string())
			{
				const std::string& text = value->get_ref<const std::string&>();
				if (const std::optional<UUID> id = UUID::Parse(text); id.has_value())
					return *id;
				actual = QuoteInput(text);
			}
			else
				actual = DescribeJSONType(*value);
			return Error{ .Code = code,
				.Message = fmt::format(
					"Entity.Parent must be null or an entity ID (16 lowercase hex digits, not all zeros), not {}",
					actual),
				.Pointer = GetEntityPointer(index, "Parent"),
				.Hint = std::string(ParentHint) };
		}

		// Whether entity is a Primary camera, the role that the game camera is chosen from (Scene.md §5.2)
		bool IsPrimaryCamera(Entity entity)
		{
			const CameraComponent* camera = entity.TryGetComponent<CameraComponent>();
			return camera != nullptr && camera->Primary;
		}

	}

	Result<Scope<Scene>> SceneDocumentReader::Read(const JSON& document, SceneReadContext& context, DocumentKind kind)
	{
		// The read's own context: the caller's inputs, with diagnostics that hold this read's alone
		SceneReadContext readContext = context;
		readContext.Diagnostics = {};
		Scope<Scene> scene = SceneDocumentReader(readContext, kind).ReadDocument(document);

		const std::vector<Error>& errors = readContext.Diagnostics.Errors;
		for (const Error& error : errors)
		{
			if (context.Diagnostics.Errors.size() >= ReadDiagnostics::MaxErrors)
				break;
			context.Diagnostics.Errors.push_back(error);
		}
		for (Error& warning : readContext.Diagnostics.Warnings)
			context.Diagnostics.Warnings.push_back(std::move(warning));

		if (errors.empty())
		{
			OX_CORE_ASSERT(scene != nullptr, "A read without errors makes a scene");
			return scene;
		}
		// Pass 8: no scene survives an error, and the result is the first error with the count of the others
		Error failure = errors.front();
		if (errors.size() > 1)
			failure.Message += fmt::format(" (and {} more)", errors.size() - 1);
		return failure;
	}

	SceneDocumentReader::SceneDocumentReader(SceneReadContext& context, DocumentKind kind)
		: m_Context(context), m_Kind(kind), m_SceneName(DefaultSceneName)
	{}

	Scope<Scene> SceneDocumentReader::ReadDocument(const JSON& document)
	{
		// The records point into the document read, which lives until the passes end
		const JSON* read = Migrate(document);
		if (read == nullptr)
			return nullptr;
		if (const JSON* entities = ReadRoot(*read); entities != nullptr)
		{
			m_Records.reserve(entities->size());
			for (size_t index = 0; index < entities->size() && !IsFull(); index++)
				ReadEntity((*entities)[index], index);
		}
		CheckUniqueIDs();
		ResolveParents();
		CheckParentCycles();
		// Only a clean structure tells the roots apart: an invalid Parent reads as a root, a repeated ID as no entity
		if (m_Kind == DocumentKind::Prefab && !HasErrors())
			CheckPrefabRoot();
		if (IsFull())
			return nullptr;

		// The entities exist even after an error, so that their components still report theirs; the scene is then
		// dropped
		Scope<Scene> scene = CreateScene();
		ReadComponents();
		if (HasErrors())
			return nullptr;
		scene->UpdateWorldTransforms();
		AddUniquenessWarnings(*scene);
		return scene;
	}

	const JSON* SceneDocumentReader::Migrate(const JSON& document)
	{
		const DocumentMigrations* migrations = m_Context.Migrations;
		if (m_Kind == DocumentKind::Prefab)
		{
			// Only a Prefab document makes a prefab: MigrateDocument reports any other Type at /Type
			OX_CORE_ASSERT(migrations == nullptr || migrations->Type == GetPrefabMigrations().Type,
				"A prefab read takes a Prefab migration table, not a '{}' one", migrations->Type);
			if (migrations == nullptr)
				migrations = &GetPrefabMigrations();
		}
		else if (migrations == nullptr)
		{
			// The Type selects the production table; MigrateDocument reports any Type other than the table's
			bool isPrefab = false;
			if (document.is_object())
			{
				const JSON::object_t& object = document.get_ref<const JSON::object_t&>();
				const auto type = object.find("Type");
				isPrefab = type != object.end() && type->second.is_string()
					&& type->second.get_ref<const std::string&>() == GetPrefabMigrations().Type;
			}
			migrations = isPrefab ? &GetPrefabMigrations() : &GetSceneMigrations();
		}
		m_TypeName = migrations->Type;

		// MigrateDocument takes its document by value, and it would return a current one unchanged: such a document,
		// every document that Onyx writes, is read in place rather than copied, which would double a large scene's
		// memory for nothing
		if (IsCurrentDocument(document, *migrations))
			return &document;

		const std::string_view sourceName =
			m_Context.SourceName.empty() ? UnnamedSource : std::string_view(m_Context.SourceName);
		Result<JSON> migrated = MigrateDocument(document, *migrations, sourceName);
		if (migrated.IsOk())
		{
			m_MigratedDocument = std::move(migrated).GetValue();
			return &m_MigratedDocument;
		}

		// MigrateDocument's messages name the source already, so the error joins the diagnostics as it is, its
		// content code made the context's (Scene.md §4); VersionTooNew stays
		Error error = migrated.GetError();
		if (error.Code == ErrorCode::ParseError)
			error.Code = m_Context.Code;
		m_Context.Diagnostics.Errors.push_back(std::move(error));
		return nullptr;
	}

	const JSON* SceneDocumentReader::ReadRoot(const JSON& root)
	{
		const ErrorCode code = m_Context.Code;
		m_HasName = root.is_object() && root.contains("Name");
		JSONObjectReader reader(root, {}, m_TypeName, code);
		// MigrateDocument checked the envelope
		static_cast<void>(reader.Take("FormatVersion"));
		static_cast<void>(reader.Take("Type"));

		std::vector<Error> errors;
		std::string name(DefaultSceneName);
		const std::string nameSubject = fmt::format("{}.Name", m_TypeName);
		const SceneStringRule nameRule = {
			.Subject = nameSubject, .Hint = NameHint, .MinimumLength = 1, .MaximumLength = 256
		};
		if (const Result<void> read = reader.Read("Name", name); !read.IsOk())
			errors.push_back(read.GetError());
		else if (const Result<void> valid = ValidateSceneString(name, nameRule, "/Name", code); !valid.IsOk())
			errors.push_back(valid.GetError());
		else
			m_SceneName = std::move(name);

		const JSON* entities = reader.Take("Entities");
		if (entities != nullptr && !entities->is_array())
		{
			errors.push_back(Error{ .Code = code,
				.Message = fmt::format("{}.Entities must be an array, not {}", m_TypeName, DescribeJSONType(*entities)),
				.Pointer = "/Entities",
				.Hint = std::string(EntityHint) });
			entities = nullptr;
		}
		else if (entities != nullptr && entities->size() > Scene::MaxEntities)
		{
			errors.push_back(Error{ .Code = code,
				.Message = fmt::format("{}.Entities has {} entities; a scene holds at most {} (Scene::MaxEntities)",
					m_TypeName, entities->size(), Scene::MaxEntities),
				.Pointer = "/Entities",
				.Hint = "Split the content into several scenes or prefabs" });
			entities = nullptr;
		}

		// Unknown keys first, as Core's readers report them: a misspelled key is the likeliest mistake
		if (const Result<void> finished = reader.Finish(); !finished.IsOk())
		{
			Error error = finished.GetError();
			error.Hint = fmt::format("A {} document has the keys Entities, FormatVersion, Name and Type", m_TypeName);
			AddError(std::move(error));
		}
		for (Error& error : errors)
			AddError(std::move(error));
		return entities;
	}

	void SceneDocumentReader::ReadEntity(const JSON& value, size_t index)
	{
		EntityRecord& record = m_Records.emplace_back();
		record.Name = DefaultEntityName;
		const ErrorCode code = m_Context.Code;
		if (!value.is_object())
		{
			AddError(Error{ .Code = code,
				.Message = fmt::format("Entity must be an object, not {}", DescribeJSONType(value)),
				.Pointer = GetEntityPointer(index),
				.Hint = std::string(EntityHint) });
			return;
		}

		// One pass over the keys in key order, remembering the first unknown one
		const JSON* active = nullptr;
		const JSON* components = nullptr;
		const JSON* id = nullptr;
		const JSON* name = nullptr;
		const JSON* parent = nullptr;
		const std::string* unknownKey = nullptr;
		for (const auto& [key, member] : value.get_ref<const JSON::object_t&>())
		{
			if (key == "Active")
				active = &member;
			else if (key == "Components")
				components = &member;
			else if (key == "ID")
				id = &member;
			else if (key == "Name")
				name = &member;
			else if (key == "Parent")
				parent = &member;
			else if (unknownKey == nullptr)
				unknownKey = &key;
		}

		// The unknown key first, as Core's readers report it: a misspelled key is the likeliest mistake. Then the
		// fields in key order.
		if (unknownKey != nullptr)
			AddError(MakeUnknownEntityKeyError(*unknownKey, index, code));
		if (active != nullptr)
		{
			if (active->is_boolean())
				record.Active = active->get<bool>();
			else
				AddError(MakeEntityTypeError("Active", "true or false", *active, index, code));
		}
		if (components != nullptr)
		{
			if (components->is_object())
				record.Components = components;
			else
				AddError(MakeEntityTypeError("Components", "an object", *components, index, code, ComponentsHint));
		}
		if (const Result<UUID> read = ReadEntityID(id, index, code); read.IsOk())
			record.ID = read.GetValue();
		else
			AddError(read.GetError());
		if (name != nullptr && !name->is_string())
			AddError(MakeEntityTypeError("Name", "a string", *name, index, code));
		else if (name != nullptr)
		{
			const std::string& text = name->get_ref<const std::string&>();
			if (const Result<void> valid = Scene::ValidateEntityName(text, {}, code); valid.IsOk())
				record.Name = text;
			else
			{
				Error error = valid.GetError();
				error.Pointer = GetEntityPointer(index, "Name");
				AddError(std::move(error));
			}
		}
		if (const Result<UUID> read = ReadParentID(parent, index, code); read.IsOk())
			record.Parent = read.GetValue();
		else
			AddError(read.GetError());
	}

	void SceneDocumentReader::CheckUniqueIDs()
	{
		m_IndexByID.reserve(m_Records.size());
		for (size_t index = 0; index < m_Records.size() && !IsFull(); index++)
		{
			EntityRecord& record = m_Records[index];
			if (record.ID.IsNull())
				continue;
			const auto [first, isNew] = m_IndexByID.try_emplace(record.ID, index);
			if (isNew)
				continue;
			// The repeated ID fails at its own pointer and the element is not created; references mean the first
			AddError(Error{ .Code = m_Context.Code,
				.Message = fmt::format("Entity.ID {} repeats the ID of an earlier entity", record.ID.ToString()),
				.Pointer = GetEntityPointer(index, "ID"),
				.Hint = fmt::format("The entity at {} has this ID; an ID is unique in its document",
					GetEntityPointer(first->second)) });
			record.ID = UUID();
		}
	}

	void SceneDocumentReader::ResolveParents()
	{
		for (size_t index = 0; index < m_Records.size() && !IsFull(); index++)
		{
			EntityRecord& record = m_Records[index];
			if (record.Parent.IsNull())
				continue;
			if (const auto parent = m_IndexByID.find(record.Parent); parent != m_IndexByID.end())
			{
				record.ParentIndex = parent->second;
				continue;
			}
			AddError(Error{ .Code = m_Context.Code,
				.Message =
					fmt::format("Entity.Parent {} names no entity of the {}", record.Parent.ToString(), m_TypeName),
				.Pointer = GetEntityPointer(index, "Parent"),
				.Hint = std::string(ParentHint) });
		}
	}

	void SceneDocumentReader::CheckParentCycles()
	{
		// Each entity names at most one parent, so the links form a functional graph: one walk up from each entity in
		// file order, which stops at a root, a dangling link or an entity that an earlier walk visited, meets each
		// entity once and finds each cycle once, in O(n)
		enum class WalkState : uint8_t
		{
			Unvisited = 0,
			OnWalk,
			Done
		};
		std::vector<WalkState> states(m_Records.size(), WalkState::Unvisited);
		std::vector<size_t> walk;
		for (size_t start = 0; start < m_Records.size() && !IsFull(); start++)
		{
			walk.clear();
			size_t current = start;
			while (current != NoIndex && states[current] == WalkState::Unvisited)
			{
				states[current] = WalkState::OnWalk;
				walk.push_back(current);
				current = m_Records[current].ParentIndex;
			}
			// The walk closed a cycle only if it ended on an entity of its own: one that is still OnWalk
			const bool isCycle = current != NoIndex && states[current] == WalkState::OnWalk;
			for (const size_t visited : walk)
				states[visited] = WalkState::Done;
			if (!isCycle)
				continue;

			// The cycle fails at its first member in file order
			const auto closing = std::ranges::find(walk, current);
			const std::span<const size_t> cycle(closing, walk.end());
			const auto firstMember = std::ranges::min_element(cycle);
			const size_t first = *firstMember;
			std::vector<std::string> members;
			const auto memberOffset = static_cast<size_t>(firstMember - cycle.begin());
			for (size_t listed = 0; listed < cycle.size() && listed < MaxListedItems; listed++)
				members.push_back(GetEntityPointer(cycle[(memberOffset + listed) % cycle.size()]));
			if (cycle.size() > MaxListedItems)
				members.push_back(fmt::format("{} more", cycle.size() - MaxListedItems));

			const std::string message = cycle.size() == 1
				? std::string("Entity.Parent names the entity itself")
				: fmt::format(
					  "Entity.Parent closes a cycle: following the parents of {} entities leads back to this one",
					  cycle.size());
			AddError(Error{ .Code = m_Context.Code,
				.Message = message,
				.Pointer = GetEntityPointer(first, "Parent"),
				.Hint = fmt::format("Every chain of parents ends at a root (Parent null); this one runs through {}",
					JoinNames(members)) });
		}
	}

	void SceneDocumentReader::CheckPrefabRoot()
	{
		// Without an error so far every element was read with a valid, unique ID and a parent of the document, so the
		// roots are the records without a parent index
		size_t rootCount = 0;
		size_t firstRoot = NoIndex;
		std::vector<std::string> listed;
		for (size_t index = 0; index < m_Records.size(); index++)
		{
			if (m_Records[index].ParentIndex != NoIndex)
				continue;
			if (rootCount == 0)
				firstRoot = index;
			if (listed.size() < MaxListedItems)
				listed.push_back(fmt::format("{} ({})", QuoteInput(m_Records[index].Name), GetEntityPointer(index)));
			rootCount++;
		}
		if (rootCount == 0)
		{
			AddError(Error{ .Code = m_Context.Code,
				.Message =
					fmt::format("{}.Entities holds no entity; a prefab holds exactly one root entity", m_TypeName),
				.Pointer = "/Entities",
				.Hint = "Add the prefab's root entity, whose Parent is null" });
			return;
		}
		if (rootCount > 1)
		{
			if (rootCount > listed.size())
				listed.push_back(fmt::format("{} more", rootCount - listed.size()));
			AddError(Error{ .Code = m_Context.Code,
				.Message = fmt::format("{}.Entities holds {} root entities, {}; a prefab holds exactly one", m_TypeName,
					rootCount, JoinNames(listed)),
				.Pointer = "/Entities",
				.Hint = "Give every entity but one a Parent inside the prefab, so that one root holds all others" });
			return;
		}

		// A prefab's name is its root's name (§6.1); a document without a Name takes it
		const std::string& rootName = m_Records[firstRoot].Name;
		if (!m_HasName)
		{
			m_SceneName = rootName;
			return;
		}
		if (m_SceneName == rootName)
			return;
		AddError(Error{ .Code = m_Context.Code,
			.Message = fmt::format("{}.Name {} differs from the name of its root entity, {}", m_TypeName,
				QuoteInput(m_SceneName), QuoteInput(rootName)),
			.Pointer = "/Name",
			.Hint = fmt::format("A prefab's name is its root's name: set Name to {} or rename the root at {}",
				QuoteInput(rootName), GetEntityPointer(firstRoot, "Name")) });
	}

	Scope<Scene> SceneDocumentReader::CreateScene()
	{
		// Created in file order, so EnTT ids are deterministic (Sim D9). The names passed the entity name rule, the
		// IDs are unique and not null and the count is within MaxEntities, so no CreateEntity assert or log is
		// reachable
		Scope<Scene> scene = CreateScope<Scene>(m_SceneName);
		for (EntityRecord& record : m_Records)
		{
			if (!record.ID.IsNull())
				record.Created = scene->CreateEntity(record.Name, record.ID);
		}
		if (HasErrors())
			return scene;

		// Linked in file order: each entity is then the first of the roots, so unlinking it costs O(1); a child joins
		// the back of its parent's children and a root moves to the back of the roots, so siblings and roots keep
		// file order. A child that comes before its parent in the file brings its linked subtree along. Without an
		// error so far every element was created and every parent link leads to a root.
		for (const EntityRecord& record : m_Records)
		{
			const Entity parent = record.ParentIndex == NoIndex ? Entity() : m_Records[record.ParentIndex].Created;
			OX_CORE_VERIFY(scene->SetParent(record.Created, parent, false).IsOk(),
				"Linking the validated entity {} failed", record.ID.ToString());
		}
		// Each SetActive flips only the entities below it that are still active, so all of them cost O(n)
		for (const EntityRecord& record : m_Records)
		{
			if (!record.Active)
				scene->SetActive(record.Created, false);
		}
		return scene;
	}

	void SceneDocumentReader::ReadComponents()
	{
		for (size_t index = 0; index < m_Records.size(); index++)
		{
			const EntityRecord& record = m_Records[index];
			if (!record.Created.IsValid() || record.Components == nullptr)
				continue;
			const std::string componentsPointer = GetEntityPointer(index, "Components");
			// In name order, the object's own order, so a second collider is the later name
			for (auto member = record.Components->begin(); member != record.Components->end(); ++member)
			{
				if (IsFull())
					return;
				std::string pointer = AppendJSONPointer(componentsPointer, member.key());
				const ComponentDescriptor* descriptor = ComponentRegistry::Find(member.key());
				if (descriptor == nullptr)
				{
					AddError(MakeUnknownComponentError(member.key(), std::move(pointer), m_Context.Code));
					continue;
				}
				static_cast<void>(descriptor->FromJSON(record.Created, member.value(), pointer, m_Context));
			}
		}
	}

	void SceneDocumentReader::AddUniquenessWarnings(Scene& scene)
	{
		// The active holders of each first-wins role in scene order (§6.1): the Primary cameras, then each component
		// whose first active instance wins, in name order. Each role keeps the holders that its warning names.
		struct FirstWinsRole
		{
			const ComponentDescriptor* Component = nullptr; // Null for the Primary cameras
			std::vector<Entity> Holders = {};               // The first holders, up to the winner and MaxListedItems
			size_t Count = 0;
		};
		std::vector<FirstWinsRole> roles(1);
		for (const ComponentDescriptor& descriptor : ComponentRegistry::GetAll())
		{
			if (descriptor.FirstActiveWins)
				roles.push_back(FirstWinsRole{ .Component = &descriptor });
		}
		scene.ForEachInSceneOrder([&roles](Entity entity) {
			if (!entity.IsActiveInHierarchy())
				return;
			for (FirstWinsRole& role : roles)
			{
				const bool isHolder = role.Component == nullptr ? IsPrimaryCamera(entity) : role.Component->Has(entity);
				if (!isHolder)
					continue;
				if (role.Holders.size() <= MaxListedItems)
					role.Holders.push_back(entity);
				role.Count++;
			}
		});

		for (const FirstWinsRole& role : roles)
		{
			if (role.Count < 2)
				continue;
			const bool isCamera = role.Component == nullptr;
			const std::string componentName = isCamera ? std::string("Camera") : std::string(role.Component->Name);
			std::vector<std::string> ignored;
			std::string pointer;
			for (size_t holder = 1; holder < role.Holders.size() && ignored.size() < MaxListedItems; holder++)
			{
				const auto index = m_IndexByID.find(role.Holders[holder].GetUUID());
				OX_CORE_ASSERT(index != m_IndexByID.end(), "Every entity of the new scene has a record");
				const std::string entityPointer = GetEntityPointer(index->second);
				if (pointer.empty())
				{
					// The warning points at the first holder that loses
					pointer = AppendJSONPointer(AppendJSONPointer(entityPointer, "Components"), componentName);
					if (isCamera)
						pointer = AppendJSONPointer(pointer, "Primary");
				}
				ignored.push_back(fmt::format("{} ({})", DescribeEntity(role.Holders[holder]), entityPointer));
			}
			if (role.Count - 1 > ignored.size())
				ignored.push_back(fmt::format("{} more", role.Count - 1 - ignored.size()));

			const std::string winner = DescribeEntity(role.Holders.front());
			AddWarning(Error{ .Code = ErrorCode::Conflict,
				.Message = isCamera
					? fmt::format("{} active entities have a Primary Camera; the first in scene order wins: {}",
						  role.Count, winner)
					: fmt::format("{} active entities have {}; the first in scene order wins: {}", role.Count,
						  componentName, winner),
				.Pointer = std::move(pointer),
				.Hint = isCamera
					? fmt::format("The game camera is the first active Primary Camera in scene order, so {} {} "
								  "ignored; clear Primary or deactivate the entity",
						  JoinNames(ignored), ignored.size() == 1 ? "is" : "are")
					: fmt::format("Only the first active {} in scene order applies, so {} {} ignored; remove the "
								  "component or deactivate the entity",
						  componentName, JoinNames(ignored), ignored.size() == 1 ? "is" : "are") });
		}
	}

	void SceneDocumentReader::AddError(Error error)
	{
		std::vector<Error>& errors = m_Context.Diagnostics.Errors;
		if (errors.size() >= ReadDiagnostics::MaxErrors)
			return;
		if (!m_Context.SourceName.empty())
			error.Message = fmt::format("{}: {}", m_Context.SourceName, error.Message);
		errors.push_back(std::move(error));
	}

	void SceneDocumentReader::AddWarning(Error warning)
	{
		if (!m_Context.SourceName.empty())
			warning.Message = fmt::format("{}: {}", m_Context.SourceName, warning.Message);
		m_Context.Diagnostics.Warnings.push_back(std::move(warning));
	}

	bool SceneDocumentReader::HasErrors() const
	{
		return !m_Context.Diagnostics.Errors.empty();
	}

	bool SceneDocumentReader::IsFull() const
	{
		return m_Context.Diagnostics.Errors.size() >= ReadDiagnostics::MaxErrors;
	}

}
