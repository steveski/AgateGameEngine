#pragma once

#include "Onyx/Scene/ComponentRegistry.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/EnTT.h"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

// Component labels for the observers of the Scene core tests. Before WP 3.4 registers the components,
// ComponentDescriptor::Name is empty (Arch D109), so a test cannot print the descriptor it receives; these helpers
// recognize a descriptor by its identity instead, since ComponentRegistry::Get<T> returns one descriptor per component
// at a fixed address, and keep working once the descriptors carry their names. Pure; any thread.
namespace Onyx::Testing {

	// The Arch §10.1 name of T: its type name without the namespace and the "Component" suffix ("BoxCollider")
	template<typename T>
	std::string_view GetComponentTypeLabel()
	{
		constexpr std::string_view Suffix = "Component";
		std::string_view name = entt::type_name<T>::value();
		const size_t scope = name.rfind(':');
		if (scope != std::string_view::npos)
			name.remove_prefix(scope + 1);
		if (name.ends_with(Suffix))
			name.remove_suffix(Suffix.size());
		return name;
	}

	// The label of the component of the list whose descriptor is component, or "UnknownComponent"
	template<typename... Component>
	std::string GetComponentLabel(const ComponentDescriptor& component, ComponentList<Component...>)
	{
		const std::array<const ComponentDescriptor*, sizeof...(Component)> descriptors = {
			&ComponentRegistry::Get<Component>()...
		};
		const std::array<std::string_view, sizeof...(Component)> labels = { GetComponentTypeLabel<Component>()... };
		for (size_t index = 0; index < descriptors.size(); index++)
		{
			if (descriptors[index] == &component)
				return std::string(labels[index]);
		}
		return "UnknownComponent";
	}

	// The Arch §10.1 name of the component that component describes ("Camera", "BoxCollider"), found by identity among
	// the descriptors of AllComponents, or "UnknownComponent" for a descriptor that ComponentRegistry::Get never
	// returned
	inline std::string GetComponentLabel(const ComponentDescriptor& component)
	{
		return GetComponentLabel(component, AllComponents{});
	}

}
