#include "oxpch.h"

#include "Onyx/Core/Result.h"

#include <doctest/doctest.h>

namespace Onyx {

	TEST_SUITE("Core")
	{
		TEST_CASE("Error: ToString names the code and leaves out the empty parts")
		{
			const Error complete = { .Code = ErrorCode::NotFound,
				.Message = "Scene has no entity 5a1d7c3e9b2f4d60",
				.Pointer = "/Entities/3",
				.Hint = "List the entities with scene.query" };
			CHECK(complete.ToString()
				== "NotFound: Scene has no entity 5a1d7c3e9b2f4d60 (at /Entities/3). Hint: List the entities with "
				   "scene.query");

			CHECK(Error{ .Code = ErrorCode::IOError, .Message = "Disk full" }.ToString() == "IOError: Disk full");
			CHECK(Error{ .Code = ErrorCode::ParseError, .Message = "Bad value", .Pointer = "/A" }.ToString()
				== "ParseError: Bad value (at /A)");
			CHECK(Error{ .Code = ErrorCode::Unsupported, .Message = "No GPU", .Hint = "Pass --gpu cpu" }.ToString()
				== "Unsupported: No GPU. Hint: Pass --gpu cpu");
			CHECK(Error{}.ToString() == "Internal");
		}
	}

}
