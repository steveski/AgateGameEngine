#pragma once

// The precompiled header of the Onyx library (Arch §3.1): the stable Core headers, the public third-party headers that
// most engine translation units use (glm; nlohmann through Core/JSON.h; spdlog and fmt through Core/Log.h) and the
// standard library. Never vulkan.hpp or any other private third-party header; Windows TUs include <windows.h>
// themselves.

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Profiler.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
