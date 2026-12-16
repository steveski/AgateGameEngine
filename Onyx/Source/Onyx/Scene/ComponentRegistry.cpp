#include "oxpch.h"

#include "Onyx/Scene/ComponentRegistry.h"

#include "Onyx/Scene/SceneSerializer.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.4 replaces this file
// with the component registry. It registers nothing (Arch D43): GetAll is empty, Find finds nothing, Get<T> returns one
// empty placeholder descriptor per component, ApplyComponentsPatch applies nothing and reports Unsupported in the
// diagnostics, and Validate checks nothing.
namespace Onyx {

	std::span<const ComponentDescriptor> ComponentRegistry::GetAll()
	{
		return {};
	}

	const ComponentDescriptor* ComponentRegistry::Find(std::string_view)
	{
		return nullptr;
	}

	bool ComponentRegistry::ApplyComponentsPatch(
		Entity, const JSON&, const std::string& pointer, SceneReadContext& context)
	{
		context.Diagnostics.Errors.push_back(Error{ .Code = ErrorCode::Unsupported,
			.Message = "ComponentRegistry::ApplyComponentsPatch is unsupported: the component registry is a stub",
			.Pointer = pointer,
			.Hint = "WP 3.4 implements Scene's components and serialization (Arch D109)" });
		return false;
	}

	void ComponentRegistry::Validate(Entity, SceneReadContext&)
	{}

	const ComponentDescriptor& ComponentRegistry::GetByListIndex(size_t index)
	{
		// One empty descriptor per component, so that Get<T> keeps a distinct address per type
		static const std::array<ComponentDescriptor, GetComponentCount(AllComponents{})> Placeholders = {};
		OX_CORE_ASSERT(index < Placeholders.size(), "Component index {} is out of range", index);
		return Placeholders[index];
	}

}
