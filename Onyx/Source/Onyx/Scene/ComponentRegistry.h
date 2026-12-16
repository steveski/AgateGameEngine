#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Scene/Components.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

// Name-based, type-erased access to the serialized components (Design/Scene.md §4), which documents, merge patches,
// commands, Lua and the inspector use instead of the typed Entity templates. Built once from AllComponents, then
// immutable: the first use is thread-safe and every later use is a read. Scene operations run on the main thread
// (Arch §6).
namespace Onyx {

	class Entity;
	class TypeInfo;
	struct SceneReadContext;

	// Type-erased operations on one component type, built once from AllComponents (thread-safe first use) and
	// immutable. Operations assert a valid Entity; data problems are reported, never asserted. Main thread.
	struct ComponentDescriptor
	{
		std::string_view Name = {};     // "RigidBody": the type name minus "Component", the JSON key and Lua property
		const TypeInfo* Type = nullptr; // Fields, docs, units, ranges, JSON Schema
		bool Removable = true;          // False for Transform
		bool IsCollider = false;        // At most one collider per entity (Arch §10.4)
		bool FirstActiveWins = false;   // Environment, PostProcess, AudioListener: duplicates warn (§6.1)

		bool (*Has)(Entity entity) = nullptr;
		Result<void> (*Add)(Entity entity) = nullptr; // Default value; InvalidArgument if present or a 2nd collider
		// Queued while deferring; InvalidArgument for Transform; an absent component is a no-op, like an RFC 7396 null
		Result<void> (*Remove)(Entity entity) = nullptr;
		JSON (*ToJSON)(Entity entity) = nullptr; // Canonical object with every field; asserts presence
		// Strict read of a whole object (missing fields take defaults); adds when absent; stores only a valid value;
		// errors go to context.Diagnostics at pointer + "/<Field>" with context.Code. ApplyMergePatch: RFC 7396 patch
		// of a present component (null resets a field, Script.Fields merges by key, arrays are replaced), validated in
		// full first. Under InvalidArgument a well-formed asset handle that names no registered asset is a NotFound
		// error, and a RigidBody.Layer that names no layer of context.PhysicsLayers an error, only where the caller
		// supplies it: every reference and the Layer of FromJSON's value, and only the values that ApplyMergePatch's
		// patch sets (SceneReadContext::Code); one that the component already held is kept with a NotFound warning.
		// Both return whether the value was stored.
		bool (*FromJSON)(
			Entity entity, const JSON& value, const std::string& pointer, SceneReadContext& context) = nullptr;
		bool (*ApplyMergePatch)(
			Entity entity, const JSON& patch, const std::string& pointer, SceneReadContext& context) = nullptr;
		void (*Copy)(Entity source, Entity destination) = nullptr; // Any two scenes; adds when absent (§7)
	};

	// The descriptors of AllComponents. Context rules apply in FromJSON, both patch paths and Validate (§4):
	// RigidBody.Layer is one of context.PhysicsLayers; asset references follow the Arch §9.1 rule (paths become
	// handles; type checks need context.Assets); one collider per entity; Script.Fields values match their declared
	// types when context.ResolveScriptFieldType is set, and undeclared names are kept with a warning.
	class ComponentRegistry
	{
	public:
		// Every descriptor in ordinal name order (the inspector's Add Component list, schemas, coverage)
		static std::span<const ComponentDescriptor> GetAll();
		// The descriptor named exactly name ("RigidBody"); nullptr when unknown
		static const ComponentDescriptor* Find(std::string_view name);
		// The descriptor of T, a component of AllComponents (a compile error otherwise)
		template<typename T>
		static const ComponentDescriptor& Get()
		{
			static_assert(ContainsComponent<T>(AllComponents{}), "Get takes a component of AllComponents");
			return GetByListIndex(GetComponentIndex<T>(AllComponents{}));
		}

		// {"<Component>": object | null}: removals, then additions and patches, each in name order, validated on a
		// scratch entity first (all-or-nothing). Asserts !IsDeferring(); for commands and undo. Errors go to
		// context.Diagnostics at pointer + "/<Component>/<Field>" with context.Code; under InvalidArgument an unknown
		// asset handle is NotFound, and an unknown RigidBody.Layer an error, only where the patch supplies it (every
		// reference and the Layer of a component that it adds, the values that it sets in a present one), so a handle
		// or layer that a component already held never fails an unrelated patch. Returns whether the patch was
		// applied, in which case the observer saw every removal and addition, unless a removal's callbacks destroyed
		// the entity: the patch then ends there and still returns true, what it applied staying applied.
		static bool ApplyComponentsPatch(
			Entity entity, const JSON& patch, const std::string& pointer, SceneReadContext& context);
		// Checks every component of entity against its type's rules and the context rules, adding the problems to
		// context.Diagnostics with "/Components/<Component>/<Field>" pointers and context.Code, a well-formed asset
		// handle that names no registered asset as a NotFound error whatever the code; changes nothing (tests,
		// project.validate)
		static void Validate(Entity entity, SceneReadContext& context);
	private:
		// The descriptor at index of AllComponents (Get<T>'s non-template half)
		static const ComponentDescriptor& GetByListIndex(size_t index);
	};

}
