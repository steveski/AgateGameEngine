#include "oxpch.h"

#include "Onyx/Core/Result.h"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <set>
#include <string_view>

namespace Onyx {

	namespace {

		// One row of Arch §12.2's error table
		struct ErrorCodeRow
		{
			ErrorCode Code = ErrorCode::Internal;
			std::string_view Name = {};
			int32_t WireCode = 0;
		};

		// Arch §12.2: -32602 InvalidArgument, -32603 Internal, application codes 1001 NotFound to 1013 GPUError
		constexpr std::array<ErrorCodeRow, 15> ErrorCodeTable = { {
			{ ErrorCode::InvalidArgument, "InvalidArgument", -32602 },
			{ ErrorCode::NotFound, "NotFound", 1001 },
			{ ErrorCode::WrongMode, "WrongMode", 1002 },
			{ ErrorCode::Conflict, "Conflict", 1003 },
			{ ErrorCode::Busy, "Busy", 1004 },
			{ ErrorCode::ScriptError, "ScriptError", 1005 },
			{ ErrorCode::IOError, "IOError", 1006 },
			{ ErrorCode::Cancelled, "Cancelled", 1007 },
			{ ErrorCode::Unsupported, "Unsupported", 1008 },
			{ ErrorCode::Unauthorized, "Unauthorized", 1009 },
			{ ErrorCode::PathOutsideProject, "PathOutsideProject", 1010 },
			{ ErrorCode::ParseError, "ParseError", 1011 },
			{ ErrorCode::VersionTooNew, "VersionTooNew", 1012 },
			{ ErrorCode::GPUError, "GPUError", 1013 },
			{ ErrorCode::Internal, "Internal", -32603 },
		} };

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("ErrorCode: names and wire codes match Arch section 12.2")
		{
			// The values are stable, 1 to 15 in table order (Core.md §2.3)
			uint16_t value = 1;
			std::set<std::string_view> names;
			std::set<int32_t> wireCodes;
			for (const ErrorCodeRow& row : ErrorCodeTable)
			{
				CAPTURE(row.Name);
				CHECK(static_cast<uint16_t>(row.Code) == value);
				CHECK(GetErrorCodeName(row.Code) == row.Name);
				CHECK(GetWireCode(row.Code) == row.WireCode);
				names.insert(row.Name);
				wireCodes.insert(row.WireCode);
				++value;
			}
			CHECK(names.size() == 15);
			CHECK(wireCodes.size() == 15);
		}
	}

}
