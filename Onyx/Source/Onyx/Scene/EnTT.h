#pragma once

// The only engine include of EnTT (Arch §4, lint L4), so every engine translation unit sees one configuration
// (Design/Scene.md §2). ENTT_ASSERT_CONSTEXPR defaults to ENTT_ASSERT and runs inside constexpr functions
// (core/bit.hpp:45), so OX_CORE_ASSERT expands to a constexpr-compatible statement (Core/Assert.h). ENTT_USE_ATOMIC
// makes EnTT's type sequence race-free, so separate scenes may live on separate threads (Design/Scene.md §11).
#include "Onyx/Core/Assert.h"

#define ENTT_USE_ATOMIC
#define ENTT_ASSERT(condition, message) OX_CORE_ASSERT(condition, message)

#include <entt/core/type_info.hpp>
#include <entt/entity/registry.hpp>
