#include "oxpch.h"

#include "OnyxTools/Import/Internal/StbImage.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"

#include <stb_image.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

namespace Onyx::Utils {

	static_assert(MaxSourceFileSize == static_cast<uint64_t>(std::numeric_limits<int>::max()),
		"stb_image takes a source length as an int");

	Result<int> GetStbImageLength(size_t size)
	{
		if (size == 0)
			return Error{ .Code = ErrorCode::ParseError, .Message = "the file is empty" };
		if (size > MaxSourceFileSize)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message =
					fmt::format("the file holds {} bytes, more than the {} that stb_image reads (MaxSourceFileSize)",
						size, MaxSourceFileSize) };
		}
		return static_cast<int>(size);
	}

	std::string GetStbImageFailureReason()
	{
		const char* reason = stbi_failure_reason();
		return reason != nullptr && reason[0] != '\0' ? std::string(reason) : std::string("no reason given");
	}

}
